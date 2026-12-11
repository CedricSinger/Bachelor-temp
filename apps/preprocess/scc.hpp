#pragma once
// Nur größte stark zusammenhängende Komponente behalten (Tarjan, iterativ)

#include "protocol.hpp"
#include "work_graph.hpp"

#include <cstdint>
#include <vector>

namespace sr::prep {

    // Komponenten-ID je Knoten, gibt Anzahl zurück
    uint32_t strongly_connected_components(uint32_t n, const std::vector<Segment>& seg,
                                           std::vector<uint32_t>& comp);

    // Nur größte Komponente behalten, Knoten neu nummerieren
    void keep_largest_scc(WorkGraph& g, Protocol& proto);

}  // namespace sr::prep
