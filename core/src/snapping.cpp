#include "sr/snapping.hpp"

#include <cmath>
#include <stdexcept>
#include <utility>
#include <vector>

namespace sr {

    // Stück p -> Segment per Binärsuche
    uint32_t SnapIndex::segment_of_piece(const Dataset& d, uint32_t p) {
        uint32_t lo = 0, hi = d.segment_count();
        while (hi - lo > 1) {
            const uint32_t mid = lo + (hi - lo) / 2;
            if (d.geom_head[mid] + mid <= p) lo = mid; else hi = mid;
        }
        return lo;
    }

    Coord SnapIndex::point(const Dataset& d, uint32_t s, uint32_t k) {
        const uint32_t cnt = d.geom_head[s + 1] - d.geom_head[s];
        if (k == 0) return d.node_coord[d.geom_ends[s].a];
        if (k == cnt + 1) return d.node_coord[d.geom_ends[s].b];
        return d.geom_coord[d.geom_head[s] + k - 1];
    }

    // Anteil zwischen a und Punkt k
    double SnapIndex::frac_at(const Dataset& d, uint32_t s, uint32_t k, int which) {
        const uint32_t cnt = d.geom_head[s + 1] - d.geom_head[s];
        if (k == 0) return 0.0;
        if (k == cnt + 1) return 1.0;
        // Ohne ba/len-Anteile (Tests) gilt Zeitanteil a->b
        const std::vector<float>& f = (which == 1 && !d.geom_frac_ba.empty()) ? d.geom_frac_ba
                                    : (which == 2 && !d.geom_frac_len.empty()) ? d.geom_frac_len : d.geom_frac;
        return f[d.geom_head[s] + k - 1];
    }

    // Gitter über alle Stücke bauen
    void SnapIndex::build(const Dataset& d, double cell_deg) {
        const uint32_t S = d.segment_count();
        pieces_ = uint64_t(S) + d.geom_coord.size();
        if (pieces_ >= 0xffffffffull) throw std::runtime_error("snap index: too many pieces");
        // Stück -> Segment nur während Aufbau
        std::vector<uint32_t> piece_seg(pieces_);
        for (uint32_t s = 0; s < S; ++s)
            for (uint32_t p = d.geom_head[s] + s; p < d.geom_head[s + 1] + s + 1; ++p) piece_seg[p] = s;
        BBox box;
        for (const auto& c : d.node_coord) box.extend(c);
        for (const auto& c : d.geom_coord) box.extend(c);
        // Alle Segmente  ins Gitter (auch verworfene Parallelen)
        grid_.build(uint32_t(pieces_), [&](uint32_t p) {
            const uint32_t s = piece_seg[p], k = p - (d.geom_head[s] + s);
            return std::pair<Coord, Coord>(point(d, s, k), point(d, s, k + 1));
        }, box, cell_deg);
    }

    // found = false nur wenn Gitter leer
    SnapPoint SnapIndex::snap(const Dataset& d, Coord p, uint64_t* cells_scanned) const {
        SnapPoint r;
        const PieceGrid::Hit h = grid_.nearest(p, [&](uint32_t piece) {
            const uint32_t s = segment_of_piece(d, piece), k = piece - (d.geom_head[s] + s);
            return std::pair<Coord, Coord>(point(d, s, k), point(d, s, k + 1));
        }, cells_scanned);
        if (!h.found()) return r;
        const uint32_t s = segment_of_piece(d, h.piece), k = h.piece - (d.geom_head[s] + s);
        const Coord a = point(d, s, k), b = point(d, s, k + 1);
        const double a0 = frac_at(d, s, k, 0), a1 = frac_at(d, s, k + 1, 0);
        const double b0 = frac_at(d, s, k, 1), b1 = frac_at(d, s, k + 1, 1);
        const double l0 = frac_at(d, s, k, 2), l1 = frac_at(d, s, k + 1, 2);
        r.found = true;
        r.seg = s;
        r.piece = k;
        r.node_a = d.geom_ends[s].a;
        r.node_b = d.geom_ends[s].b;
        // Anteile linear interpolieren
        r.frac_ab = a0 + h.alpha * (a1 - a0);
        r.frac_ba = b0 + h.alpha * (b1 - b0);
        r.frac_len = l0 + h.alpha * (l1 - l0);
        r.point.lat = int32_t(std::llround(double(a.lat) + h.alpha * (double(b.lat) - double(a.lat))));
        r.point.lon = int32_t(std::llround(double(a.lon) + h.alpha * (double(b.lon) - double(a.lon))));
        r.dist_m = h.dist_m;
        return r;
    }

}  // namespace sr
