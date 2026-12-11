#pragma once
// Snapping: beliebige Koordinate auf Lotfußpunkt der nächsten Straße legen (über Gitter der Segmentstücke)
// Teilkosten durch lineare Interpolation der Anteile an den Zwischenpunkten

#include "sr/dataset.hpp"
#include "sr/piece_grid.hpp"

#include <cstdint>

namespace sr {

    struct SnapPoint {
        bool found = false;
        uint32_t seg = 0;
        uint32_t piece = 0;     // Stück k des Segments (zwischen Punkt k und k + 1)
        uint32_t node_a = kNoNode, node_b = kNoNode;
        double frac_ab = 0.0;   // Zeitanteil a -> Punkt bei a->b
        double frac_ba = 0.0;   // Zeitanteil a -> Punkt bei b->a
        double frac_len = 0.0;  // Längenanteil a -> Punkt
        // Anteil für Metrik und Richtung
        double frac(Metric m, bool ba) const { return m == Metric::kDistance ? frac_len : (ba ? frac_ba : frac_ab); }
        Coord point;            // Lotfußpunkt
        double dist_m = 0.0;    // Abstand Anfragepunkt -> Lotfußpunkt
    };

    class SnapIndex {
    public:
        // Gitter einmal beim Start bauen (Zelle 0,002 Grad ~ 220 m)
        void build(const Dataset& d, double cell_deg = 0.002);
        SnapPoint snap(const Dataset& d, Coord p, uint64_t* cells_scanned = nullptr) const;
        uint64_t memory_bytes() const { return grid_.memory_bytes(); }
        uint64_t piece_count() const { return pieces_; }

    private:
        static uint32_t segment_of_piece(const Dataset& d, uint32_t p);     // Binärsuche
        static Coord point(const Dataset& d, uint32_t s, uint32_t k);       // Punkt k von Segment s (0 = a)
        static double frac_at(const Dataset& d, uint32_t s, uint32_t k, int which);     // 0 = Zeit a->b, 1 = Zeit b->a, 2 = Länge

        PieceGrid grid_;
        uint64_t pieces_ = 0;
    };

}  // namespace sr
