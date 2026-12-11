// Route aus Schritten aufbauen ((Fahrzeit und Länge immer beide)

#include "route_build.hpp"

#include "sr/tag_filter.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sr::detail {

    namespace {

        // Punkte from..to eines Segments in Fahrtrichtung
        void append_up(std::vector<Coord>& out, const Dataset& d, uint32_t s, int from, int to) {
            for (int k = from; k <= to; ++k) out.push_back(d.segment_point(s, uint32_t(k)));
        }
        void append_down(std::vector<Coord>& out, const Dataset& d, uint32_t s, int from, int to) {
            for (int k = from; k >= to; --k) out.push_back(d.segment_point(s, uint32_t(k)));
        }

    }  // namespace

    uint32_t find_edge(const Dataset& d, const MetricGraph& graph, uint32_t u, uint32_t v, uint32_t w) {
        for (uint32_t e = d.head[u]; e < d.head[u + 1]; ++e)
            if (graph.edges[e].target == v && graph.edges[e].weight == w) return e;
        throw std::logic_error("reconstruct: no matching edge");
    }

    void build_route(const Dataset& d, const PreparedQuery& q, uint32_t first, const std::vector<Step>& steps,
                     bool with_geometry, Route& r) {
        const MetricGraph& graph = d.graph(q.metric);
        const VirtualEndpoints& ve = q.ends;
        const SnapPoint& sp = q.start;
        const SnapPoint& tp = q.target;
        // Zeitanteil, gerundet wie bei virtuellen Endpunkten
        auto part_time = [&](double frac, uint32_t s, bool ba) {
            return uint32_t(std::llround(std::clamp(frac, 0.0, 1.0) * double(d.seg_time[2 * size_t(s) + ba])));
        };
        auto part_len = [&](double frac, uint32_t s) { return std::clamp(frac, 0.0, 1.0) * d.seg_length[s] / 10.0; };

        if (first == kNoNode) {
            // Direkter Weg auf derselben Kante
            if (ve.direct_forward) {
                r.time_ds = part_time(tp.frac_ab - sp.frac_ab, sp.seg, false);
                r.length_m = part_len(tp.frac_len - sp.frac_len, sp.seg);
            } else {
                r.time_ds = part_time(sp.frac_ba - tp.frac_ba, sp.seg, true);
                r.length_m = part_len(sp.frac_len - tp.frac_len, sp.seg);
            }
            if (with_geometry) {
                r.geometry.push_back(sp.point);
                if (ve.direct_forward) append_up(r.geometry, d, sp.seg, int(sp.piece) + 1, int(tp.piece));
                else append_down(r.geometry, d, sp.seg, int(sp.piece), int(tp.piece) + 1);
                r.geometry.push_back(tp.point);
            }
            return;
        }

        // Startstück: Lotfußpunkt -> erster Knoten
        uint32_t time = 0;
        if (first == sp.node_b) {
            time = part_time(1.0 - sp.frac_ab, sp.seg, false);
            r.length_m = part_len(1.0 - sp.frac_len, sp.seg);
        } else {
            time = part_time(sp.frac_ba, sp.seg, true);
            r.length_m = part_len(sp.frac_len, sp.seg);
        }
        if (with_geometry) {
            r.geometry.push_back(sp.point);
            if (first == sp.node_b) append_up(r.geometry, d, sp.seg, int(sp.piece) + 1, int(d.segment_point_count(sp.seg)) - 1);
            else append_down(r.geometry, d, sp.seg, int(sp.piece), 0);
        }

        // Schritte der Reihe nach
        r.nodes.push_back(first);
        for (const Step& st : steps) {
            const uint32_t v = st.node;
            if (st.edge == kNoEdge) {
                // Stopp erledigt: ersten passenden POI am Knoten sucehn
                uint32_t poi = kNoNode;
                for (uint32_t k = d.node_poi_head[v]; k < d.node_poi_head[v + 1] && poi == kNoNode; ++k)
                    if (poi_matches_filter(d, d.node_poi[k], q.filters[st.stop])) poi = d.node_poi[k];
                const uint32_t gi = r.geometry.empty() ? 0 : uint32_t(r.geometry.size() - 1);
                r.visits.push_back({st.stop, v, poi, time, gi});
                continue;
            }
            const uint32_t edge = st.edge;
            r.edges.push_back(edge);
            r.nodes.push_back(v);
            const uint32_t s = graph.edge_geom[edge] >> 1;
            const bool rev = graph.edge_geom[edge] & kGeomReversedBit;
            r.length_m += d.seg_length[s] / 10.0;
            time += d.seg_time[2 * size_t(s) + rev];
            if (with_geometry) {
                const int last = int(d.segment_point_count(s)) - 1;
                if (!rev) append_up(r.geometry, d, s, 1, last);
                else append_down(r.geometry, d, s, last - 1, 0);
            }
        }

        // Zielstück: letzter Knoten -> Lotfußpunkt
        const uint32_t last_node = r.nodes.back();
        if (last_node == tp.node_a) {
            time += part_time(tp.frac_ab, tp.seg, false);
            r.length_m += part_len(tp.frac_len, tp.seg);
        } else {
            time += part_time(1.0 - tp.frac_ba, tp.seg, true);
            r.length_m += part_len(1.0 - tp.frac_len, tp.seg);
        }
        r.time_ds = time;
        if (with_geometry) {
            if (last_node == tp.node_a) append_up(r.geometry, d, tp.seg, 1, int(tp.piece));
            else append_down(r.geometry, d, tp.seg, int(d.segment_point_count(tp.seg)) - 2, int(tp.piece) + 1);
            r.geometry.push_back(tp.point);
        }
    }

}  // namespace sr::detail
