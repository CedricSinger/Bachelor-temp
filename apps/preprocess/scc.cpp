#include "scc.hpp"

#include "sr/system_info.hpp"

#include <algorithm>
#include <stdexcept>

namespace sr::prep {

    // Tarjan iterativ ((rekursiv wäre Aufrufstapel bei DE zu klein))
    uint32_t strongly_connected_components(uint32_t n, const std::vector<Segment>& seg,
                                           std::vector<uint32_t>& comp) {

        // Gerichtete Adjazenz (CSR)
        std::vector<uint32_t> head(static_cast<size_t>(n) + 1, 0);
        for (const auto& s : seg) {
            if (s.dir & 1) ++head[s.a + 1];
            if (s.dir & 2) ++head[s.b + 1];
        }
        for (uint32_t v = 0; v < n; ++v) head[v + 1] += head[v];
        std::vector<uint32_t> target(head[n]);
        {
            std::vector<uint32_t> fill(head.begin(), head.end() - 1);
            for (const auto& s : seg) {
                if (s.dir & 1) target[fill[s.a]++] = s.b;
                if (s.dir & 2) target[fill[s.b]++] = s.a;
            }
        }

        constexpr uint32_t kUnvisited = 0xffffffffu;
        std::vector<uint32_t> index(n, kUnvisited), low(n, 0);
        std::vector<uint8_t> on_stack(n, 0);                    // Komponente noch offen
        std::vector<uint32_t> stack;
        struct Frame { uint32_t v; uint32_t next_edge; };
        std::vector<Frame> call;                                // Ersatz für Aufrufstapel
        comp.assign(n, kUnvisited);
        uint32_t counter = 0, comps = 0;

        for (uint32_t root = 0; root < n; ++root) {
            if (index[root] != kUnvisited) continue;
            index[root] = low[root] = counter++;
            stack.push_back(root);
            on_stack[root] = 1;
            call.push_back({root, head[root]});
            while (!call.empty()) {
                const uint32_t v = call.back().v;               // Kopie, push_back kann umlagern
                const uint32_t e = call.back().next_edge;
                if (e < head[v + 1]) {
                    ++call.back().next_edge;
                    const uint32_t w = target[e];
                    if (index[w] == kUnvisited) {               // unbesucht -> "rekursiver Aufruf"
                        index[w] = low[w] = counter++;
                        stack.push_back(w);
                        on_stack[w] = 1;
                        call.push_back({w, head[w]});
                    } else if (on_stack[w]) {                   // Rückkante
                        low[v] = std::min(low[v], index[w]);
                    }
                } else {
                    // Alle Kanten erledigt: ist v Wurzel, Komponente abschließen
                    if (low[v] == index[v]) {
                        uint32_t w;
                        do {
                            w = stack.back();
                            stack.pop_back();
                            on_stack[w] = 0;
                            comp[w] = comps;
                        } while (w != v);
                        ++comps;
                    }
                    call.pop_back();
                    if (!call.empty()) {
                        const uint32_t u = call.back().v;
                        low[u] = std::min(low[u], low[v]);
                    }
                }
            }
        }
        return comps;
    }

    void keep_largest_scc(WorkGraph& g, Protocol& proto) {
        sr::sys::Timer t;
        const uint32_t n = g.node_count();
        std::vector<uint32_t> comp;
        const uint32_t comps = strongly_connected_components(n, g.seg, comp);

        // Nur Knoten mit Segmenten zählen
        std::vector<uint8_t> used(n, 0);
        for (const auto& s : g.seg) used[s.a] = used[s.b] = 1;
        std::vector<uint32_t> size(comps, 0);
        for (uint32_t v = 0; v < n; ++v)
            if (used[v]) ++size[comp[v]];
        const uint32_t best = static_cast<uint32_t>(std::max_element(size.begin(), size.end()) - size.begin());

        // Behaltene Knoten neu nummerieren
        std::vector<uint32_t> new_id(n, kNoNode);
        uint32_t next = 0;
        for (uint32_t v = 0; v < n; ++v)
            if (used[v] && comp[v] == best) new_id[v] = next++;
        std::vector<Coord> coord(next);
        for (uint32_t v = 0; v < n; ++v)
            if (new_id[v] != kNoNode) coord[new_id[v]] = g.coord[v];

        // Segmente in-place filtern
        size_t out = 0;
        for (const auto& s : g.seg) {
            if (new_id[s.a] == kNoNode || new_id[s.b] == kNoNode) continue;
            Segment c = s;
            c.a = new_id[s.a];
            c.b = new_id[s.b];
            g.seg[out++] = c;
        }
        g.seg.resize(out);
        g.seg.shrink_to_fit();
        g.coord = std::move(coord);
        g.keep.assign(g.coord.size(), 0);

        proto.stage("V4 largest SCC", t.seconds(), {.nodes = g.node_count(), .edges = g.directed_edge_count()});
    }

}  // namespace sr::prep
