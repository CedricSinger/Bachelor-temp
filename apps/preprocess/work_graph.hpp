#pragma once
// Arbeitsgraph der Vorverarbeitung: ungerichtete Segmente mit Richtungsbits, exakte Längen und Zeiten

#include "string_dict.hpp"

#include "sr/dataset_format.hpp"
#include "sr/geo.hpp"

#include <osmium/geom/haversine.hpp>

#include <cstdint>
#include <vector>

namespace sr::prep {

    // Großkreisabstand in Metern
    inline double distance_m(Coord a, Coord b) {
        return osmium::geom::haversine::distance(osmium::geom::Coordinates{a.lon_deg(), a.lat_deg()},
                                                 osmium::geom::Coordinates{b.lon_deg(), b.lat_deg()});
    }
    // Erdradius muss zu core passen
    static_assert(kEarthRadiusM == osmium::geom::haversine::EARTH_RADIUS_IN_METERS,
                  "sr::kEarthRadiusM must match libosmium's haversine radius");

    struct Segment {
        uint32_t a = 0, b = 0;
        double len_m = 0.0;
        double time_ab = 0.0;   // a -> b
        double time_ba = 0.0;   // b -> a
        uint8_t dir = 0;        // Bit 0: a -> b, Bit 1: b -> a
        uint8_t motorway = 0;   // kein POI-Anker
    };

    struct WorkGraph {
        std::vector<Coord> coord;
        std::vector<Segment> seg;
        std::vector<uint8_t> keep;     // POI-Anker, nicht wegkomprimieren

        uint32_t node_count() const { return static_cast<uint32_t>(coord.size()); }
        uint64_t directed_edge_count() const {
            uint64_t m = 0;
            for (const auto& s : seg) m += (s.dir & 1) + ((s.dir >> 1) & 1);
            return m;
        }
    };

    // Richtungsbits aus Sicht von from
    inline uint8_t oriented_dir(const Segment& s, uint32_t from) {
        if (s.a == from) return s.dir;
        return static_cast<uint8_t>(((s.dir & 1) << 1) | ((s.dir >> 1) & 1));
    }
    inline uint32_t other_end(const Segment& s, uint32_t v) { return s.a == v ? s.b : s.a; }
    inline double time_from(const Segment& s, uint32_t from) { return s.a == from ? s.time_ab : s.time_ba; }
    inline double time_towards(const Segment& s, uint32_t from) { return s.a == from ? s.time_ba : s.time_ab; }

    // Alle POIs (Index = POI-Nummer)
    struct PoiSet {
        std::vector<int64_t> osm_id;
        std::vector<uint8_t> osm_type;
        std::vector<Coord> coord;            // Fläche: Schwerpunkt
        std::vector<uint32_t> tag_head{0};
        std::vector<TagPair> tags;
        StringDict dict;

        uint32_t size() const { return static_cast<uint32_t>(osm_id.size()); }
    };

}  // namespace sr::prep
