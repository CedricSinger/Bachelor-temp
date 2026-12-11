#include "snap.hpp"

#include "sr/piece_grid.hpp"
#include "sr/system_info.hpp"

#include <utility>

namespace sr::prep {

    SnapResult snap_pois(WorkGraph& g, const PoiSet& pois, const SnapParams& params, Protocol& proto) {
        sr::sys::Timer t;
        const uint32_t P = pois.size();
        const uint32_t n = g.node_count();
        // Ergebnis vorbelegen falls kein Anker gefunden wird
        SnapResult res;
        res.anchor.assign(P, kNoNode);
        res.dist_m.assign(P, 0.0f);

        // 1. Keine direkte Anbindung an Autobahnen
        std::vector<uint8_t> anchorable(n, 0);
        for (const Segment& s : g.seg)
            if (!s.motorway) anchorable[s.a] = anchorable[s.b] = 1;

        // Grid aufbauen und mit ankerbaren Knoten füllen (sr/piece_grid.hpp)
        BBox box;
        for (const auto& c : g.coord) box.extend(c);
        for (const auto& c : pois.coord) box.extend(c);
        auto ends = [&](uint32_t v) { return std::pair<Coord, Coord>(g.coord[v], g.coord[v]); };
        PieceGrid grid;
        grid.build(n, ends, box, params.cell_deg, [&](uint32_t v) { return anchorable[v] != 0; });

        // Nächster ankerbarer Knoten per Ringsuche
        uint64_t snapped = 0;
        for (uint32_t i = 0; i < P; ++i) {
            const PieceGrid::Hit h = grid.nearest(pois.coord[i], ends, nullptr, params.max_snap_m);
            if (!h.found()) continue;       // kein Knoten innerhalb max_snap_m
            res.anchor[i] = h.piece;
            res.dist_m[i] = float(distance_m(pois.coord[i], g.coord[h.piece]));     // Gespeichert wird Haversine-Abstand (Ringsuche rechnet in Plattkarte)
            g.keep[h.piece] = 1;                                                    // Anker-Knoten markieren dass er nicht wegkomprimiert wird
            ++snapped;
        }

        proto.stage("K5 POI anchoring", t.seconds(), {.pois = snapped});
        return res;
    }

}  // namespace sr::prep
