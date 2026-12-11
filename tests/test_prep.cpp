// Tests: Bausteine der Vorverarbeitung auf kleinen Eingaben

#include "test.hpp"

#include "compress.hpp"
#include "exclusion.hpp"
#include "osm_model.hpp"
#include "read_osm.hpp"
#include "protocol.hpp"
#include "scc.hpp"
#include "snap.hpp"

#include "sr/binary_io.hpp"
#include "sr/piece_grid.hpp"
#include "sr/geo.hpp"

#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

using namespace sr;
using namespace sr::prep;


// Straßenmodell

namespace {
    bool near(double a, double b) { return std::abs(a - b) < 1e-9; }

    // Way aus key=value-Liste auswerten
    WayModel eval(std::initializer_list<std::pair<const char*, const char*>> tags) {
        std::map<std::string, std::string> kv;
        for (const auto& [k, v] : tags) kv[k] = v;
        return evaluate_way([&kv](const char* key) -> const char* {
            const auto it = kv.find(key);
            return it == kv.end() ? nullptr : it->second.c_str();
        });
    }
}

TEST_CASE("maxspeed parser follows OSRM") {
    CHECK(parse_maxspeed(nullptr) == 0.0);
    CHECK(parse_maxspeed("") == 0.0);
    CHECK(parse_maxspeed("50") == 50.0);
    CHECK(parse_maxspeed("50 km/h") == 50.0);
    CHECK(parse_maxspeed("30;50") == 30.0);
    CHECK(parse_maxspeed("7.5") == 7.0);                        // Nachkommateil verworfen
    CHECK(near(parse_maxspeed("20 mph"), 20 * 1.609));
    CHECK(parse_maxspeed("none") == 140.0);
    CHECK(parse_maxspeed("DE:rural") == 100.0);
    CHECK(parse_maxspeed("de:RURAL") == 100.0);                 // Groß/klein egal
    CHECK(parse_maxspeed("DE:living_street") == 7.0);
    CHECK(parse_maxspeed("DE:motorway") == 0.0);                // ausdrücklich keine Zahl
    CHECK(parse_maxspeed("DE:urban") == 50.0);
    CHECK(parse_maxspeed("AT:motorway") == 0.0);                // andere Länder: kein Eintrag
    CHECK(parse_maxspeed("FR:rural") == 0.0);
    CHECK(parse_maxspeed("DE:urban;sign") == 0.0);              // nur ganze Werte
    CHECK(parse_maxspeed("DE:zone:30") == 0.0);                 // kein Eintrag
    CHECK(parse_maxspeed("walk") == 0.0);
    CHECK(parse_maxspeed("signals") == 0.0);
}

TEST_CASE("edge speed: limit x 0.8, else class default, else 0") {
    CHECK(near(edge_speed_kmh("primary", "70"), 56.0));
    CHECK(near(edge_speed_kmh("motorway", "none"), 112.0));
    CHECK(near(edge_speed_kmh("residential", "DE:urban"), 40.0));   // höher als Klasse (25)
    CHECK(edge_speed_kmh("motorway", "DE:motorway") == 90.0);
    CHECK(edge_speed_kmh("tertiary", "DE:zone:30") == 40.0);
    CHECK(edge_speed_kmh("motorway", nullptr) == 90.0);
    CHECK(edge_speed_kmh("residential", "signals") == 25.0);
    CHECK(edge_speed_kmh("living_street", nullptr) == 10.0);
    CHECK(edge_speed_kmh("tertiary_link", nullptr) == 20.0);
    CHECK(edge_speed_kmh("service", nullptr) == 15.0);
    CHECK(edge_speed_kmh("unknown_class", nullptr) == 0.0);       // nicht fahrbar
    CHECK(is_routable_highway("tertiary_link"));
    CHECK(is_routable_highway("service"));
    CHECK(!is_routable_highway("track"));
}

TEST_CASE("way direction: oneway values and implied one-ways") {
    CHECK(way_direction(nullptr, nullptr) == kBoth);
    CHECK(way_direction("yes", nullptr) == kFwd);
    CHECK(way_direction("1", nullptr) == kFwd);
    CHECK(way_direction("true", nullptr) == kFwd);
    CHECK(way_direction("-1", nullptr) == kBwd);
    CHECK(way_direction("no", nullptr) == kBoth);
    CHECK(way_direction("alternating", nullptr) == kBoth);
    CHECK(way_direction(nullptr, "roundabout") == kFwd);
    CHECK(way_direction("no", "roundabout") == kBoth);           // oneway=no gilt
    CHECK(way_direction(nullptr, "circular") == kFwd);
    CHECK(way_direction(nullptr, nullptr, "motorway") == kFwd);
    CHECK(way_direction(nullptr, nullptr, "motorway_link") == kBoth);   // nicht implizit
    CHECK(way_direction("no", nullptr, "motorway") == kBoth);
    CHECK(way_direction("-1", nullptr, "motorway") == kBwd);
    CHECK(way_direction(nullptr, nullptr, "primary") == kBoth);
}

TEST_CASE("main key list and centroid of an area POI") {
    const KeyList k = KeyList::parse("# c\namenity\nshop\n", "keys");
    CHECK(k.contains("amenity") && k.contains("shop") && !k.contains("building"));
    bool threw = false;
    try { KeyList::parse("amenity=fuel\n", "keys"); } catch (const std::runtime_error&) { threw = true; }
    CHECK(threw);
    const std::vector<Coord> sq = {Coord{480000000, 90000000}, Coord{480000000, 90020000}, Coord{480020000, 90020000},
                                   Coord{480020000, 90000000}, Coord{480000000, 90000000}};
    const Coord c = polygon_centroid(sq);
    CHECK(std::abs(c.lat - 480010000) <= 2 && std::abs(c.lon - 90010000) <= 2);
    const std::vector<Coord> l = {Coord{0, 0}, Coord{0, 30000}, Coord{10000, 30000}, Coord{10000, 10000},
                                  Coord{30000, 10000}, Coord{30000, 0}};
    const Coord cl = polygon_centroid(l);
    CHECK(std::abs(cl.lat - 11000) <= 50 && std::abs(cl.lon - 11000) <= 50);   // (3*0.5+2*2)/5 = 1.1
}

TEST_CASE("access rule: hierarchy, lists, OSRM blacklist with variant (a)") {
    CHECK(access_value_blocks("no"));
    CHECK(access_value_blocks("permit"));
    CHECK(!access_value_blocks("destination"));
    CHECK(!access_value_blocks("delivery"));
    CHECK(!access_value_blocks("customers"));
    CHECK(!access_value_blocks("residents"));
    CHECK(!access_value_blocks("unknown"));
    CHECK(access_value_blocks("foot"));
    CHECK(access_value_blocks("bus"));
    CHECK(access_value_blocks("psv"));
    CHECK(!access_value_blocks("destination;agricultural"));
    CHECK(access_value_blocks("agricultural;forestry"));
    CHECK(!access_value_blocks("something_unknown"));
    CHECK(!access_value_blocks(nullptr));
    CHECK(eval({{"highway", "primary"}, {"motor_vehicle", "yes"}, {"access", "no"}}).drop == WayDrop::kKept);
    CHECK(eval({{"highway", "primary"}, {"motorcar", "private"}, {"motor_vehicle", "yes"}}).drop == WayDrop::kNoDirection);
    CHECK(eval({{"highway", "primary"}, {"vehicle", "no"}}).drop == WayDrop::kNoDirection);
    CHECK(resolve_access("no; yes") == "yes");
    CHECK(resolve_access("agricultural;forestry") == "agricultural");   // Gleichstand: erster
    CHECK(resolve_access("private") == "private");
}

TEST_CASE("surface caps") {
    CHECK(surface_cap_kmh("asphalt", nullptr, nullptr) == 0.0);
    CHECK(surface_cap_kmh("gravel", nullptr, nullptr) == 40.0);
    CHECK(surface_cap_kmh("gravel", "grade1", nullptr) == 40.0);
    CHECK(surface_cap_kmh("cobblestone", nullptr, "bad") == 30.0);
    CHECK(surface_cap_kmh(nullptr, "grade5", nullptr) == 20.0);
    CHECK(surface_cap_kmh(nullptr, nullptr, "impassable") == 0.0);
    CHECK(surface_blocks("impassable"));
    CHECK(!surface_blocks("bad"));
}

TEST_CASE("forward/backward lookup over a key set") {
    std::map<std::string, std::string> kv = {{"maxspeed", "50"}, {"maxspeed:backward", "30"},
                                             {"maxspeed:advisory:forward", "70"}};
    const TagGetter tag = [&kv](const char* key) -> const char* {
        const auto it = kv.find(key);
        return it == kv.end() ? nullptr : it->second.c_str();
    };
    const auto [f, b] = forward_backward_by_set(tag, {"maxspeed:advisory", "maxspeed"});
    CHECK(f && std::string(f) == "70");
    CHECK(b && std::string(b) == "30");
    const auto [f2, b2] = forward_backward_by_set(tag, {"maxspeed"});
    CHECK(f2 && std::string(f2) == "50");
    CHECK(b2 && std::string(b2) == "30");
    const auto [f3, b3] = forward_backward_by_set(tag, {"maxlength"});
    CHECK(!f3 && !b3);
}

TEST_CASE("evaluate_way combines all per-way rules") {
    CHECK(eval({}).drop == WayDrop::kNoHighway);
    CHECK(eval({{"highway", "track"}}).drop == WayDrop::kNotRoutable);

    const WayModel p = eval({{"highway", "primary"}});
    CHECK(p.drop == WayDrop::kKept && p.dir == kBoth);
    CHECK(p.speed_fwd_kmh == 65.0 && p.speed_bwd_kmh == 65.0 && !p.maxspeed_used);

    // Sperren für den ganzen Way
    CHECK(eval({{"highway", "primary"}, {"area", "yes"}}).drop == WayDrop::kArea);
    CHECK(eval({{"highway", "primary"}, {"construction", "yes"}}).drop == WayDrop::kConstruction);
    CHECK(eval({{"highway", "primary"}, {"construction", "minor"}}).drop == WayDrop::kKept);
    CHECK(eval({{"highway", "primary"}, {"railway", "construction"}}).drop == WayDrop::kConstruction);
    CHECK(eval({{"highway", "primary"}, {"oneway", "reversible"}}).drop == WayDrop::kReversible);
    CHECK(eval({{"highway", "primary"}, {"impassable", "yes"}}).drop == WayDrop::kImpassable);
    CHECK(eval({{"highway", "service"}, {"service", "emergency_access"}}).drop == WayDrop::kEmergencyAccess);

    // Tempo je Richtung, Rangfolge der Keys, Faktor 0,8, Belag
    const WayModel s = eval({{"highway", "primary"}, {"maxspeed", "50"}, {"maxspeed:backward", "30"}});
    CHECK(near(s.speed_fwd_kmh, 40.0) && near(s.speed_bwd_kmh, 24.0) && s.maxspeed_used);
    const WayModel adv = eval({{"highway", "primary"}, {"maxspeed", "100"}, {"maxspeed:advisory", "70"}});
    CHECK(near(adv.speed_fwd_kmh, 56.0) && near(adv.speed_bwd_kmh, 56.0));
    CHECK(near(eval({{"highway", "residential"}, {"maxspeed:type", "DE:urban"}}).speed_fwd_kmh, 40.0));
    const WayModel sett = eval({{"highway", "primary"}, {"surface", "sett"}});
    CHECK(sett.speed_fwd_kmh == 40.0 && sett.surface_capped);
    const WayModel slow = eval({{"highway", "residential"}, {"surface", "sett"}});
    CHECK(slow.speed_fwd_kmh == 25.0 && !slow.surface_capped);   // Klasse schon langsamer

    // Einbahn
    const WayModel mw = eval({{"highway", "motorway"}});
    CHECK(mw.dir == kFwd && mw.implied_oneway);
    CHECK(eval({{"highway", "primary"}, {"oneway", "yes"}, {"oneway:motorcar", "no"}}).dir == kBoth);

    // Zugang je Richtung
    const WayModel ab = eval({{"highway", "primary"}, {"motorcar:backward", "no"}});
    CHECK(ab.drop == WayDrop::kKept && ab.dir == kFwd && ab.access_blocked == kBwd);
    CHECK(eval({{"highway", "primary"}, {"oneway", "yes"}, {"motorcar:backward", "no"}}).dir == kFwd);
    CHECK(eval({{"highway", "primary"}, {"oneway", "yes"}, {"motorcar:forward", "no"}}).drop == WayDrop::kNoDirection);
    CHECK(eval({{"highway", "primary"}, {"access", "no"}}).drop == WayDrop::kNoDirection);
    CHECK(eval({{"highway", "primary"}, {"access", "destination"}}).drop == WayDrop::kKept);
    CHECK(eval({{"highway", "primary"}, {"maxheight", "1.9"}, {"maxweight", "1.5"}}).dir == kBoth);
    CHECK(eval({{"highway", "residential"}, {"smoothness", "impassable"}}).drop == WayDrop::kNoDirection);
}

TEST_CASE("distance_m equals libosmium haversine on osmium::Location") {
    const Coord pts[] = {Coord{487758000, 91829000}, Coord{490069000, 84037000},
                         Coord{487758123, 91829456}, Coord{551477700, 150507800}, Coord{472654300, 58644200}};
    for (const Coord& a : pts)
        for (const Coord& b : pts) {
            const double osm = osmium::geom::haversine::distance(osmium::Location(a.lon, a.lat),
                                                                 osmium::Location(b.lon, b.lat));
            CHECK(distance_m(a, b) == osm);
            CHECK(distance_m(a, b) == distance_m(b, a));
        }
    CHECK(distance_m(pts[0], pts[0]) == 0.0);
    // Plausibilität: Stuttgart - Karlsruhe Luftlinie rund 62 km
    const double d = distance_m(pts[0], pts[1]);
    CHECK(d > 61000 && d < 63000);
}


// Ausschlussliste

TEST_CASE("exclusion list parses keys, pairs, comments") {
    const auto l = ExclusionList::parse("# c\nnatural\n\nhighway=street_lamp  # lamp\n power=pole\n", "t");
    CHECK(l.rules().size() == 3);
    CHECK(l.match("natural", "tree") == 0);
    CHECK(l.match("highway", "street_lamp") == 1);
    CHECK(l.match("highway", "primary") == -1);
    CHECK(l.match("power", "pole") == 2);
    CHECK(l.match("power", "tower") == -1);
}

TEST_CASE("exclusion list rejects invalid lines with line number") {
    auto fails = [](const char* text, const char* expect_line) {
        try {
            ExclusionList::parse(text, "f");
        } catch (const std::runtime_error& e) {
            return std::string(e.what()).find(expect_line) != std::string::npos;
        }
        return false;
    };
    CHECK(fails("natural\n=value\n", "f:2"));
    CHECK(fails("highway=\n", "f:1"));
    CHECK(fails("high way\n", "f:1"));
    CHECK(fails("natural\nnatural\n", "f:2"));
}


// Starke Zusammenhangskomponenten

// 0, 1, 2 eine Komponente, 3 und 4 je eigene
TEST_CASE("SCC: one-way trap is separated") {
    // 0 <-> 1 <-> 2 (zweiseitig), 2 -> 3 (Einbahn in eine Sackgasse), 4 isoliert
    std::vector<Segment> seg = {{0, 1, 1, 1, 1, kBoth}, {1, 2, 1, 1, 1, kBoth}, {2, 3, 1, 1, 1, kFwd}};
    std::vector<uint32_t> comp;
    const uint32_t n = strongly_connected_components(5, seg, comp);
    CHECK(n == 3);
    CHECK(comp[0] == comp[1]);
    CHECK(comp[1] == comp[2]);
    CHECK(comp[3] != comp[0]);
    CHECK(comp[4] != comp[0]);
    CHECK(comp[4] != comp[3]);
}


// Kompression

namespace {
    // Kette 3-0-1-2-4 mit Richtungsbits d01 und d12
    WorkGraph chain_graph(uint8_t d01, uint8_t d12) {

        WorkGraph g;
        for (int i = 0; i < 9; ++i) g.coord.push_back(Coord{480000000 + i * 1000, 90000000});
        g.seg = {{3, 0, 10.0, 1.04, 2.08, d01}, {0, 1, 20.0, 2.0, 4.0, d01}, {1, 2, 30.0, 3.0, 6.0, d12},
                 {2, 4, 40.0, 4.0, 8.0, d12},  {3, 5, 5.0, 0.5, 0.5, kBoth}, {3, 7, 5.0, 0.5, 0.5, kBoth},
                 {4, 6, 5.0, 0.5, 0.5, kBoth}, {4, 8, 5.0, 0.5, 0.5, kBoth}};
        g.keep.assign(9, 0);
        return g;
    }
}

// Kette wird ein Segment, Rundung erst auf exakter Summe
TEST_CASE("compression merges a two-way chain and sums exactly") {
    Protocol p;
    WorkGraph g = chain_graph(kBoth, kBoth);
    const FinalGraph f = compress_and_build(std::move(g), p);
    CHECK(f.node_count() == 6);   // 3, 4, 5, 6, 7, 8
    const uint32_t a = f.final_of_work[3], b = f.final_of_work[4];
    bool found = false;
    for (uint32_t e = f.head[a]; e < f.head[a + 1]; ++e) {
        if (f.target[e] != b) continue;
        found = true;
        CHECK(f.weight[0][e] == 100);       // Zeit: 1.04+2+3+4 = 10.04 s -> 100 ds (einmal gerundet)
        CHECK(f.weight[1][e] == 1000);      // Strecke: 100 m = 1000 dm
        CHECK(f.geom_ref[0][e] == f.geom_ref[1][e]);   // keine Parallele: dieselbe Straße
        const uint32_t s = f.geom_ref[0][e] >> 1;
        CHECK(f.seg_length[s] == 1000);
        CHECK(f.seg_time[2 * s] == 100 && f.seg_time[2 * s + 1] == 201);   // 10.04 s bzw. 20.08 s
        CHECK(f.geom_head[s + 1] - f.geom_head[s] == 3);   // Zwischenpunkte 0, 1, 2
        CHECK(std::abs(f.geom_frac[f.geom_head[s]] - 1.04 / 10.04) < 1e-6);
        CHECK(std::abs(f.geom_frac_ba[f.geom_head[s]] - 2.08 / 20.08) < 1e-6);
        CHECK(std::abs(f.geom_frac_len[f.geom_head[s]] - 10.0 / 100.0) < 1e-6);
    }
    CHECK(found);
    bool back = false;
    for (uint32_t e = f.head[b]; e < f.head[b + 1]; ++e)
        if (f.target[e] == a) { back = true; CHECK(f.weight[0][e] == 201 && f.weight[1][e] == 1000); }   // 20.08 s, 100 m
    CHECK(back);
}

TEST_CASE("parallel roads: time keeps the fastest, distance the shortest") {
    // Zwei parallele Straßen zwischen 0 und 1
    Protocol p;
    WorkGraph g;
    for (int i = 0; i < 5; ++i) g.coord.push_back(Coord{480000000 + i * 1000, 90000000});
    g.seg = {{0, 1, 100.0, 20.0, 20.0, kBoth}, {0, 2, 75.0, 5.0, 5.0, kBoth}, {2, 1, 75.0, 5.0, 5.0, kBoth},
             {0, 3, 5.0, 0.5, 0.5, kBoth},     {1, 4, 5.0, 0.5, 0.5, kBoth}};
    g.keep.assign(5, 0);
    const FinalGraph f = compress_and_build(std::move(g), p);
    CHECK(f.node_count() == 4);
    CHECK(f.segment_count() == 4);
    CHECK(f.edge_count() == 6);   // je (Quelle, Ziel) genau eine Kante, in beiden Metriken
    const uint32_t a = f.final_of_work[0], b = f.final_of_work[1];
    for (uint32_t e = f.head[a]; e < f.head[a + 1]; ++e) {
        if (f.target[e] != b) continue;
        CHECK(f.weight[0][e] == 100);    // Zeit: Umweg über 2 (10 s)
        CHECK(f.weight[1][e] == 1000);   // Strecke: direkte Straße (100 m)
        CHECK(f.seg_length[f.geom_ref[0][e] >> 1] == 1500);
        CHECK(f.seg_length[f.geom_ref[1][e] >> 1] == 1000);
    }
}

// Knoten bleiben bei Richtungswechsel oder keep
TEST_CASE("compression keeps nodes where direction changes and POI anchors") {
    Protocol p;
    WorkGraph g = chain_graph(kBoth, kFwd);   // ab Knoten 1 Einbahn -> 1 bleibt
    FinalGraph f = compress_and_build(std::move(g), p);
    CHECK(f.final_of_work[1] != kNoNode);
    CHECK(f.final_of_work[0] == kNoNode);
    CHECK(f.final_of_work[2] == kNoNode);

    WorkGraph g2 = chain_graph(kBoth, kBoth);
    g2.keep[1] = 1;                            // POI-Anbindung
    f = compress_and_build(std::move(g2), p);
    CHECK(f.final_of_work[1] != kNoNode);
    CHECK(f.node_count() == 7);
}

TEST_CASE("weight rounding: deciseconds, at least 1") {
    CHECK(round_weight_ds(0.0) == 1);
    CHECK(round_weight_ds(0.04) == 1);
    CHECK(round_weight_ds(0.06) == 1);
    CHECK(round_weight_ds(0.15) == 2);
    CHECK(round_weight_ds(12.34) == 123);
    CHECK(round_length_dm(12.34) == 123);
}


// Projektion und POI-Anbindung

TEST_CASE("projection onto a segment") {
    const Coord a{480000000, 90000000}, b{480000000, 90100000};   // 0.01 Grad Länge nach Osten
    double alpha, dist;
    project_point(Coord{480010000, 90050000}, a, b, alpha, dist);  // 0.001 Grad nördlich der Mitte
    CHECK(std::abs(alpha - 0.5) < 1e-9);
    CHECK(std::abs(dist - 111.19) < 0.1);
    project_point(Coord{480000000, 89000000}, a, b, alpha, dist);  // westlich von a
    CHECK(alpha == 0.0);
}

// Knoten 0-1-2-3 nach Osten, 1-2 und 2-3 Autobahn (2 und 3 keine Anker)
TEST_CASE("anchoring: nearest way node, no motorway nodes, max 500 m") {
    Protocol p;
    WorkGraph g;
    g.coord = {Coord{480000000, 90000000}, Coord{480000000, 90040000}, Coord{480000000, 90080000},
               Coord{480000000, 90160000}};
    for (uint32_t i = 0; i + 1 < 4; ++i) {
        const double L = distance_m(g.coord[i], g.coord[i + 1]);
        Segment s{i, i + 1, L, L / 10.0, L / 10.0, kBoth};
        s.motorway = i > 0;
        g.seg.push_back(s);
    }
    g.keep.assign(4, 0);

    PoiSet pois;
    auto add = [&](Coord c) {
        pois.osm_id.push_back(int64_t(pois.osm_id.size())); pois.osm_type.push_back(kPoiNode);
        pois.coord.push_back(c); pois.tag_head.push_back(0);
    };
    add(Coord{480000000, 90000000});   // auf Knoten 0
    add(Coord{480005000, 90040000});   // 55 m nördlich von 1
    add(Coord{480005000, 90010000});   // zwischen 0 und 1, näher an 0
    add(Coord{480001000, 90080000});   // neben Autobahnknoten 2
    add(Coord{480001000, 90160000});   // neben Autobahnknoten 3, kein Knoten innerhalb 500 m

    const SnapResult r = snap_pois(g, pois, SnapParams{}, p);
    CHECK(g.node_count() == 4);
    CHECK(g.seg.size() == 3);
    CHECK(r.anchor[0] == 0);
    CHECK(r.dist_m[0] == 0.0f);
    CHECK(r.anchor[1] == 1);
    CHECK(r.anchor[2] == 0);
    CHECK(r.anchor[3] == 1);
    CHECK(r.dist_m[3] > 290.0f);
    CHECK(r.anchor[4] == kNoNode);
    CHECK(g.keep[0] == 1);
    CHECK(g.keep[1] == 1);
    CHECK(g.keep[2] == 0);
    CHECK(g.keep[3] == 0);
}


// Binärdatei

// Schreiben, zurücklesen, falsche Elementgröße muss scheitern
TEST_CASE("binary format round trip") {
    const std::string path = "sr_test_roundtrip.srd";
    std::vector<uint32_t> a = {1, 2, 3, 0xffffffffu};
    std::vector<Coord> c = {Coord{1, 2}, Coord{-3, 4}};
    std::vector<double> empty;
    {
        sr::bin::Writer w;
        w.add("a", a);
        w.add("c", c);
        w.add("empty", empty);
        w.add_text("meta", "x=1\n");
        w.write(path);
    }
    sr::bin::Reader r(path);
    CHECK(r.read<uint32_t>("a") == a);
    const auto c2 = r.read<Coord>("c");
    CHECK(c2.size() == 2 && c2[1].lat == -3 && c2[1].lon == 4);
    CHECK(r.read<double>("empty").empty());
    CHECK(r.read_text("meta") == "x=1\n");
    bool threw = false;
    try { r.read<uint64_t>("a"); } catch (const std::runtime_error&) { threw = true; }
    CHECK(threw);   // falsche Elementgröße wird erkannt
    std::remove(path.c_str());
}
