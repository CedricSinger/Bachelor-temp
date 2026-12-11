// Tests: alle Verfahren gegen Brute-Force-Referenz auf zufälligen Gittergraphen

#include "test.hpp"

#include "sr/ch.hpp"
#include "sr/query.hpp"
#include "sr/sequenced_route.hpp"
#include "sr/tag_filter.hpp"
#include "sr/snapping.hpp"
#include "sr/workspace.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <queue>
#include <random>
#include <string>
#include <vector>

using namespace sr;

namespace {

    constexpr uint64_t kUnreach = UINT64_MAX;

    struct SynthSeg { uint32_t a, b, w_ab, w_ba, len; std::vector<Coord> mid; };   // w = 0: keine Kante

    // Zufallsgitter mit Einbahnnen, fehlenden Straßen und Zwischenpunkten
    Dataset grid_dataset(uint32_t R, uint32_t C, uint32_t categories, uint32_t seed) {
        std::mt19937 rng(seed);
        Dataset d;
        for (uint32_t r = 0; r < R; ++r)
            for (uint32_t c = 0; c < C; ++c)
                d.node_coord.push_back(Coord{480000000 + int32_t(r) * 10000, 90000000 + int32_t(c) * 15000});
        std::vector<SynthSeg> segs;
        // 5 % fehlt, je 10 % Einbahn, jede dritte mit Zwischenpunkt
        auto add = [&](uint32_t a, uint32_t b) {
            const uint32_t kind = rng() % 100;
            if (kind < 5) return;   // fehlende Straße
            // Länge unabhängig von Zeit
            SynthSeg s{a, b, 10 + rng() % 500, 10 + rng() % 500, 50 + rng() % 2000, {}};
            if (kind < 15) s.w_ba = 0;        // Einbahn a -> b
            else if (kind < 25) s.w_ab = 0;   // Einbahn b -> a
            if (rng() % 3 == 0) {             // ein Zwischenpunkt, leicht versetzt
                const Coord ca = d.node_coord[a], cb = d.node_coord[b];
                segs.push_back(s);
                segs.back().mid.push_back(Coord{(ca.lat + cb.lat) / 2 + 700, (ca.lon + cb.lon) / 2 - 900});
                return;
            }
            segs.push_back(s);
        };
        for (uint32_t r = 0; r < R; ++r)
            for (uint32_t c = 0; c < C; ++c) {
                if (c + 1 < C) add(r * C + c, r * C + c + 1);
                if (r + 1 < R) add(r * C + c, (r + 1) * C + c);
            }
        struct E { uint32_t src, tgt, w, len, geom; };
        std::vector<E> edges;
        d.geom_head = {0};
        for (uint32_t i = 0; i < segs.size(); ++i) {
            const auto& s = segs[i];
            if (s.w_ab) edges.push_back({s.a, s.b, s.w_ab, s.len, i << 1});
            if (s.w_ba) edges.push_back({s.b, s.a, s.w_ba, s.len, (i << 1) | 1});
            d.seg_length.push_back(s.len);
            d.seg_time.push_back(s.w_ab ? s.w_ab : kNoWeight);
            d.seg_time.push_back(s.w_ba ? s.w_ba : kNoWeight);
            d.geom_ends.push_back(SegEnds{s.a, s.b});
            for (size_t k = 0; k < s.mid.size(); ++k) {
                d.geom_coord.push_back(s.mid[k]);
                d.geom_frac.push_back(0.3f);
                d.geom_frac_ba.push_back(0.6f);
                d.geom_frac_len.push_back(0.45f);
            }
            d.geom_head.push_back(uint32_t(d.geom_coord.size()));
        }
        std::stable_sort(edges.begin(), edges.end(), [](const E& x, const E& y) { return x.src < y.src; });
        const uint32_t n = R * C;
        d.head.assign(n + 1, 0);
        for (const E& e : edges) ++d.head[e.src + 1];
        for (uint32_t v = 0; v < n; ++v) d.head[v + 1] += d.head[v];
        for (const E& e : edges) {
            d.graphs[size_t(Metric::kTime)].edges.push_back(Edge{e.tgt, e.w});
            d.graphs[size_t(Metric::kDistance)].edges.push_back(Edge{e.tgt, e.len});
            for (auto& g : d.graphs) g.edge_geom.push_back(e.geom);
        }
        // POIs mit Key "cat", Werte c0, c1, ...
        std::vector<std::string> strings = {"cat"};
        for (uint32_t k = 0; k < categories; ++k) strings.push_back("c" + std::to_string(k));
        d.dict_head = {0};
        for (const auto& s : strings) { d.dict_chars.insert(d.dict_chars.end(), s.begin(), s.end()); d.dict_head.push_back(uint32_t(d.dict_chars.size())); }
        d.dict_sorted.resize(strings.size());
        for (uint32_t i = 0; i < strings.size(); ++i) d.dict_sorted[i] = i;
        std::sort(d.dict_sorted.begin(), d.dict_sorted.end(), [&](uint32_t a, uint32_t b) { return strings[a] < strings[b]; });
        std::map<uint32_t, std::vector<uint32_t>> nodes_of;
        d.poi_tag_head = {0};
        for (uint32_t k = 0; k < categories; ++k) {
            const uint32_t count = 1 + rng() % 6;
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t v = rng() % n;
                d.poi_anchor.push_back(v);
                d.poi_tag.push_back({0, k + 1});
                d.poi_tag_head.push_back(uint32_t(d.poi_tag.size()));
                nodes_of[k + 1].push_back(v);
            }
        }
        // Kategorie-Index
        std::vector<uint32_t> all;
        d.kv_head = {0};
        for (auto& [val, nodes] : nodes_of) {
            std::sort(nodes.begin(), nodes.end());
            nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
            d.kv_pair.push_back({0, val});
            d.kv_node.insert(d.kv_node.end(), nodes.begin(), nodes.end());
            d.kv_head.push_back(uint32_t(d.kv_node.size()));
            all.insert(all.end(), nodes.begin(), nodes.end());
        }
        std::sort(all.begin(), all.end());
        all.erase(std::unique(all.begin(), all.end()), all.end());
        d.key = {0};
        d.key_head = {0, uint32_t(all.size())};
        d.key_node = all;
        d.build_derived();
        return d;
    }

    // Einfacher Dijkstra mit mehreren Quellen
    std::vector<uint64_t> dijkstra(const Dataset& d, Metric m, const std::vector<std::pair<uint32_t, uint64_t>>& sources) {
        const std::vector<Edge>& edges = d.graph(m).edges;
        std::vector<uint64_t> dist(d.node_count(), kUnreach);
        using Item = std::pair<uint64_t, uint32_t>;
        std::priority_queue<Item, std::vector<Item>, std::greater<Item>> pq;
        for (const auto& [v, c] : sources) if (c < dist[v]) { dist[v] = c; pq.push({c, v}); }
        while (!pq.empty()) {
            const auto [dv, v] = pq.top();
            pq.pop();
            if (dv != dist[v]) continue;
            for (uint32_t e = d.head[v]; e < d.head[v + 1]; ++e) {
                const uint64_t nd = dv + edges[e].weight;
                if (nd < dist[edges[e].target]) { dist[edges[e].target] = nd; pq.push({nd, edges[e].target}); }
            }
        }
        return dist;
    }

    // Referenz: explizite Schichten aus Facilities, Dijkstra je Facility, dann DP
    uint64_t brute_force(const Dataset& d, const PreparedQuery& q, const std::vector<uint32_t>& order) {
        std::vector<std::pair<uint32_t, uint64_t>> src;
        for (const auto& s : q.ends.start_seeds) src.push_back({s.node, s.cost});
        const std::vector<uint64_t> from_s = dijkstra(d, q.metric, src);
        auto to_target = [&](const std::vector<uint64_t>& dist) {
            uint64_t best = kUnreach;
            for (const auto& e : q.ends.target_entries)
                if (dist[e.node] != kUnreach) best = std::min(best, dist[e.node] + e.cost);
            return best;
        };
        const uint32_t l = q.stop_count();
        if (l == 0) {
            uint64_t best = to_target(from_s);
            if (q.ends.direct) best = std::min<uint64_t>(best, *q.ends.direct);
            return best;
        }
        std::map<uint32_t, uint64_t> layer;
        for (uint32_t c : q.stop_nodes[order[0]]) if (from_s[c] != kUnreach) layer[c] = from_s[c];
        for (uint32_t i = 1; i < l; ++i) {
            std::map<uint32_t, uint64_t> next;
            for (const auto& [c, bc] : layer) {
                const auto dist = dijkstra(d, q.metric, {{c, 0}});
                for (uint32_t c2 : q.stop_nodes[order[i]]) {
                    if (dist[c2] == kUnreach) continue;
                    auto it = next.find(c2);
                    if (it == next.end() || bc + dist[c2] < it->second) next[c2] = bc + dist[c2];
                }
            }
            layer.swap(next);
        }
        uint64_t best = kUnreach;
        for (const auto& [c, bc] : layer) {
            const uint64_t t = to_target(dijkstra(d, q.metric, {{c, 0}}));
            if (t != kUnreach) best = std::min(best, bc + t);
        }
        return best;
    }

    // Innere Konsistenz einer Route
    bool route_consistent(const Dataset& d, const PreparedQuery& q, const Route& r) {
        if (r.metric != q.metric) return false;
        if (q.metric == Metric::kTime && r.time_ds != r.cost) return false;
        uint64_t sum = 0, time = 0, len_dm = 0;
        for (uint32_t e : r.edges) {
            sum += d.graph(q.metric).edges[e].weight;
            const uint32_t g = d.graph(q.metric).edge_geom[e];
            time += d.seg_time[2 * size_t(g >> 1) + (g & 1)];
            len_dm += d.seg_length[g >> 1];
        }
        if (r.nodes.empty()) return q.ends.direct && r.cost == *q.ends.direct && r.visits.empty();
        uint64_t seed = kUnreach, entry = kUnreach;
        for (const auto& s : q.ends.start_seeds) if (s.node == r.nodes.front()) seed = std::min<uint64_t>(seed, s.cost);
        for (const auto& e : q.ends.target_entries) if (e.node == r.nodes.back()) entry = std::min<uint64_t>(entry, e.cost);
        if (seed == kUnreach || entry == kUnreach || seed + sum + entry != r.cost) return false;
        const VirtualEndpoints te = make_virtual_endpoints(d, q.start, q.target, Metric::kTime);
        const VirtualEndpoints le = make_virtual_endpoints(d, q.start, q.target, Metric::kDistance);
        auto link = [](const std::vector<VirtualEndpoints::Link>& v, uint32_t node) {
            for (const auto& l : v) if (l.node == node) return uint64_t(l.cost);
            return kUnreach;
        };
        const uint64_t ts = link(te.start_seeds, r.nodes.front()), tt = link(te.target_entries, r.nodes.back());
        if (ts == kUnreach || tt == kUnreach || ts + time + tt != r.time_ds) return false;
        const uint64_t ls = link(le.start_seeds, r.nodes.front()), lt = link(le.target_entries, r.nodes.back());
        if (std::abs(double(ls + len_dm + lt) - r.length_m * 10.0) > 1.0 + 1e-6) return false;
        if (r.visits.size() != q.stop_count() || r.order.size() != q.stop_count()) return false;
        for (size_t i = 0; i < r.visits.size(); ++i) {
            const auto& v = r.visits[i];
            if (v.stop != r.order[i]) return false;
            if (!std::binary_search(q.stop_nodes[v.stop].begin(), q.stop_nodes[v.stop].end(), v.node)) return false;
            if (v.poi == kNoNode || d.poi_anchor[v.poi] != v.node) return false;
            if (i > 0 && v.arrival_ds < r.visits[i - 1].arrival_ds) return false;
        }
        if (r.geometry.size() < 2) return false;
        const Coord gs = r.geometry.front(), gt = r.geometry.back();
        return gs.lat == q.start.point.lat && gs.lon == q.start.point.lon && gt.lat == q.target.point.lat && gt.lon == q.target.point.lon;
    }

}  // namespace

// Feste Reihenfolge: naive und iterative gegen Referenz, beide Metriken
TEST_CASE("naive and iterative equal the brute-force reference on random grids") {
    uint32_t total = 0, unreachable = 0, mismatches = 0, inconsistent = 0, multi_round = 0;
    uint32_t implausible = 0, differ = 0;
    Workspace ws;
    for (uint32_t g = 0; g < 12; ++g) {
        const Dataset d = grid_dataset(12, 14, 4, 100 + g);
        SnapIndex idx;
        idx.build(d);
        std::mt19937 rng(500 + g);
        std::uniform_int_distribution<int32_t> lat(480000000, 480000000 + 11 * 10000), lon(90000000, 90000000 + 13 * 15000);
        for (uint32_t qi = 0; qi < 40; ++qi) {
            QuerySpec q;
            q.start = Coord{lat(rng), lon(rng)};
            q.target = Coord{lat(rng), lon(rng)};
            const uint32_t l = rng() % 5;   // 0..4 Stopps
            for (uint32_t k = 0; k < l; ++k) q.stops.push_back({"s" + std::to_string(k), "cat=c" + std::to_string(rng() % 4)});
            q.set_chain_rules();
            Route res[2];
            const uint32_t d_start = 20 + rng() % 400;   // mehrere Runden
            for (uint32_t m = 0; m < 2; ++m) {
                q.metric = Metric(m);
                const PreparedQuery p = prepare_query(d, idx, q);
                if (!p.ok()) break;
                ++total;
                const uint64_t ref = brute_force(d, p, p.topo_order);
                SequencedOptions naive_opt{Method::kNaive};
                SequencedOptions iter_opt{Method::kIterative};
                iter_opt.d_start_ds = d_start;
                iter_opt.d_start_dm = d_start * 5;
                const Route rn = sequenced_route(d, ws, p, naive_opt);
                const Route ri = sequenced_route(d, ws, p, iter_opt);
                res[m] = ri;
                if (ri.stats.rounds > 1) ++multi_round;
                if (ref == kUnreach) {
                    ++unreachable;
                    if (rn.found || ri.found) ++mismatches;
                    continue;
                }
                if (!rn.found || !ri.found || rn.cost != ref || ri.cost != ref) ++mismatches;
                if (rn.order != p.topo_order || ri.order != p.topo_order || ri.stats.orders != 1) ++mismatches;
                if (rn.found && !route_consistent(d, p, rn)) ++inconsistent;
                if (ri.found && !route_consistent(d, p, ri)) ++inconsistent;
            }
            // Schnellste nie langsamer als kürzeste und umgekehrt
            if (res[0].found && res[1].found) {
                if (res[0].time_ds > res[1].time_ds) ++implausible;
                if (double(res[1].cost) > res[0].length_m * 10.0 + 1.0 + 1e-6) ++implausible;
                if (res[0].nodes != res[1].nodes) ++differ;
            }
        }
    }
    std::printf("  (%u queries over both metrics, %u without route, %u with several doubling rounds, "
                "%u with different routes for time and distance)\n", total, unreachable, multi_round, differ);
    CHECK(total > 600);
    CHECK(unreachable > 0);    // der Fall "keine Route" kommt vor und terminiert
    CHECK(multi_round > 100);
    CHECK(differ > 50);        // die Metriken führen tatsächlich zu verschiedenen Routen
    CHECK(mismatches == 0);
    CHECK(inconsistent == 0);
    CHECK(implausible == 0);
}

// Freie und teilweise Reihenfolge: alle Strategien gegen Minimum über alle Permutationen
TEST_CASE("free and partial orders: every strategy, bound and graph equals the brute-force reference") {
    uint32_t total = 0, mismatches = 0, inconsistent = 0, rule_violations = 0, count_wrong = 0, tie_wrong = 0;
    uint32_t free_queries = 0, partial_queries = 0, order_matters = 0, variants = 0;
    Workspace ws;
    for (uint32_t g = 0; g < 6; ++g) {
        const Dataset d = grid_dataset(10, 12, 4, 300 + g);
        SnapIndex idx;
        idx.build(d);
        // CH je Metrik
        std::vector<std::vector<uint32_t>> class_nodes;
        for (uint32_t c = 0; c < 4; ++c) class_nodes.push_back(evaluate_filter(d, parse_tag_filter(d, "cat=c" + std::to_string(c)).filter));
        std::vector<ContractionHierarchy> ch;
        for (Metric met : {Metric::kTime, Metric::kDistance}) {
            ChBuildStats bs;
            ch.push_back(build_ch(d, met, class_nodes, bs, false));
            for (uint32_t c = 0; c < 4; ++c) {
                ch.back().class_name.push_back("c" + std::to_string(c));
                ch.back().class_filter.push_back("cat=c" + std::to_string(c));
            }
        }
        std::mt19937 rng(900 + g);
        std::uniform_int_distribution<int32_t> lat(480000000, 480000000 + 9 * 10000), lon(90000000, 90000000 + 11 * 15000);
        for (uint32_t qi = 0; qi < 25; ++qi) {
            QuerySpec q;
            q.start = Coord{lat(rng), lon(rng)};
            q.target = Coord{lat(rng), lon(rng)};
            const uint32_t m = 2 + rng() % 3;
            for (uint32_t k = 0; k < m; ++k) q.stops.push_back({"s" + std::to_string(k), "cat=c" + std::to_string(rng() % 4)});
            // Jede zweite Anfrage mit zufälliger Regel
            const bool partial = qi % 2 == 1;
            if (partial) {
                const uint32_t rules = 1 + (m == 4 ? rng() % 2 : 0);
                for (uint32_t i = 0; i < rules; ++i) {
                    const uint32_t a = rng() % m, b = (a + 1 + rng() % (m - 1)) % m;
                    q.rules.push_back({q.stops[std::min(a, b)].id, q.stops[std::max(a, b)].id});
                }
            }
            q.metric = Metric(qi % 3 == 0 ? 1 : 0);
            const PreparedQuery p = prepare_query(d, idx, q);
            if (!p.ok()) continue;
            ++total;
            (partial ? partial_queries : free_queries)++;
            // Referenz über alle Permutationen
            std::vector<uint32_t> perm(m);
            for (uint32_t k = 0; k < m; ++k) perm[k] = k;
            uint64_t best = kUnreach, valid = 0, worst = 0;
            std::vector<uint32_t> best_perm;
            do {
                std::vector<uint32_t> pos(m);
                for (uint32_t i = 0; i < m; ++i) pos[perm[i]] = i;
                bool ok = true;
                for (uint32_t k = 0; k < m; ++k)
                    for (uint32_t pr : p.preds[k]) if (pos[pr] > pos[k]) ok = false;
                if (!ok) continue;
                ++valid;
                const uint64_t c = brute_force(d, p, perm);
                if (c != kUnreach) worst = std::max(worst, c);
                if (c < best) { best = c; best_perm = perm; }   // erste gewinnt
            } while (std::next_permutation(perm.begin(), perm.end()));
            if (best != kUnreach && worst > best) ++order_matters;

            const uint32_t d_start = 20 + rng() % 400;
            std::vector<uint32_t> stop_class;
            for (const StopSpec& st : q.stops) stop_class.push_back(uint32_t(st.filter.back() - '0'));
            for (OrderStrategy o : {OrderStrategy::kEnumerate, OrderStrategy::kBound, OrderStrategy::kPrefix, OrderStrategy::kSubset})
                for (Method me : {Method::kNaive, Method::kIterative})
                    for (bool use_ch : {false, true}) {
                        SequencedOptions opt;
                        opt.method = me;
                        opt.order = o;
                        opt.d_start_ds = d_start;
                        opt.d_start_dm = d_start * 5;
                        if (use_ch) {
                            opt.ch = &ch[size_t(q.metric)];
                            opt.stop_class = stop_class;
                        }
                        const Route r = sequenced_route(d, ws, p, opt);
                        ++variants;
                        if (o == OrderStrategy::kEnumerate && r.stats.orders != valid) ++count_wrong;
                        if (best == kUnreach) { if (r.found) ++mismatches; continue; }
                        if (!r.found || r.cost != best) { ++mismatches; continue; }
                        if (o != OrderStrategy::kSubset && r.order != best_perm) ++tie_wrong;
                        if (r.order.size() != m) { ++rule_violations; continue; }
                        std::vector<uint32_t> pos(m);
                        for (uint32_t i = 0; i < m; ++i) pos[r.order[i]] = i;
                        for (uint32_t k = 0; k < m; ++k)
                            for (uint32_t pr : p.preds[k]) if (pos[pr] > pos[k]) ++rule_violations;
                        if (!route_consistent(d, p, r)) ++inconsistent;
                    }
        }
    }
    std::printf("  (%u queries: %u free, %u partial; %u where the order changes the cost; %u method runs)\n", total,
                free_queries, partial_queries, order_matters, variants);
    CHECK(total > 100);
    CHECK(free_queries > 40);
    CHECK(partial_queries > 40);
    CHECK(order_matters > 30);   // die Aufgabe ist nicht trivial: Reihenfolgen unterscheiden sich
    CHECK(mismatches == 0);
    CHECK(count_wrong == 0);
    CHECK(tie_wrong == 0);
    CHECK(rule_violations == 0);
    CHECK(inconsistent == 0);
}
