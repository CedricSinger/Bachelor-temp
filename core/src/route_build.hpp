#pragma once
// Route aus gefundener Zustandskette bauen (für alle Suchen gleich)

#include "sr/dataset.hpp"
#include "sr/query.hpp"
#include "sr/sequenced_route.hpp"

#include <cstdint>
#include <vector>

namespace sr::detail {

    // Schritt: Kante nach node oder (kNoEdge) Stopp an node erledigt
    struct Step { uint32_t edge, node, stop; };

    // Originalkante über Ziel und Gewicht wiederfinden
    uint32_t find_edge(const Dataset& d, const MetricGraph& graph, uint32_t u, uint32_t v, uint32_t w);

    // Füllt Zeit, Länge, Knoten, Kanten, Besuche und Geometrie (first = kNoNode -> direkter Weg)
    void build_route(const Dataset& d, const PreparedQuery& q, uint32_t first, const std::vector<Step>& steps,
                     bool with_geometry, Route& r);

}  // namespace sr::detail
