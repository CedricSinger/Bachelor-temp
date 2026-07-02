#include "router.hpp"
#include "spatial_index.hpp"
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <iostream>

namespace routenplaner {

    Router::Router(const Graph& graph) : graph_(graph) {}

    RouteResult Router::dijkstra(uint64_t from, uint64_t to) const {
        if (!graph_.has_node(from) || !graph_.has_node(to)) {
            return RouteResult{false, 0.0, {}, {}};
        }

        // Min-heap (distance, node_id)
        using PQEntry = std::pair<double, uint64_t>;
        std::priority_queue<PQEntry, std::vector<PQEntry>, std::greater<>> pq;

        std::unordered_map<uint64_t, double> dist;
        std::unordered_map<uint64_t, uint64_t> prev;

        dist[from] = 0.0;
        pq.push({0.0, from});

        while (!pq.empty()) {
            auto [d, u] = pq.top();
            pq.pop();

            // Ziel erreicht
            if (u == to) break;

            // Überspringen
            if (d > dist[u]) continue;

            for (const auto& edge : graph_.neighbors(u)) {
                double new_dist = d + edge.weight;

                auto it = dist.find(edge.target_node);
                if (it == dist.end() || new_dist < it->second) {
                    dist[edge.target_node] = new_dist;
                    prev[edge.target_node] = u;
                    pq.push({new_dist, edge.target_node});
                }
            }
        }


        if (dist.find(to) == dist.end()) {
            return RouteResult{false, 0.0, {}, {}};
        }

        // Pfad
        std::vector<uint64_t> path;
        for (uint64_t node = to; node != from; ) {
            path.push_back(node);
            auto it = prev.find(node);
            if (it == prev.end()) {
                return RouteResult{false, 0.0, {}, {}};
            }
            node = it->second;
        }
        path.push_back(from);
        std::reverse(path.begin(), path.end());

        // Route erstellen
        auto geometry = build_route(path);

        return RouteResult{true, dist[to], std::move(path), std::move(geometry)};
    }

    DijkstraState Router::capped_multisource(
        const std::vector<std::pair<uint64_t, double>>& seeds,
        double cap, uint64_t stop_node) const
    {
        DijkstraState st;

        // Min-heap (distance, node_id)
        using PQEntry = std::pair<double, uint64_t>;
        std::priority_queue<PQEntry, std::vector<PQEntry>, std::greater<>> pq;

        // Alle Quellknoten mit ihrer Anfangsdistanz einspeisen.
        for (const auto& [node, d] : seeds) {
            if (d > cap) { st.cap_limited = true; continue; }   // seed jenseits der Schranke
            if (!graph_.has_node(node)) continue;
            auto it = st.dist.find(node);
            if (it == st.dist.end() || d < it->second) {
                st.dist[node] = d;                 // seeds: bewusst kein prev
                pq.push({d, node});
            }
        }

        while (!pq.empty()) {
            auto [d, u] = pq.top();
            pq.pop();

            if (d > cap) break;                    // nur Knoten <= cap settlen (Sicherheit)

            auto uit = st.dist.find(u);
            if (uit == st.dist.end() || d > uit->second) continue;  // veraltet

            if (u == stop_node) break;   // Ziel gesettled (finale Distanz) -> fertig

            for (const auto& edge : graph_.neighbors(u)) {
                double nd = d + edge.weight;
                if (nd > cap) { st.cap_limited = true; continue; }  // jenseits der Schranke kappen

                auto it = st.dist.find(edge.target_node);
                if (it == st.dist.end() || nd < it->second) {
                    st.dist[edge.target_node] = nd;
                    st.prev[edge.target_node] = u;
                    pq.push({nd, edge.target_node});
                }
            }
        }

        return st;
    }

    SequencedRouteResult Router::run_scratch(
        uint64_t s, uint64_t t,
        const std::vector<Category>& seq,
        const GridIndex& grid,
        double d_start, double d_factor,
        bool with_exploration) const
    {
        using Clock = std::chrono::high_resolution_clock;
        auto query_start = Clock::now();

        SequencedRouteResult result;

        if (!graph_.has_node(s) || !graph_.has_node(t)) return result;
        if (d_start <= 0.0 || d_factor <= 1.0) return result;

        const LatLng s_coords = graph_.node_coords(s);
        constexpr double PI         = 3.14159265358979323846;
        constexpr double DEG_PER_M  = 1.0 / 111000.0;
        // Zusaetzlicher Rand fuer die POI-Suche: eine Facility wird nach ihrer
        // Koordinate gefiltert, erreichbar ist aber ihr gesnappter Knoten. Der
        // Rand deckt diesen Snap-Versatz ab, damit keine relevante Facility am
        // bbox-Rand verloren geht. Typischer Snap 10-100 m; 500 m deckt auch
        // grosse Objekte (Klinik-/Uni-Gelaende) mit weit entferntem Zugang ab.
        constexpr double SNAP_PAD_M = 500.0;

        double cap = d_start;

        while (true) {
            auto round_start = Clock::now();

            // Bounding-Box um s mit Radius cap (Meter; Distanzgewichte => 1:1),
            // plus Snap-Rand. Enthaelt jede Facility, deren Knoten innerhalb
            // Distanz cap von s erreichbar ist.
            double reach = cap + SNAP_PAD_M;
            double d_lat = reach * DEG_PER_M;
            double d_lng = reach * DEG_PER_M / std::cos(s_coords.lat * PI / 180.0);
            double lat_min = s_coords.lat - d_lat, lat_max = s_coords.lat + d_lat;
            double lng_min = s_coords.lng - d_lng, lng_max = s_coords.lng + d_lng;

            // Kategorie-Knoten innerhalb der Box (per Grid-Index):
            // cat_nodes[i] = Knotenmenge (fuer Seeding/Backtrack-Stop),
            // cat_poi[i]   = Knoten -> POI (fuer die Ausgabe der gewaehlten Facility).
            const size_t l = seq.size();
            std::vector<std::unordered_set<uint64_t>> cat_nodes(l);
            std::vector<std::unordered_map<uint64_t, const POI*>> cat_poi(l);
            for (size_t i = 0; i < l; ++i) {
                auto hits = grid.query_bbox(lat_min, lng_min, lat_max, lng_max, seq[i]);
                for (const POI* p : hits) {
                    cat_nodes[i].insert(p->nearest_node_id);
                    cat_poi[i].emplace(p->nearest_node_id, p);  // erster gewinnt
                }
            }

            // Phase 0: Dijkstra von s. Alle Phasen-States aufheben (Rekonstruktion).
            // Falls es keine Kategorien gibt, ist s->t bereits die letzte Phase.
            std::vector<DijkstraState> states;
            states.push_back(capped_multisource({{s, 0.0}}, cap, l == 0 ? t : 0));
            bool any_cap_limited = states[0].cap_limited;

            // Phasen 1..l: Mehrquellen-Dijkstra je Kategorie. Die letzte Phase
            // (Richtung Ziel) bricht ab, sobald t gesettled ist.
            bool reached = true;
            for (size_t i = 0; i < l; ++i) {
                std::vector<std::pair<uint64_t, double>> seeds;
                seeds.reserve(cat_nodes[i].size());
                for (uint64_t n : cat_nodes[i]) {
                    auto it = states.back().dist.find(n);
                    if (it != states.back().dist.end()) seeds.push_back({n, it->second});
                }
                if (seeds.empty()) { reached = false; break; }  // keine Facility erreichbar
                uint64_t stop = (i == l - 1) ? t : 0;
                states.push_back(capped_multisource(seeds, cap, stop));
                any_cap_limited |= states.back().cap_limited;
            }

            // t innerhalb der Schranke erreicht?
            double total = 0.0;
            if (reached) {
                auto it = states.back().dist.find(t);
                if (it != states.back().dist.end()) total = it->second;
                else reached = false;
            }

            size_t settled = 0;
            for (const auto& st : states) settled += st.dist.size();

            DoublingRound round;
            round.cap            = cap;
            round.bbox_radius_m  = cap;
            round.reached_target = reached;
            round.total_time     = reached ? total : 0.0;
            round.settled        = settled;
            round.time_ms        = std::chrono::duration<double, std::milli>(
                                       Clock::now() - round_start).count();
            result.rounds.push_back(round);

            if (reached) {
                result.found       = true;
                result.total_time  = total;
                result.rounds_used = static_cast<int>(result.rounds.size());
                finalize_result(result, states, cat_nodes, cat_poi, s, t, with_exploration);
                result.query_time_ms = std::chrono::duration<double, std::milli>(
                                           Clock::now() - query_start).count();
                return result;
            }

            // Abbruch: keine Phase wurde durch die Schranke begrenzt => die
            // erreichbare Region ist vollstaendig exploriert; eine groessere
            // Schranke aendert nichts => es existiert keine Route.
            if (!any_cap_limited) {
                result.rounds_used = static_cast<int>(result.rounds.size());
                result.query_time_ms = std::chrono::duration<double, std::milli>(
                                           Clock::now() - query_start).count();
                return result;  // found = false
            }
            cap *= d_factor;
        }
    }

    // ---- Gemeinsame Rekonstruktion (beide Verdopplungs-Varianten) ----
    void Router::finalize_result(
        SequencedRouteResult& result,
        const std::vector<DijkstraState>& states,
        const std::vector<std::unordered_set<uint64_t>>& cat_nodes,
        const std::vector<std::unordered_map<uint64_t, const POI*>>& cat_poi,
        uint64_t s, uint64_t t, bool with_exploration) const
    {
        const size_t l = cat_nodes.size();

        auto backtrack = [](const DijkstraState& st, uint64_t end,
                            const std::unordered_set<uint64_t>& stops, uint64_t& stop_node) {
            std::vector<uint64_t> path{ end };
            uint64_t cur = end;
            while (stops.find(cur) == stops.end()) {
                auto it = st.prev.find(cur);
                if (it == st.prev.end()) break;
                cur = it->second;
                path.push_back(cur);
            }
            stop_node = cur;
            std::reverse(path.begin(), path.end());
            return path;
        };

        std::vector<uint64_t> f(l);
        std::vector<std::vector<uint64_t>> seg_paths(l + 1);
        uint64_t cur_end = t;
        for (size_t i = l; i >= 1; --i) {
            uint64_t stop = 0;
            seg_paths[i] = backtrack(states[i], cur_end, cat_nodes[i - 1], stop);
            f[i - 1] = stop;
            cur_end  = stop;
            if (i == 1) break;
        }
        std::unordered_set<uint64_t> s_set{ s };
        uint64_t stop0 = 0;
        seg_paths[0] = backtrack(states[0], cur_end, s_set, stop0);

        result.segments.resize(l + 1);
        for (size_t i = 0; i <= l; ++i) {
            const auto& path = seg_paths[i];
            RouteSegment seg;
            if (!path.empty()) {
                seg.from_node = path.front();
                seg.to_node   = path.back();
                seg.geometry  = build_route(path);
                auto de = states[i].dist.find(seg.to_node);
                auto df = states[i].dist.find(seg.from_node);
                if (de != states[i].dist.end() && df != states[i].dist.end())
                    seg.weight = de->second - df->second;
            }
            result.segments[i] = std::move(seg);
        }
        for (size_t i = 0; i < l; ++i) {
            const POI* fac = nullptr;
            auto it = cat_poi[i].find(f[i]);
            if (it != cat_poi[i].end()) fac = it->second;
            result.segments[i].facility = fac;
            result.chosen.push_back(fac);
        }

        if (with_exploration) {
            constexpr size_t EDGE_CAP = 50000;
            result.exploration.resize(l);
            for (size_t j = 0; j < l; ++j) {
                const DijkstraState& st = states[j + 1];
                ExplorationTree tree;
                for (const auto& [node, poi] : cat_poi[j]) {
                    if (node == f[j]) continue;
                    if (states[j].dist.count(node)) tree.candidates.push_back(poi);
                }
                std::unordered_map<uint64_t, std::vector<uint64_t>> children;
                children.reserve(st.prev.size());
                for (const auto& [node, par] : st.prev) children[par].push_back(node);
                std::vector<uint64_t> stack{ f[j] };
                while (!stack.empty() && tree.edges.size() < EDGE_CAP) {
                    uint64_t u = stack.back();
                    stack.pop_back();
                    auto ch = children.find(u);
                    if (ch == children.end()) continue;
                    for (uint64_t v : ch->second) {
                        std::vector<LatLng> geom;
                        for (const auto& e : graph_.neighbors(u)) {
                            if (e.target_node == v) { if (!e.geometry.empty()) geom = e.geometry; break; }
                        }
                        if (geom.empty()) geom = { graph_.node_coords(u), graph_.node_coords(v) };
                        tree.edges.push_back(std::move(geom));
                        stack.push_back(v);
                        if (tree.edges.size() >= EDGE_CAP) break;
                    }
                }
                result.exploration[j] = std::move(tree);
            }
        }
    }

    // ---- Fortsetzbarer Dijkstra fuer die inkrementelle Variante ----
    namespace {
        using PQE = std::pair<double, uint64_t>;
        struct ResumableState {
            std::unordered_map<uint64_t, double>   dist;
            std::unordered_map<uint64_t, uint64_t> prev;
            std::priority_queue<PQE, std::vector<PQE>, std::greater<>> pq;
        };

        void rd_add_seed(ResumableState& st, uint64_t node, double init) {
            auto it = st.dist.find(node);
            if (it == st.dist.end() || init < it->second) {
                st.dist[node] = init;
                st.pq.push({init, node});
            }
        }

        // Bis cap fortsetzen; die Frontier (Knoten > cap) bleibt in der PQ und
        // wird nicht verworfen. Fruehabbruch bei stop_node. Rueckgabe: Anzahl
        // in diesem Aufruf neu gesettleter Knoten.
        size_t rd_advance(const Graph& g, ResumableState& st, double cap, uint64_t stop_node) {
            size_t settled = 0;
            while (!st.pq.empty()) {
                auto [d, u] = st.pq.top();
                if (d > cap) break;                    // Frontier behalten
                st.pq.pop();
                auto it = st.dist.find(u);
                if (it == st.dist.end() || d > it->second) continue;  // veraltet
                ++settled;
                if (u == stop_node) return settled;
                for (const auto& e : g.neighbors(u)) {
                    double nd = d + e.weight;           // KEIN Prunen -> Frontier bleibt erhalten
                    auto jt = st.dist.find(e.target_node);
                    if (jt == st.dist.end() || nd < jt->second) {
                        st.dist[e.target_node] = nd;
                        st.prev[e.target_node] = u;
                        st.pq.push({nd, e.target_node});
                    }
                }
            }
            return settled;
        }
    }

    // ---- Inkrementelle Verdopplung: Zustand ueber Runden hinweg fortsetzen ----
    SequencedRouteResult Router::run_incremental(
        uint64_t s, uint64_t t, const std::vector<Category>& seq,
        const GridIndex& grid, double d_start, double d_factor, bool with_exploration) const
    {
        using Clock = std::chrono::high_resolution_clock;
        auto query_start = Clock::now();

        SequencedRouteResult result;
        if (!graph_.has_node(s) || !graph_.has_node(t)) return result;
        if (d_start <= 0.0 || d_factor <= 1.0) return result;

        const LatLng s_coords = graph_.node_coords(s);
        constexpr double PI         = 3.14159265358979323846;
        constexpr double DEG_PER_M  = 1.0 / 111000.0;
        constexpr double SNAP_PAD_M = 500.0;
        const size_t l = seq.size();

        // Persistente Zustaende (dist/prev/Frontier) ueber alle Runden hinweg.
        std::vector<ResumableState> states(l + 1);
        rd_add_seed(states[0], s, 0.0);
        std::vector<std::unordered_set<uint64_t>> cat_nodes(l);
        std::vector<std::unordered_map<uint64_t, const POI*>> cat_poi(l);
        std::vector<std::unordered_set<uint64_t>> seeded(l);   // bereits eingespeiste seeds
        size_t total_settled = 0;

        double cap = d_start;
        while (true) {
            auto round_start = Clock::now();

            double reach = cap + SNAP_PAD_M;
            double d_lat = reach * DEG_PER_M;
            double d_lng = reach * DEG_PER_M / std::cos(s_coords.lat * PI / 180.0);
            double lat_min = s_coords.lat - d_lat, lat_max = s_coords.lat + d_lat;
            double lng_min = s_coords.lng - d_lng, lng_max = s_coords.lng + d_lng;
            for (size_t i = 0; i < l; ++i) {
                auto hits = grid.query_bbox(lat_min, lng_min, lat_max, lng_max, seq[i]);
                for (const POI* p : hits) {
                    cat_nodes[i].insert(p->nearest_node_id);
                    cat_poi[i].emplace(p->nearest_node_id, p);
                }
            }

            // Phase 0 fortsetzen.
            total_settled += rd_advance(graph_, states[0], cap, l == 0 ? t : 0);

            // Phasen 1..l: neue erreichbare Kategorie-Facilities als seeds
            // ergaenzen, dann fortsetzen. Letzte Phase stoppt bei t.
            bool reached = true;
            for (size_t i = 0; i < l; ++i) {
                for (uint64_t n : cat_nodes[i]) {
                    if (seeded[i].count(n)) continue;
                    auto it = states[i].dist.find(n);
                    if (it != states[i].dist.end() && it->second <= cap) {
                        rd_add_seed(states[i + 1], n, it->second);
                        seeded[i].insert(n);
                    }
                }
                if (seeded[i].empty()) { reached = false; break; }  // noch keine Facility erreichbar
                uint64_t stop = (i == l - 1) ? t : 0;
                total_settled += rd_advance(graph_, states[i + 1], cap, stop);
            }

            double total = 0.0;
            if (reached) {
                auto it = states[l].dist.find(t);
                if (it != states[l].dist.end() && it->second <= cap) total = it->second;
                else reached = false;
            }

            DoublingRound round;
            round.cap            = cap;
            round.bbox_radius_m  = cap;
            round.reached_target = reached;
            round.total_time     = reached ? total : 0.0;
            round.settled        = total_settled;
            round.time_ms        = std::chrono::duration<double, std::milli>(
                                       Clock::now() - round_start).count();
            result.rounds.push_back(round);

            if (reached) {
                result.found       = true;
                result.total_time  = total;
                result.rounds_used = static_cast<int>(result.rounds.size());

                // Fertige States (nur Knoten <= cap) fuer die gemeinsame Rekonstruktion.
                std::vector<DijkstraState> fin(l + 1);
                for (size_t k = 0; k <= l; ++k) {
                    fin[k].prev = std::move(states[k].prev);
                    for (const auto& kv : states[k].dist)
                        if (kv.second <= cap) fin[k].dist.emplace(kv.first, kv.second);
                }
                finalize_result(result, fin, cat_nodes, cat_poi, s, t, with_exploration);
                result.query_time_ms = std::chrono::duration<double, std::milli>(
                                           Clock::now() - query_start).count();
                return result;
            }

            // Abbruch: keine Frontier mehr in irgendeiner Phase -> es gibt nichts
            // mehr zu explorieren -> keine Route.
            bool any_frontier = false;
            for (const auto& st : states) if (!st.pq.empty()) { any_frontier = true; break; }
            if (!any_frontier) {
                result.rounds_used = static_cast<int>(result.rounds.size());
                result.query_time_ms = std::chrono::duration<double, std::milli>(
                                           Clock::now() - query_start).count();
                return result;
            }
            cap *= d_factor;
        }
    }

    // ---- Oeffentliche Dispatcher ----
    SequencedRouteResult Router::sequenced_route(
        uint64_t s, uint64_t t,
        const std::vector<Category>& seq,
        const GridIndex& grid,
        double d_start, double d_factor,
        bool with_exploration, bool incremental) const
    {
        return incremental
            ? run_incremental(s, t, seq, grid, d_start, d_factor, with_exploration)
            : run_scratch(s, t, seq, grid, d_start, d_factor, with_exploration);
    }

    SequencedRouteResult Router::sequenced_route(
        double s_lat, double s_lng, double t_lat, double t_lng,
        const std::vector<Category>& seq,
        const GridIndex& grid,
        double d_start, double d_factor,
        bool with_exploration, bool incremental) const
    {
        uint64_t s = graph_.nearest_node(s_lat, s_lng);
        uint64_t t = graph_.nearest_node(t_lat, t_lng);
        return sequenced_route(s, t, seq, grid, d_start, d_factor, with_exploration, incremental);
    }

    RouteResult Router::route(double from_lat, double from_lng,
                            double to_lat, double to_lng) const {
        uint64_t from_node = graph_.nearest_node(from_lat, from_lng);
        uint64_t to_node = graph_.nearest_node(to_lat, to_lng);

        std::cout << "[route] from nearest node " << from_node
                << " to nearest node " << to_node << std::endl;

        return dijkstra(from_node, to_node);
    }

    std::vector<LatLng> Router::build_route(const std::vector<uint64_t>& path) const {
        std::vector<LatLng> geometry;

        for (size_t i = 0; i < path.size(); i++) {
            const auto& coords = graph_.node_coords(path[i]);

            if (i + 1 < path.size()) {
                // Find the edge from path[i] to path[i+1]
                bool found_edge = false;
                for (const auto& edge : graph_.neighbors(path[i])) {
                    if (edge.target_node == path[i + 1] && !edge.geometry.empty()) {
                        // Geometrie der Kante verwenden
                        for (const auto& pt : edge.geometry) {
                            geometry.push_back(pt);
                        }
                        found_edge = true;
                        break;
                    }
                }
                if (!found_edge) {
                    // Fallback auf Koordinaten
                    geometry.push_back(coords);
                }
            } else {
                geometry.push_back(coords);
            }
        }

        return geometry;
    }

}
