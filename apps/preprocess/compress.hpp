#pragma once
// Graph komprimieren (Knoten vom Grad 2 entfernen), Gewichte runden, CSR je Metrik aufbauen
// Bei parallelen Kanten behält jede Metrik nur die beste

#include "protocol.hpp"
#include "work_graph.hpp"

#include <cstdint>
#include <vector>

namespace sr::prep {

    struct FinalGraph {
        std::vector<Coord> coord;
        std::vector<uint32_t> head;
        std::vector<uint32_t> target;

        // Je Metrik (Index = sr::Metric)
        std::vector<uint32_t> weight[2];     // ds bzw. dm
        std::vector<uint32_t> geom_ref[2];   // (Segment << 1) | umgekehrt

        // Je Segment
        std::vector<uint32_t> seg_length;    // dm
        std::vector<uint32_t> seg_time;      // [2s] a->b, [2s+1] b->a in ds
        std::vector<uint32_t> geom_head;
        std::vector<Coord> geom_coord;
        std::vector<float> geom_frac;        // Zeitanteil a->b bis Zwischenpunkt
        std::vector<float> geom_frac_ba;     // Zeitanteil b->a bis Zwischenpunkt
        std::vector<float> geom_frac_len;    // Längenanteil bis Zwischenpunkt
        std::vector<SegEnds> geom_ends;
        std::vector<uint32_t> final_of_work; // alter Knoten -> neuer oder kNoNode

        uint32_t node_count() const { return static_cast<uint32_t>(coord.size()); }
        uint64_t edge_count() const { return target.size(); }
        uint64_t segment_count() const { return seg_length.size(); }
    };

    // Verbraucht den Arbeitsgraphen, compress = false -> jeder OSM-Wegpunkt bleibt Knoten
    FinalGraph compress_and_build(WorkGraph&& g, Protocol& proto, bool compress = true);

    // Rundung (für Tests sichtbar)
    uint32_t round_weight_ds(double seconds);
    uint32_t round_length_dm(double meters);

}  // namespace sr::prep
