#pragma once
// Graphen für die Suche: normaler Straßengraph oder CH (Suchen sind Templates darüber)

#include "route_build.hpp"

#include "sr/ch.hpp"
#include "sr/dataset.hpp"
#include "sr/query.hpp"
#include "sr/workspace.hpp"

#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

namespace sr::detail {

    // Erlaubte Abwärtskanten einer Phase (nur CH)
    struct DownFilter {
        uint64_t class_mask = 0;        // Klassen die die Phase sucht
        bool to_target = false;         // letzte Phase: G↓ des Ziels
    };



    // Normaler Graph

    class PlainGraph {
    public:
        static constexpr bool kCh = false;

        PlainGraph(const Dataset& d, Metric m) : d_(d), graph_(d.graph(m)) {}

        uint32_t node_count() const { return d_.node_count(); }
        uint32_t to_search(uint32_t v) const { return v; }
        uint32_t to_node(uint32_t x) const { return x; }

        void mark_target_region(Workspace&, const std::vector<VirtualEndpoints::Link>&) const {}

        template <class Relax>
        void for_each_arc(uint32_t v, bool /*from_down*/, const DownFilter& /*f*/, const Workspace& /*ws*/,
                          Relax&& relax) const {
            const std::vector<Edge>& edges = graph_.edges;
            for (uint32_t e = d_.head[v]; e < d_.head[v + 1]; ++e) {
                const Edge ed = edges[e];
                relax(ed.target, ed.weight, false);
            }
        }

        void expand(uint32_t a, uint32_t b, uint32_t w, std::vector<Step>& out) const {
            out.push_back({find_edge(d_, graph_, a, b, w), b, 0});
        }

    private:
        const Dataset& d_;
        const MetricGraph& graph_;
    };




    // Contraction Hierarchy

    class ChGraph {
    public:
        static constexpr bool kCh = true;

        ChGraph(const Dataset& d, const ContractionHierarchy& ch) : d_(d), ch_(ch), graph_(d.graph(ch.metric)) {}

        uint32_t node_count() const { return ch_.node_count(); }
        uint32_t to_search(uint32_t v) const { return ch_.rank[v]; }
        uint32_t to_node(uint32_t r) const { return ch_.node_of[r]; }

        // G↓ des Ziels markieren (Tiefensuche rückwärts über Abwärtskanten)
        void mark_target_region(Workspace& ws, const std::vector<VirtualEndpoints::Link>& entries) const {
            std::vector<uint32_t> stack;
            for (const auto& e : entries)
                if (!ws.target_marked(e.node)) { ws.mark_target(e.node); stack.push_back(e.node); }
            while (!stack.empty()) {
                const uint32_t w = stack.back();
                stack.pop_back();
                for (uint32_t i = ch_.down_in_head[w]; i < ch_.down_in_head[w + 1]; ++i) {
                    const uint32_t u = ch_.down_in[i].target;
                    if (!ws.target_marked(u)) { ws.mark_target(u); stack.push_back(u); }
                }
            }
        }

        // Aufwärtskanten nur wenn Zustand nicht schon abwärts ging, Abwärtskanten nur im erlaubten Teilgraphen
        template <class Relax>
        void for_each_arc(uint32_t v, bool from_down, const DownFilter& f, const Workspace& ws, Relax&& relax) const {
            const uint32_t first = ch_.arc_range[v].first, split = ch_.arc_range[v].split, end = ch_.arc_range[v + 1].first;
            if (!from_down)
                for (uint32_t e = first; e < split; ++e) relax(ch_.arc[e].target, ch_.arc[e].weight, false);
            for (uint32_t e = split; e < end; ++e) {
                const ContractionHierarchy::Arc& a = ch_.arc[e];
                if (f.to_target ? !ws.target_marked(a.target) : !(a.mask & f.class_mask)) continue;
                relax(a.target, a.weight, true);
            }
        }

        // CH-Kante rekursiv über Mittelknoten in Originalkanten zerlegen (Stapel)
        void expand(uint32_t a0, uint32_t b0, uint32_t /*w*/, std::vector<Step>& out) const {
            std::vector<std::pair<uint32_t, uint32_t>> stack{{a0, b0}};
            while (!stack.empty()) {
                const auto [a, b] = stack.back();
                stack.pop_back();
                const uint32_t e = find_arc(a, b);
                const uint32_t mid = ch_.arc_mid[e];
                if (mid == kNoNode) {
                    const uint32_t u = ch_.node_of[a], v = ch_.node_of[b];
                    out.push_back({find_edge(d_, graph_, u, v, ch_.arc[e].weight), v, 0});
                } else {
                    stack.push_back({mid, b});
                    stack.push_back({a, mid});
                }
            }
        }

    private:
        // CH-Kante a -> b suchen
        uint32_t find_arc(uint32_t a, uint32_t b) const {
            const bool up = b > a;
            const uint32_t from = up ? ch_.arc_range[a].first : ch_.arc_range[a].split;
            const uint32_t to = up ? ch_.arc_range[a].split : ch_.arc_range[a + 1].first;
            for (uint32_t e = from; e < to; ++e)
                if (ch_.arc[e].target == b) return e;
            throw std::logic_error("reconstruct: no matching ch edge");
        }

        const Dataset& d_;
        const ContractionHierarchy& ch_;
        const MetricGraph& graph_;
    };

}  // namespace sr::detail
