// Tests: Tag-Filter und Snapping auf kleinem Handdatensatz

#include "test.hpp"

#include "sr/dataset.hpp"
#include "sr/snapping.hpp"
#include "sr/tag_filter.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace sr;

namespace {

    // Dictionary setzen
    void set_dict(Dataset& d, const std::vector<std::string>& strings) {
        d.dict_head = {0};
        d.dict_chars.clear();
        for (const auto& s : strings) {
            d.dict_chars.insert(d.dict_chars.end(), s.begin(), s.end());
            d.dict_head.push_back(uint32_t(d.dict_chars.size()));
        }
        d.dict_sorted.resize(strings.size());
        for (uint32_t i = 0; i < strings.size(); ++i) d.dict_sorted[i] = i;
        std::sort(d.dict_sorted.begin(), d.dict_sorted.end(), [&](uint32_t a, uint32_t b) { return strings[a] < strings[b]; });
    }

    // 4 POIs an 3 Knoten, nur POIs und Kategorie-Index
    Dataset tag_dataset() {
        Dataset d;
        set_dict(d, {"amenity", "fuel", "brand", "Aral", "shop", "kiosk", "Shell"});
        d.node_coord.assign(3, Coord{480000000, 90000000});
        d.head = {0, 0, 0, 0};
        d.geom_head = {0};
        d.poi_anchor = {0, 0, 1, 2};
        d.poi_tag_head = {0, 2, 4, 6, 7};
        d.poi_tag = {{0, 1}, {2, 6}, {4, 5}, {2, 3}, {0, 1}, {2, 3}, {4, 5}};
        d.kv_pair = {{0, 1}, {2, 3}, {2, 6}, {4, 5}};
        d.kv_head = {0, 2, 4, 5, 7};
        d.kv_node = {0, 1, 0, 1, 0, 0, 2};
        d.key = {0, 2, 4};
        d.key_head = {0, 2, 4, 6};
        d.key_node = {0, 1, 0, 1, 0, 2};
        d.build_derived();
        return d;
    }

    std::vector<uint32_t> run(const Dataset& d, const char* text) {
        return evaluate_filter(d, parse_tag_filter(d, text).filter);
    }

}  // namespace

TEST_CASE("dictionary lookup by binary search") {
    const Dataset d = tag_dataset();
    CHECK(d.find_string("brand").value() == 2);
    CHECK(d.find_string("Aral").value() == 3);
    CHECK(!d.find_string("bran").has_value());
    CHECK(!d.find_string("zzz").has_value());
}

TEST_CASE("tag filter: key=value and key=*") {
    const Dataset d = tag_dataset();
    CHECK(run(d, "amenity=fuel") == (std::vector<uint32_t>{0, 1}));
    CHECK(run(d, "brand=Shell") == (std::vector<uint32_t>{0}));
    CHECK(run(d, "  shop = kiosk ") == (std::vector<uint32_t>{0, 2}));
    CHECK(run(d, "brand") == (std::vector<uint32_t>{0, 1}));
    CHECK(run(d, "brand=*") == (std::vector<uint32_t>{0, 1}));
}

TEST_CASE("tag filter: matching a single POI") {
    const Dataset d = tag_dataset();
    const TagFilter aral = parse_tag_filter(d, "brand=Aral").filter;
    CHECK(!poi_matches_filter(d, 0, aral));
    CHECK(poi_matches_filter(d, 1, aral));
    CHECK(poi_matches_filter(d, 2, aral));
    const TagFilter shop = parse_tag_filter(d, "shop").filter;
    CHECK(!poi_matches_filter(d, 0, shop));
    CHECK(poi_matches_filter(d, 1, shop));
}

TEST_CASE("tag filter: unknown strings and syntax errors") {
    const Dataset d = tag_dataset();
    ParsedFilter pf = parse_tag_filter(d, "amenity=charging_station");
    CHECK(pf.ok());
    CHECK(!pf.filter.known);
    CHECK(pf.unknown.size() == 1);
    CHECK(evaluate_filter(d, pf.filter).empty());
    CHECK(!poi_matches_filter(d, 0, pf.filter));
    pf = parse_tag_filter(d, "tourism");
    CHECK(pf.ok() && !pf.filter.known && pf.unknown.size() == 1);
    CHECK(!parse_tag_filter(d, "amenity=fuel & brand=Aral").ok());
    CHECK(!parse_tag_filter(d, "shop | brand=Shell").ok());
    CHECK(!parse_tag_filter(d, "=fuel").ok());
    CHECK(!parse_tag_filter(d, "amenity=").ok());
    CHECK(!parse_tag_filter(d, "  ").ok());
    std::string err;
    const TextFilter tf = parse_text_filter("a=b=c", err);
    CHECK(err.empty() && tf.key == "a" && tf.value == "b=c" && !tf.any_value);
}

// Snapping auf einem Segment mit Zwischenpunkt (Zeit bis Mitte 25 %, Länge 50 %)
TEST_CASE("snapping: time and length fractions follow geom_frac / geom_frac_len") {
    Dataset d;
    set_dict(d, {});
    d.node_coord = {Coord{480000000, 90000000}, Coord{480000000, 90200000}};   // a, b
    d.head = {0, 1, 2};
    for (auto& g : d.graphs) {
        g.edges = {Edge{1, 100}, Edge{0, 100}};
        g.edge_geom = {0u << 1, (0u << 1) | kGeomReversedBit};
    }
    d.seg_length = {1000};
    d.seg_time = {100, 100};
    d.geom_head = {0, 1};
    d.geom_coord = {Coord{480000000, 90100000}};   // Mittelpunkt
    d.geom_frac = {0.25f};                         // erste Hälfte schneller
    d.geom_frac_ba = {0.25f};
    d.geom_frac_len = {0.5f};                      // Mittelpunkt = halbe Länge
    d.geom_ends = {SegEnds{0, 1}};
    d.poi_tag_head = {0};
    d.kv_head = {0};
    d.key_head = {0};
    d.build_derived();

    SnapIndex idx;
    idx.build(d);
    CHECK(idx.piece_count() == 2);   // a-Mitte und Mitte-b
    SnapPoint s = idx.snap(d, Coord{480010000, 90050000});   // über Mitte des ersten Stücks
    CHECK(s.found);
    CHECK(s.seg == 0 && s.node_a == 0 && s.node_b == 1);
    CHECK(std::abs(s.frac_ab - 0.125) < 1e-6 && std::abs(s.frac_ba - 0.125) < 1e-6);
    CHECK(std::abs(s.frac_len - 0.25) < 1e-6);
    CHECK(s.frac(Metric::kDistance, false) == s.frac_len && s.frac(Metric::kTime, true) == s.frac_ba);   // frac(metrik, richtung) wählt passenden Anteil
    CHECK(std::abs(s.dist_m - 111.19) < 0.2);                 // 0.001 Grad Breite ~ 111.19 m
    s = idx.snap(d, Coord{479990000, 90150000});              // unter Mitte des zweiten Stücks
    CHECK(std::abs(s.frac_ab - 0.625) < 1e-6);
    CHECK(std::abs(s.frac_len - 0.75) < 1e-6);
    s = idx.snap(d, Coord{480000000, 89000000});              // weit westlich von a
    CHECK(s.frac_ab == 0.0 && s.frac_ba == 0.0);              // Lotfußpunkt = a selbst
}
