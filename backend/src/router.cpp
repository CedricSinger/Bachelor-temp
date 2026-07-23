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

    RouteResult Router::dijkstra(NodeId from, NodeId to) const {
        const NodeId N = static_cast<NodeId>(graph_.node_count());
        if (from >= N || to >= N) return RouteResult{false, 0.0, 0.0, {}, {}};

        std::vector<double> dist(N, DIST_INF);
        std::vector<NodeId> prev(N, INVALID_NODE);

        using PQEntry = std::pair<double, NodeId>;
        std::priority_queue<PQEntry, std::vector<PQEntry>, std::greater<>> pq;

        dist[from] = 0.0;
        pq.push({0.0, from});

        while (!pq.empty()) {
            auto [d, u] = pq.top();
            pq.pop();

            if (u == to) break;
            if (d > dist[u]) continue;   // veralteter Eintrag

            for (auto edge : graph_.neighbors(u)) {
                double nd = d + edge.weight;
                if (nd < dist[edge.target_node]) {
                    dist[edge.target_node] = nd;
                    prev[edge.target_node] = u;
                    pq.push({nd, edge.target_node});
                }
            }
        }

        if (dist[to] == DIST_INF) return RouteResult{false, 0.0, 0.0, {}, {}};

        // Pfad rekonstruieren
        std::vector<NodeId> path;
        for (NodeId node = to; node != from; ) {
            path.push_back(node);
            NodeId p = prev[node];
            if (p == INVALID_NODE) return RouteResult{false, 0.0, 0.0, {}, {}};
            node = p;
        }
        path.push_back(from);
        std::reverse(path.begin(), path.end());

        double dist_m = path_distance(path);
        auto geometry = build_route(path);

        return RouteResult{true, dist[to], dist_m, std::move(path), std::move(geometry)};
    }

    void Router::capped_multisource(
        DijkstraState& st,
        const std::vector<std::pair<NodeId, double>>& seeds,
        double cap, NodeId stop_node) const
    {
        const NodeId N = static_cast<NodeId>(graph_.node_count());

        using PQEntry = std::pair<double, NodeId>;
        std::priority_queue<PQEntry, std::vector<PQEntry>, std::greater<>> pq;

        // Alle Quellknoten mit ihrer Anfangszeit einspeisen (seeds: kein prev).
        for (const auto& [node, d] : seeds) {
            if (d > cap) { st.cap_limited = true; continue; }   // seed jenseits der Schranke
            if (node >= N) continue;
            if (d < st.dist[node]) {
                st.dist[node] = d;
                pq.push({d, node});
            }
        }

        while (!pq.empty()) {
            auto [d, u] = pq.top();
            pq.pop();
            ++st.pops;

            if (d > cap) break;             // nur Knoten <= cap settlen (Sicherheit)
            if (d > st.dist[u]) continue;   // veraltet

            ++st.settled;
            if (u == stop_node) break;      // Ziel gesettled (finale Zeit) -> fertig

            for (auto edge : graph_.neighbors(u)) {
                double nd = d + edge.weight;
                if (nd > cap) { st.cap_limited = true; continue; }  // jenseits der Schranke kappen
                if (nd < st.dist[edge.target_node]) {
                    st.dist[edge.target_node] = nd;
                    st.prev[edge.target_node] = u;
                    pq.push({nd, edge.target_node});
                    ++st.relaxations;
                }
            }
        }
    }

    SequencedRouteResult Router::run_scratch(
        NodeId s, NodeId t,
        const std::vector<Category>& seq,
        const GridIndex& grid,
        double d_start, double d_factor,
        bool with_exploration) const
    {
        using Clock = std::chrono::high_resolution_clock;
        auto query_start = Clock::now();

        SequencedRouteResult result;

        const NodeId N = static_cast<NodeId>(graph_.node_count());
        if (s >= N || t >= N) return result;
        if (d_start <= 0.0 || d_factor <= 1.0) return result;

        const LatLng s_coords = graph_.node_coords(s);
        constexpr double PI         = 3.14159265358979323846;
        constexpr double DEG_PER_M  = 1.0 / 111000.0;
        // Zusaetzlicher Rand fuer die POI-Suche: eine Facility wird nach ihrer
        // Koordinate gefiltert, erreichbar ist aber ihr gesnappter Knoten. Der
        // Rand deckt diesen Snap-Versatz ab, damit keine relevante Facility am
        // bbox-Rand verloren geht.
        constexpr double SNAP_PAD_M = 500.0;
        // Metrik = Reisezeit (Sekunden). Der raeumliche Radius einer Zeit-Schranke
        // cap ist hoechstens cap * v_max Meter (schnellste Kante im Netz). Das
        // haelt die Bounding-Box garantiert als Superset der erreichbaren POIs.
        const double v_max = graph_.max_speed_mps();

        auto measure = [](TimingStat& stat, auto&& fn) {
            auto t0 = Clock::now();
            fn();
            stat.add(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        };

        double cap = d_start;

        while (true) {
            auto round_start = Clock::now();

            // Bounding-Box um s mit raeumlichem Radius cap * v_max (Zeit -> Meter).
            double reach = cap * v_max + SNAP_PAD_M;
            double d_lat = reach * DEG_PER_M;
            double d_lng = reach * DEG_PER_M / std::cos(s_coords.lat * PI / 180.0);
            double lat_min = s_coords.lat - d_lat, lat_max = s_coords.lat + d_lat;
            double lng_min = s_coords.lng - d_lng, lng_max = s_coords.lng + d_lng;

            const size_t l = seq.size();
            std::vector<std::unordered_set<NodeId>> cat_nodes(l);
            std::vector<std::unordered_map<NodeId, const POI*>> cat_poi(l);
            for (size_t i = 0; i < l; ++i) {
                measure(result.profile.bbox_query, [&] {
                    auto hits = grid.query_bbox(lat_min, lng_min, lat_max, lng_max, seq[i]);
                    for (const POI* p : hits) {
                        if (p->nearest_node_id >= N) continue;
                        cat_nodes[i].insert(p->nearest_node_id);
                        cat_poi[i].emplace(p->nearest_node_id, p);  // erster gewinnt
                    }
                });
            }

            // Phase 0: Dijkstra von s. Falls es keine Kategorien gibt, ist s->t
            // bereits die letzte Phase.
            std::vector<DijkstraState> states(l + 1);
            states[0].init(N);
            measure(result.profile.dijkstra, [&] {
                capped_multisource(states[0], {{s, 0.0}}, cap, l == 0 ? t : INVALID_NODE);
            });
            result.profile.dijkstra_pops        += states[0].pops;
            result.profile.dijkstra_relaxations += states[0].relaxations;
            result.profile.dijkstra_settled     += states[0].settled;
            bool any_cap_limited = states[0].cap_limited;

            // Phasen 1..l: Mehrquellen-Dijkstra je Kategorie. Die letzte Phase
            // (Richtung Ziel) bricht ab, sobald t gesettled ist.
            bool reached = true;
            for (size_t i = 0; i < l; ++i) {
                std::vector<std::pair<NodeId, double>> seeds;
                measure(result.profile.seeding, [&] {
                    seeds.reserve(cat_nodes[i].size());
                    for (NodeId n : cat_nodes[i]) {
                        double dn = states[i].dist[n];
                        if (dn != DIST_INF) seeds.push_back({n, dn});
                    }
                });
                if (seeds.empty()) { reached = false; break; }  // keine Facility erreichbar
                NodeId stop = (i == l - 1) ? t : INVALID_NODE;
                states[i + 1].init(N);
                measure(result.profile.dijkstra, [&] {
                    capped_multisource(states[i + 1], seeds, cap, stop);
                });
                result.profile.dijkstra_pops        += states[i + 1].pops;
                result.profile.dijkstra_relaxations += states[i + 1].relaxations;
                result.profile.dijkstra_settled     += states[i + 1].settled;
                any_cap_limited |= states[i + 1].cap_limited;
            }

            // t innerhalb der Schranke erreicht?
            double total = 0.0;
            if (reached) {
                double dt = states[l].dist[t];
                if (dt != DIST_INF) total = dt;
                else reached = false;
            }

            size_t settled = 0;
            for (const auto& st : states) settled += st.settled;

            DoublingRound round;
            round.cap            = cap;
            round.bbox_radius_m  = cap * v_max;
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
                {
                    auto t0 = Clock::now();
                    finalize_result(result, states, cat_nodes, cat_poi, s, t, with_exploration);
                    result.profile.reconstruction_ms =
                        std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
                }
                result.query_time_ms = std::chrono::duration<double, std::milli>(
                                           Clock::now() - query_start).count();
                result.profile.total_ms = result.query_time_ms;
                return result;
            }

            // Abbruch: keine Phase wurde durch die Schranke begrenzt => die
            // erreichbare Region ist vollstaendig exploriert => keine Route.
            if (!any_cap_limited) {
                result.rounds_used = static_cast<int>(result.rounds.size());
                result.query_time_ms = std::chrono::duration<double, std::milli>(
                                           Clock::now() - query_start).count();
                result.profile.total_ms = result.query_time_ms;
                return result;  // found = false
            }
            cap *= d_factor;
        }
    }

    // ---- Gemeinsame Rekonstruktion (beide Verdopplungs-Varianten) ----
    void Router::finalize_result(
        SequencedRouteResult& result,
        const std::vector<DijkstraState>& states,
        const std::vector<std::unordered_set<NodeId>>& cat_nodes,
        const std::vector<std::unordered_map<NodeId, const POI*>>& cat_poi,
        NodeId s, NodeId t, bool with_exploration) const
    {
        const size_t l = cat_nodes.size();

        auto backtrack = [](const DijkstraState& st, NodeId end,
                            const std::unordered_set<NodeId>& stops, NodeId& stop_node) {
            std::vector<NodeId> path{ end };
            NodeId cur = end;
            while (stops.find(cur) == stops.end()) {
                NodeId p = st.prev[cur];
                if (p == INVALID_NODE) break;
                cur = p;
                path.push_back(cur);
            }
            stop_node = cur;
            std::reverse(path.begin(), path.end());
            return path;
        };

        std::vector<NodeId> f(l);
        std::vector<std::vector<NodeId>> seg_paths(l + 1);
        NodeId cur_end = t;
        for (size_t i = l; i >= 1; --i) {
            NodeId stop = INVALID_NODE;
            seg_paths[i] = backtrack(states[i], cur_end, cat_nodes[i - 1], stop);
            f[i - 1] = stop;
            cur_end  = stop;
            if (i == 1) break;
        }
        std::unordered_set<NodeId> s_set{ s };
        NodeId stop0 = INVALID_NODE;
        seg_paths[0] = backtrack(states[0], cur_end, s_set, stop0);

        result.segments.resize(l + 1);
        result.total_distance_m = 0.0;
        for (size_t i = 0; i <= l; ++i) {
            const auto& path = seg_paths[i];
            RouteSegment seg;
            if (!path.empty()) {
                seg.from_node   = path.front();
                seg.to_node     = path.back();
                seg.geometry    = build_route(path);
                seg.distance_m  = path_distance(path);
                result.total_distance_m += seg.distance_m;
                double de = states[i].dist[seg.to_node];
                double df = states[i].dist[seg.from_node];
                if (de != DIST_INF && df != DIST_INF)
                    seg.weight = de - df;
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
                    if (states[j].dist[node] != DIST_INF) tree.candidates.push_back(poi);
                }
                // Kinder-Map aus prev (nur gesetzte Vorgaenger).
                std::unordered_map<NodeId, std::vector<NodeId>> children;
                for (NodeId v = 0; v < st.prev.size(); ++v) {
                    NodeId p = st.prev[v];
                    if (p != INVALID_NODE) children[p].push_back(v);
                }
                std::vector<NodeId> stack{ f[j] };
                while (!stack.empty() && tree.edges.size() < EDGE_CAP) {
                    NodeId u = stack.back();
                    stack.pop_back();
                    auto ch = children.find(u);
                    if (ch == children.end()) continue;
                    for (NodeId v : ch->second) {
                        tree.edges.push_back({ graph_.node_coords(u), graph_.node_coords(v) });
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
        using PQE = std::pair<double, NodeId>;
        struct ResumableState {
            std::vector<double> dist;   // DIST_INF = unerreicht
            std::vector<NodeId> prev;   // INVALID_NODE = keiner
            std::priority_queue<PQE, std::vector<PQE>, std::greater<>> pq;
            void init(size_t n) {
                dist.assign(n, DIST_INF);
                prev.assign(n, INVALID_NODE);
            }
        };

        void rd_add_seed(ResumableState& st, NodeId node, double init) {
            if (init < st.dist[node]) {
                st.dist[node] = init;
                st.pq.push({init, node});
            }
        }

        // Bis cap fortsetzen; die Frontier (Knoten > cap) bleibt in der PQ und
        // wird nicht verworfen. Fruehabbruch bei stop_node. Rueckgabe: Anzahl
        // in diesem Aufruf neu gesettleter Knoten. pops/relax werden akkumuliert.
        size_t rd_advance(const Graph& g, ResumableState& st, double cap, NodeId stop_node,
                          uint64_t& pops, uint64_t& relax) {
            size_t settled = 0;
            while (!st.pq.empty()) {
                auto [d, u] = st.pq.top();
                if (d > cap) break;                    // Frontier behalten (kein pop)
                st.pq.pop();
                ++pops;
                if (d > st.dist[u]) continue;          // veraltet
                ++settled;
                if (u == stop_node) return settled;
                for (auto e : g.neighbors(u)) {
                    double nd = d + e.weight;           // KEIN Prunen -> Frontier bleibt erhalten
                    if (nd < st.dist[e.target_node]) {
                        st.dist[e.target_node] = nd;
                        st.prev[e.target_node] = u;
                        st.pq.push({nd, e.target_node});
                        ++relax;
                    }
                }
            }
            return settled;
        }
    }

    // ---- Inkrementelle Verdopplung: Zustand ueber Runden hinweg fortsetzen ----
    SequencedRouteResult Router::run_incremental(
        NodeId s, NodeId t, const std::vector<Category>& seq,
        const GridIndex& grid, double d_start, double d_factor, bool with_exploration) const
    {
        using Clock = std::chrono::high_resolution_clock;
        auto query_start = Clock::now();

        SequencedRouteResult result;
        const NodeId N = static_cast<NodeId>(graph_.node_count());
        if (s >= N || t >= N) return result;
        if (d_start <= 0.0 || d_factor <= 1.0) return result;

        const LatLng s_coords = graph_.node_coords(s);
        constexpr double PI         = 3.14159265358979323846;
        constexpr double DEG_PER_M  = 1.0 / 111000.0;
        constexpr double SNAP_PAD_M = 500.0;
        const double v_max = graph_.max_speed_mps();   // Zeit-Schranke -> Meter-Radius
        const size_t l = seq.size();

        auto measure = [](TimingStat& stat, auto&& fn) {
            auto t0 = Clock::now();
            fn();
            stat.add(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        };

        // Persistente Zustaende (dist/prev/Frontier) ueber alle Runden hinweg.
        std::vector<ResumableState> states(l + 1);
        for (auto& st : states) st.init(N);
        rd_add_seed(states[0], s, 0.0);
        std::vector<std::unordered_set<NodeId>> cat_nodes(l);
        std::vector<std::unordered_map<NodeId, const POI*>> cat_poi(l);
        std::vector<std::unordered_set<NodeId>> seeded(l);   // bereits eingespeiste seeds
        size_t total_settled = 0;

        double cap = d_start;
        while (true) {
            auto round_start = Clock::now();

            double reach = cap * v_max + SNAP_PAD_M;
            double d_lat = reach * DEG_PER_M;
            double d_lng = reach * DEG_PER_M / std::cos(s_coords.lat * PI / 180.0);
            double lat_min = s_coords.lat - d_lat, lat_max = s_coords.lat + d_lat;
            double lng_min = s_coords.lng - d_lng, lng_max = s_coords.lng + d_lng;
            for (size_t i = 0; i < l; ++i) {
                measure(result.profile.bbox_query, [&] {
                    auto hits = grid.query_bbox(lat_min, lng_min, lat_max, lng_max, seq[i]);
                    for (const POI* p : hits) {
                        if (p->nearest_node_id >= N) continue;
                        cat_nodes[i].insert(p->nearest_node_id);
                        cat_poi[i].emplace(p->nearest_node_id, p);
                    }
                });
            }

            // Phase 0 fortsetzen.
            measure(result.profile.dijkstra, [&] {
                total_settled += rd_advance(graph_, states[0], cap, l == 0 ? t : INVALID_NODE,
                                            result.profile.dijkstra_pops,
                                            result.profile.dijkstra_relaxations);
            });

            // Phasen 1..l: neue erreichbare Kategorie-Facilities als seeds
            // ergaenzen, dann fortsetzen. Letzte Phase stoppt bei t.
            bool reached = true;
            for (size_t i = 0; i < l; ++i) {
                measure(result.profile.seeding, [&] {
                    for (NodeId n : cat_nodes[i]) {
                        if (seeded[i].count(n)) continue;
                        double dn = states[i].dist[n];
                        if (dn != DIST_INF && dn <= cap) {
                            rd_add_seed(states[i + 1], n, dn);
                            seeded[i].insert(n);
                        }
                    }
                });
                if (seeded[i].empty()) { reached = false; break; }  // noch keine Facility erreichbar
                NodeId stop = (i == l - 1) ? t : INVALID_NODE;
                measure(result.profile.dijkstra, [&] {
                    total_settled += rd_advance(graph_, states[i + 1], cap, stop,
                                                result.profile.dijkstra_pops,
                                                result.profile.dijkstra_relaxations);
                });
            }

            double total = 0.0;
            if (reached) {
                double dt = states[l].dist[t];
                if (dt != DIST_INF && dt <= cap) total = dt;
                else reached = false;
            }

            DoublingRound round;
            round.cap            = cap;
            round.bbox_radius_m  = cap * v_max;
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

                auto t0 = Clock::now();
                // Fertige States fuer die Rekonstruktion: dist/prev uebernehmen,
                // Frontier-Knoten (dist > cap, noch nicht final) auf DIST_INF maskieren.
                std::vector<DijkstraState> fin(l + 1);
                for (size_t k = 0; k <= l; ++k) {
                    fin[k].dist = std::move(states[k].dist);
                    fin[k].prev = std::move(states[k].prev);
                    for (double& x : fin[k].dist) if (x > cap) x = DIST_INF;
                }
                finalize_result(result, fin, cat_nodes, cat_poi, s, t, with_exploration);
                result.profile.reconstruction_ms =
                    std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
                result.profile.dijkstra_settled = total_settled;
                result.query_time_ms = std::chrono::duration<double, std::milli>(
                                           Clock::now() - query_start).count();
                result.profile.total_ms = result.query_time_ms;
                return result;
            }

            // Abbruch: keine Frontier mehr in irgendeiner Phase -> keine Route.
            bool any_frontier = false;
            for (const auto& st : states) if (!st.pq.empty()) { any_frontier = true; break; }
            if (!any_frontier) {
                result.rounds_used = static_cast<int>(result.rounds.size());
                result.profile.dijkstra_settled = total_settled;
                result.query_time_ms = std::chrono::duration<double, std::milli>(
                                           Clock::now() - query_start).count();
                result.profile.total_ms = result.query_time_ms;
                return result;
            }
            cap *= d_factor;
        }
    }

    // ---- Oeffentliche Dispatcher ----
    SequencedRouteResult Router::sequenced_route(
        NodeId s, NodeId t,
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
        NodeId s = graph_.nearest_node(s_lat, s_lng);
        NodeId t = graph_.nearest_node(t_lat, t_lng);
        return sequenced_route(s, t, seq, grid, d_start, d_factor, with_exploration, incremental);
    }

    RouteResult Router::route(double from_lat, double from_lng,
                            double to_lat, double to_lng) const {
        NodeId from_node = graph_.nearest_node(from_lat, from_lng);
        NodeId to_node = graph_.nearest_node(to_lat, to_lng);

        std::cout << "[route] from nearest node " << from_node
                << " to nearest node " << to_node << std::endl;

        return dijkstra(from_node, to_node);
    }

    double Router::path_distance(const std::vector<NodeId>& path) const {
        double meters = 0.0;
        for (size_t i = 0; i + 1 < path.size(); ++i) {
            // Jede Kante ist ein Segment zweier benachbarter Knoten; der
            // Knoten-zu-Knoten-Haversine entspricht exakt der Kantenlaenge, aus
            // der beim Laden die Reisezeit berechnet wurde.
            meters += graph_.node_coords(path[i]).distance_to(graph_.node_coords(path[i + 1]));
        }
        return meters;
    }

    std::vector<LatLng> Router::build_route(const std::vector<NodeId>& path) const {
        // Jede Kante ist ein gerades Segment zwischen zwei Knoten; die Polyline
        // ist damit einfach die Folge der Knotenkoordinaten.
        std::vector<LatLng> geometry;
        geometry.reserve(path.size());
        for (NodeId idx : path) geometry.push_back(graph_.node_coords(idx));
        return geometry;
    }

}
