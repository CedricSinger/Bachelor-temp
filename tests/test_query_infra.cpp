// Tests: Heap, Workspace, Regelprüfung, Anfragevorbereitung

#include "test.hpp"

#include "sr/indexed_heap.hpp"
#include "sr/query.hpp"
#include "sr/snapping.hpp"
#include "sr/workspace.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <queue>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sr;


// Heap

// Zufällige Operationen gegen std::map als Referenz
TEST_CASE("indexed 4-ary heap: random push/decrease/pop against a reference") {
    std::mt19937 rng(11);
    IndexedHeap4 h;
    h.reserve_ids(500);
    std::map<uint32_t, uint32_t> ref;
    for (int step = 0; step < 200000; ++step) {
        const uint32_t op = rng() % 3;
        if (op < 2) {
            const uint32_t id = rng() % 500, key = rng() % 100000;
            const auto it = ref.find(id);
            if (it == ref.end()) { h.push_or_decrease(id, key); ref[id] = key; }
            else if (key < it->second) { h.push_or_decrease(id, key); it->second = key; }
        } else if (!ref.empty()) {
            uint32_t min_key = 0xffffffffu;
            for (const auto& [id, k] : ref) min_key = std::min(min_key, k);
            const auto [id, key] = h.pop();
            // Bei gleichen Schlüsseln beliebige ID erlaubt
            CHECK(key == min_key);
            CHECK(ref.count(id) == 1 && ref[id] == key);
            ref.erase(id);
            CHECK(!h.contains(id));
        }
        if (step % 5000 == 0) CHECK(h.check_invariants());
        CHECK(h.size() == ref.size());
    }
    h.clear();
    CHECK(h.empty());
    for (uint32_t id = 0; id < 500; ++id) CHECK(!h.contains(id));
}

namespace {
    // Zufallsgraph als CSR
    struct RandomGraph {
        uint32_t n;
        std::vector<uint32_t> head;
        std::vector<std::pair<uint32_t, uint32_t>> adj;
    };
    RandomGraph random_graph(uint32_t n, uint32_t deg, uint32_t seed) {
        std::mt19937 rng(seed);
        RandomGraph g{n, {0}, {}};
        for (uint32_t v = 0; v < n; ++v) {
            for (uint32_t k = 0; k < deg; ++k) g.adj.push_back({uint32_t(rng() % n), 1 + uint32_t(rng() % 1000)});
            g.head.push_back(uint32_t(g.adj.size()));
        }
        return g;
    }
}

// Dijkstra mit IndexedHeap4 gegen lazy std::priority_queue
TEST_CASE("Dijkstra with the indexed heap equals lazy std::priority_queue Dijkstra") {
    for (uint32_t seed = 1; seed <= 5; ++seed) {
        const RandomGraph g = random_graph(3000, 4, seed);
        std::vector<uint64_t> ref(g.n, UINT64_MAX);
        using Item = std::pair<uint64_t, uint32_t>;
        std::priority_queue<Item, std::vector<Item>, std::greater<Item>> pq;
        ref[0] = 0;
        pq.push({0, 0});
        while (!pq.empty()) {
            const auto [d, v] = pq.top();
            pq.pop();
            if (d != ref[v]) continue;   // veralteter Eintrag
            for (uint32_t e = g.head[v]; e < g.head[v + 1]; ++e)
                if (d + g.adj[e].second < ref[g.adj[e].first]) { ref[g.adj[e].first] = d + g.adj[e].second; pq.push({ref[g.adj[e].first], g.adj[e].first}); }
        }
        Workspace ws;
        ws.prepare(g.n, 1);
        IndexedHeap4& h = ws.heap();
        ws.set(0, 0, Workspace::kNoParent);
        h.push_or_decrease(0, 0);
        uint64_t pops = 0;
        while (!h.empty()) {
            const auto [v, d] = h.pop();
            ++pops;
            for (uint32_t e = g.head[v]; e < g.head[v + 1]; ++e) {
                const uint32_t w = g.adj[e].first, nd = d + g.adj[e].second;
                if (nd < ws.dist(w)) { ws.set(w, nd, v); h.push_or_decrease(w, nd); }
            }
        }
        uint64_t reached = 0;
        for (uint32_t v = 0; v < g.n; ++v) {
            CHECK((ref[v] == UINT64_MAX) == !ws.reached(v));
            if (ws.reached(v)) { CHECK(ws.dist(v) == ref[v]); ++reached; }
        }
        CHECK(pops == reached);   // jeder Zustand genau einmal gesettlet
    }
}


// Workspace

TEST_CASE("workspace: reset by timestamp, growing layers, marks") {
    Workspace ws;
    ws.prepare(100, 2);
    CHECK(ws.target_state() == 200);
    CHECK(ws.state(1, 5) == 105 && ws.node_of(105) == 5 && ws.layer_of(105) == 1);
    ws.set(105, 42, 5);
    ws.set(ws.target_state(), 7, 105);
    ws.mark(5, 0);
    ws.mark(5, 3);
    CHECK(ws.dist(105) == 42 && ws.parent(105) == 5 && ws.marks(5) == 0b1001);
    ws.prepare(100, 2);   // neue Anfrage: alles ungültig
    CHECK(!ws.reached(105) && ws.dist(105) == Workspace::kInf && ws.parent(105) == Workspace::kNoParent);
    CHECK(!ws.reached(200));
    CHECK(ws.marks(5) == 0);
    ws.prepare(100, 5);   // Arrays wachsen
    for (uint32_t s = 0; s <= ws.target_state(); ++s) CHECK(!ws.reached(s));
    CHECK(ws.queries() == 3);   // drei prepare-Aufrufe = drei Anfragen
}

TEST_CASE("workspace: clear error instead of bad_alloc above the memory limit") {
    Workspace ws(1u << 20);   // 1 MB
    bool threw = false;
    try { ws.prepare(100000, 2); } catch (const std::runtime_error&) { threw = true; }
    CHECK(threw);
    ws.prepare(1000, 2);      // passt
    CHECK(ws.layers() == 2);
}


// Regeln

TEST_CASE("rule check: chain, free, partial, cycle") {
    RuleCheck r = check_rules(3, {{0, 1}, {1, 2}});
    CHECK(r.acyclic && r.total_order && r.order == (std::vector<uint32_t>{0, 1, 2}));
    r = check_rules(3, {{2, 0}, {0, 1}, {2, 1}});            // transitiv redundant, trotzdem eindeutig
    CHECK(r.acyclic && r.total_order && r.order == (std::vector<uint32_t>{2, 0, 1}));
    r = check_rules(3, {});
    CHECK(r.acyclic && !r.total_order && r.order.size() == 3);
    r = check_rules(4, {{0, 1}, {0, 2}, {1, 3}, {2, 3}});   // Raute: 1 und 2 frei
    CHECK(r.acyclic && !r.total_order);
    r = check_rules(4, {{0, 1}, {1, 2}, {2, 0}, {3, 0}});
    CHECK(!r.acyclic && !r.total_order);
    CHECK(r.in_cycle == (std::vector<uint32_t>{0, 1, 2}));
    r = check_rules(2, {{0, 1}, {0, 1}});                    // doppelte Regel
    CHECK(r.acyclic && r.total_order);
}


// Anfragevorbereitung

namespace {
    // Straße a -- b mit Mittelpunkt, POIs an a (fuel) und b (bakery)
    Dataset small_dataset() {
        Dataset d;
        const std::vector<std::string> strings = {"amenity", "fuel", "shop", "bakery"};
        d.dict_head = {0};
        for (const auto& s : strings) { d.dict_chars.insert(d.dict_chars.end(), s.begin(), s.end()); d.dict_head.push_back(uint32_t(d.dict_chars.size())); }
        d.dict_sorted = {0, 3, 1, 2};
        d.node_coord = {Coord{480000000, 90000000}, Coord{480000000, 90200000}};
        d.head = {0, 1, 2};
        d.graphs[size_t(Metric::kTime)].edges = {Edge{1, 1000}, Edge{0, 1000}};
        d.graphs[size_t(Metric::kDistance)].edges = {Edge{1, 2000}, Edge{0, 2000}};
        for (auto& g : d.graphs) g.edge_geom = {0u, 1u};
        d.seg_length = {2000};
        d.seg_time = {1000, 1000};
        d.geom_head = {0, 1};
        d.geom_coord = {Coord{480000000, 90100000}};
        d.geom_frac = {0.25f};
        d.geom_frac_ba = {0.25f};
        d.geom_frac_len = {0.5f};
        d.geom_ends = {SegEnds{0, 1}};
        d.poi_anchor = {0, 1};
        d.poi_tag_head = {0, 1, 2};
        d.poi_tag = {{0, 1}, {2, 3}};
        d.kv_pair = {{0, 1}, {2, 3}};
        d.kv_head = {0, 1, 2};
        d.kv_node = {0, 1};
        d.key = {0, 2};
        d.key_head = {0, 1, 2};
        d.key_node = {0, 1};
        d.build_derived();
        return d;
    }
}

// Start bei Zeitanteil 0.125, Ziel bei 0.625 auf derselben Straße
TEST_CASE("virtual endpoints: partial costs from the time fraction, direct path") {
    const Dataset d = small_dataset();
    SnapIndex idx;
    idx.build(d);
    const SnapPoint s = idx.snap(d, Coord{480010000, 90050000});   // frac 0.125
    const SnapPoint t = idx.snap(d, Coord{479990000, 90150000});   // frac 0.625
    const VirtualEndpoints v = make_virtual_endpoints(d, s, t, Metric::kTime);
    CHECK(v.start_seeds.size() == 2);
    CHECK(v.start_seeds[0].node == 1 && v.start_seeds[0].cost == 875);   // 0.875 * 1000
    CHECK(v.start_seeds[1].node == 0 && v.start_seeds[1].cost == 125);   // 0.125 * 1000
    CHECK(v.target_entries.size() == 2);
    CHECK(v.target_entries[0].node == 0 && v.target_entries[0].cost == 625);   // 0.625 * 1000
    CHECK(v.target_entries[1].node == 1 && v.target_entries[1].cost == 375);   // 0.375 * 1000
    CHECK(v.direct.has_value() && *v.direct == 500);
    const VirtualEndpoints w = make_virtual_endpoints(d, s, t, Metric::kDistance);
    CHECK(w.start_seeds[0].node == 1 && w.start_seeds[0].cost == 1500);
    CHECK(w.start_seeds[1].node == 0 && w.start_seeds[1].cost == 500);
    CHECK(w.target_entries[0].node == 0 && w.target_entries[0].cost == 1500);
    CHECK(w.target_entries[1].node == 1 && w.target_entries[1].cost == 500);
    CHECK(w.direct.has_value() && *w.direct == 1000);
}

// Gültige Kette, dann je ein Fehlerfall
TEST_CASE("prepare_query: chain is a total order, validation errors are reported") {
    const Dataset d = small_dataset();
    SnapIndex idx;
    idx.build(d);
    QuerySpec q;
    q.start = Coord{480010000, 90050000};
    q.target = Coord{479990000, 90150000};
    q.stops = {{"tanken", "amenity=fuel"}, {"baecker", "shop=bakery"}};
    q.set_chain_rules();   // tanken vor bäcker
    PreparedQuery p = prepare_query(d, idx, q);
    CHECK(p.ok());
    CHECK(p.total_order && p.topo_order == (std::vector<uint32_t>{0, 1}));
    CHECK(p.stop_nodes[0] == (std::vector<uint32_t>{0}) && p.stop_nodes[1] == (std::vector<uint32_t>{1}));
    CHECK(p.preds[1] == (std::vector<uint32_t>{0}));   // vor Stopp 1 muss Stopp 0 liegen

    q.rules = {};                                   // freie Reihenfolge
    p = prepare_query(d, idx, q);
    CHECK(p.ok() && !p.total_order);

    q.rules = {{"tanken", "baecker"}, {"baecker", "tanken"}};
    p = prepare_query(d, idx, q);
    CHECK(!p.ok());                                 // Zyklus

    q.rules = {{"tanken", "unbekannt"}};
    CHECK(!prepare_query(d, idx, q).ok());          // unbekannte Id

    q.rules = {};
    q.stops = {{"x", "amenity=charging_station"}};
    p = prepare_query(d, idx, q);
    CHECK(!p.ok() && !p.warnings.empty());          // unbekannter Wert -> leere Kategorie

    q.stops = {{"x", "amenity=fuel"}, {"x", "shop"}};
    CHECK(!prepare_query(d, idx, q).ok());          // doppelte Id

    q.stops = {{"x", "amenity=fuel &"}};
    CHECK(!prepare_query(d, idx, q).ok());          // Syntaxfehler
}
