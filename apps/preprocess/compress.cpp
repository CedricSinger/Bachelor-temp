#include "compress.hpp"

#include "sr/system_info.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sr::prep {

    // s -> ds, mindestens 1
    uint32_t round_weight_ds(double seconds) {
        const long long w = std::llround(seconds * 10.0);
        if (w >= 0xffffffffll) throw std::runtime_error("edge weight overflow");
        return static_cast<uint32_t>(std::max(1ll, w));
    }

    // m -> dm
    uint32_t round_length_dm(double meters) {
        const long long l = std::llround(meters * 10.0);
        if (l >= 0xffffffffll) throw std::runtime_error("edge length overflow");
        return static_cast<uint32_t>(std::max(0ll, l));
    }

    FinalGraph compress_and_build(WorkGraph&& g, Protocol& proto, bool compress) {
        sr::sys::Timer t;
        const uint32_t n = g.node_count();
        const size_t S = g.seg.size();


        // 1. Inzidenzlisten Knoten -> Segmente
        std::vector<uint32_t> inc_head(size_t(n) + 1, 0);
        for (const auto& s : g.seg) { ++inc_head[s.a + 1]; ++inc_head[s.b + 1]; }
        for (uint32_t v = 0; v < n; ++v) inc_head[v + 1] += inc_head[v];
        std::vector<uint32_t> inc(inc_head[n]);
        {
            std::vector<uint32_t> fill(inc_head.begin(), inc_head.end() - 1);
            for (uint32_t i = 0; i < S; ++i) { inc[fill[g.seg[i].a]++] = i; inc[fill[g.seg[i].b]++] = i; }
        }


        // 2. Entfernbare Knoten bestimmen
        std::vector<uint8_t> removable(n, 0);
        for (uint32_t v = 0; v < n && compress; ++v) {
            if (inc_head[v + 1] - inc_head[v] != 2) continue;
            const Segment& s1 = g.seg[inc[inc_head[v]]];
            const Segment& s2 = g.seg[inc[inc_head[v] + 1]];
            const uint32_t u = other_end(s1, v), w = other_end(s2, v);
            if (u == w || u == v || w == v) continue;                   // Doppelsegment oder Schleife
            if (oriented_dir(s1, u) != oriented_dir(s2, v)) continue;   // Richtung wechselt bei v
            if (g.keep[v]) continue;                                    // POI-Anker bleibt
            removable[v] = 1;
        }


        // 3. Ketten von verbleibenden Knoten aus ablaufen und zu einem Segment zusammenfasen
        struct CSeg { uint32_t a, b; double len, t_ab, t_ba; uint8_t dir; uint32_t geom_begin, geom_end; };
        std::vector<CSeg> cseg;
        cseg.reserve(S / 2);
        std::vector<Coord> geom;
        std::vector<double> geom_t_ab, geom_t_ba;   // Zeit bis Zwischenpunkt
        std::vector<double> geom_len;               // Länge bis Zwischenpunkt
        std::vector<uint8_t> visited(S, 0);
        for (uint32_t v = 0; v < n; ++v) {
            if (removable[v]) continue;
            for (uint32_t k = inc_head[v]; k < inc_head[v + 1]; ++k) {
                uint32_t si = inc[k];
                if (visited[si]) continue;
                visited[si] = 1;
                const uint8_t dir = oriented_dir(g.seg[si], v);
                double len = g.seg[si].len_m;
                double t_ab = time_from(g.seg[si], v);
                double t_ba = time_towards(g.seg[si], v);
                const uint32_t geom_begin = uint32_t(geom.size());
                uint32_t cur = other_end(g.seg[si], v);
                while (removable[cur]) {
                    geom.push_back(g.coord[cur]);
                    geom_t_ab.push_back(t_ab);
                    geom_t_ba.push_back(t_ba);
                    geom_len.push_back(len);
                    const uint32_t a = inc[inc_head[cur]], b = inc[inc_head[cur] + 1];
                    si = (a == si) ? b : a;
                    visited[si] = 1;
                    len += g.seg[si].len_m;
                    t_ab += time_from(g.seg[si], cur);
                    t_ba += time_towards(g.seg[si], cur);
                    cur = other_end(g.seg[si], cur);
                }
                // Kette endet am Startknoten -> verwerfen
                if (cur == v) {
                    geom.resize(geom_begin);
                    geom_t_ab.resize(geom_begin);
                    geom_t_ba.resize(geom_begin);
                    geom_len.resize(geom_begin);
                    continue;
                }
                cseg.push_back({v, cur, len, t_ab, t_ba, dir, geom_begin, uint32_t(geom.size())});
            }
        }
        if (geom.size() >= 0xffffffffull) throw std::runtime_error("geometry too large");
        // Hilfsarrays freigeben (Spitzen-RAM)
        std::vector<uint8_t>().swap(visited);
        std::vector<uint32_t>().swap(inc);
        std::vector<uint32_t>().swap(inc_head);
        std::vector<Segment>().swap(g.seg);
        std::vector<uint8_t>().swap(g.keep);


        // 4. Endknoten neu nummerieren
        FinalGraph f;
        f.final_of_work.assign(n, kNoNode);
        uint32_t next = 0;
        for (uint32_t v = 0; v < n; ++v)
            if (!removable[v]) f.final_of_work[v] = next++;
        f.coord.resize(next);
        for (uint32_t v = 0; v < n; ++v)
            if (!removable[v]) f.coord[f.final_of_work[v]] = g.coord[v];
        std::vector<Coord>().swap(g.coord);
        std::vector<uint8_t>().swap(removable);


        // 5. Geometrie
        f.geom_head.resize(cseg.size() + 1);
        for (size_t i = 0; i < cseg.size(); ++i) f.geom_head[i] = cseg[i].geom_begin;
        f.geom_head[cseg.size()] = uint32_t(geom.size());
        f.geom_coord = std::move(geom);
        // Anteile je Zwischenpunkt (Zeit je Richtung, Länge)
        f.geom_frac.resize(geom_t_ab.size());
        f.geom_frac_ba.resize(geom_t_ba.size());
        f.geom_frac_len.resize(geom_len.size());
        f.geom_ends.resize(cseg.size());
        for (size_t i = 0; i < cseg.size(); ++i) {
            const double tab = cseg[i].t_ab, tba = cseg[i].t_ba, len = cseg[i].len;
            for (uint32_t k = cseg[i].geom_begin; k < cseg[i].geom_end; ++k) {
                f.geom_frac[k] = tab > 0.0 ? float(geom_t_ab[k] / tab) : 0.0f;
                f.geom_frac_ba[k] = tba > 0.0 ? float(geom_t_ba[k] / tba) : 0.0f;
                f.geom_frac_len[k] = len > 0.0 ? float(geom_len[k] / len) : 0.0f;
            }
            f.geom_ends[i] = SegEnds{f.final_of_work[cseg[i].a], f.final_of_work[cseg[i].b]};
        }
        std::vector<double>().swap(geom_t_ab);
        std::vector<double>().swap(geom_t_ba);
        std::vector<double>().swap(geom_len);


        // 6. Segmentwerte runden (einmal je Segment auf exakte Summe)
        f.seg_length.resize(cseg.size());
        f.seg_time.resize(2 * cseg.size());
        for (size_t i = 0; i < cseg.size(); ++i) {
            const CSeg& c = cseg[i];
            f.seg_length[i] = round_length_dm(c.len);
            f.seg_time[2 * i] = (c.dir & 1) ? round_weight_ds(c.t_ab) : kNoWeight;
            f.seg_time[2 * i + 1] = (c.dir & 2) ? round_weight_ds(c.t_ba) : kNoWeight;
        }


        // 7. Gerichtete Kanten bilden, Parallelen je Metrik auflösen (je Quelle/Ziel genau eine Kante)
        struct E { uint32_t src, tgt, geom; };
        std::vector<E> edges;
        edges.reserve(f.seg_time.size() - size_t(std::count(f.seg_time.begin(), f.seg_time.end(), kNoWeight)));
        for (uint32_t i = 0; i < cseg.size(); ++i) {
            const CSeg& c = cseg[i];
            const uint32_t a = f.final_of_work[c.a], b = f.final_of_work[c.b];
            if (c.dir & 1) edges.push_back({a, b, (i << 1)});
            if (c.dir & 2) edges.push_back({b, a, (i << 1) | kGeomReversedBit});
        }
        auto exact_time = [&](const E& e) { return (e.geom & kGeomReversedBit) ? cseg[e.geom >> 1].t_ba : cseg[e.geom >> 1].t_ab; };
        auto exact_len = [&](const E& e) { return cseg[e.geom >> 1].len; };
        // Sortieren nach Quelle, Ziel, exakter Zeit
        std::sort(edges.begin(), edges.end(), [&](const E& x, const E& y) {
            if (x.src != y.src) return x.src < y.src;
            if (x.tgt != y.tgt) return x.tgt < y.tgt;
            const double tx = exact_time(x), ty = exact_time(y);
            return tx != ty ? tx < ty : x.geom < y.geom;
        });
        // Je Gruppe: erste = schnellste, kürzeste suchen
        f.head.assign(size_t(next) + 1, 0);
        std::vector<E> best_dist;
        size_t w = 0;
        for (size_t i = 0; i < edges.size();) {
            size_t j = i + 1;
            size_t shortest = i;
            while (j < edges.size() && edges[j].src == edges[i].src && edges[j].tgt == edges[i].tgt) {
                const double lj = exact_len(edges[j]), ls = exact_len(edges[shortest]);
                if (lj < ls || (lj == ls && edges[j].geom < edges[shortest].geom)) shortest = j;
                ++j;
            }
            best_dist.push_back(edges[shortest]);
            edges[w++] = edges[i];
            i = j;
        }
        edges.resize(w);            // schnellste je Gruppe, best_dist = kürzeste


        // 8. CSR
        for (const E& e : edges) ++f.head[e.src + 1];
        for (uint32_t v = 0; v < next; ++v) f.head[v + 1] += f.head[v];
        f.target.resize(edges.size());
        for (auto& v : f.weight) v.resize(edges.size());
        for (auto& v : f.geom_ref) v.resize(edges.size());
        for (size_t i = 0; i < edges.size(); ++i) {
            f.target[i] = edges[i].tgt;
            f.geom_ref[0][i] = edges[i].geom;
            f.weight[0][i] = f.seg_time[2 * size_t(edges[i].geom >> 1) + (edges[i].geom & kGeomReversedBit)];
            f.geom_ref[1][i] = best_dist[i].geom;
            f.weight[1][i] = std::max<uint32_t>(1, f.seg_length[best_dist[i].geom >> 1]);
        }
        std::vector<E>().swap(edges);
        std::vector<E>().swap(best_dist);

        proto.stage(compress ? "V5 compressed (final)" : "V5 not compressed (final)", t.seconds(),
                    {.nodes = f.node_count(), .edges = f.edge_count()});
        return f;
    }

}  // namespace sr::prep
