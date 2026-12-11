#pragma once
// POIs an nächsten vorhandenen OSM-Wegknoten anbinden (keine neuen Knoten, keine Segmentteilung)
// Knoten an denen nur motorway/motorway_link hängt sind keine Anker

#include "protocol.hpp"
#include "work_graph.hpp"

#include <cstdint>
#include <vector>

namespace sr::prep {

    struct SnapParams {
        double max_snap_m = 500.0;      // Maximale Entfernung zum Anker (weiter entfernte POIs werden nicht angebunden)
        double cell_deg = 0.002;        // Gitterzelle (Breitengrad-Richtung)
    };

    struct SnapResult {
        std::vector<uint32_t> anchor;   // je POI: Knoten im WorkGraph oder kNoNode
        std::vector<float> dist_m;      // Haversine von POIs zu ihren Anbindungsknoten
    };

    SnapResult snap_pois(WorkGraph& g, const PoiSet& pois, const SnapParams& params, Protocol& proto);

}  // namespace sr::prep
