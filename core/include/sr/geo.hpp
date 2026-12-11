#pragma once

#include <cstdint>

namespace sr {

    // Koordinaten als int32 (8 Byte statt 16, verlustfrei da OSM nur 7 Nachkommastellen speichert)
    struct Coord {
        int32_t lat = undefined;   // 1e-7 Grad
        int32_t lon = undefined;   // 1e-7 Grad

        // INT32_MAX steht für "keine Koordinate" (wie in osmium::Location)
        static constexpr int32_t undefined = 2147483647;

        bool valid() const { return lat != undefined && lon != undefined; }

        double lat_deg() const { return static_cast<double>(lat) / 10000000; }

        double lon_deg() const { return static_cast<double>(lon) / 10000000; }
    };
    static_assert(sizeof(Coord) == 8);

    // Erdradius in Metern (wie osmium::geom::haversine::EARTH_RADIUS_IN_METERS)
    // Für Meter-je-Grad-Umrechnung im Snapping-Gitter verwendet
    constexpr double kEarthRadiusM = 6372797.560856;

}  // namespace sr