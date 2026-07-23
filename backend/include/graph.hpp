#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
#include <cmath>

namespace routenplaner {

class POICollection;

    // Dichter Knoten-Index (0..N-1). Ersetzt die sparse 64-bit-OSM-IDs im
    // Kern: alle Kern-Datenstrukturen (CSR, dist/prev im Dijkstra) sind damit
    // direkt array-indizierbar statt gehasht.
    using NodeId = uint32_t;
    static constexpr NodeId INVALID_NODE = 0xFFFFFFFFu;

    struct LatLng {
        double lat = 0.0;
        double lng = 0.0;

        double distance_to(const LatLng& other) const;
    };

    // Graph in CSR-Darstellung (Compressed Sparse Row / Adjazenz-Array):
    //   head_[v] .. head_[v+1]-1  = Kantenindizes des Knotens v
    //   target_[e], weight_[e]    = Ziel und Reisezeit (Sekunden) der Kante e
    // Vorteil ggü. unordered_map-pro-Knoten: zusammenhaengender Speicher und
    // direkter Array-Zugriff statt Hashing im Dijkstra-Hotloop.
    class Graph {
    public:
        // ---- Aufbau (waehrend des PBF-Ladens) ----
        // Knoten anlegen/nachschlagen; gibt den dichten Index zurueck (dedupliziert
        // ueber die OSM-ID). Kanten werden zunaechst nur gesammelt.
        NodeId add_node(uint64_t osm_id, double lat, double lng);
        void add_edge(NodeId from, NodeId to, double weight);
        void add_edge_both_ways(NodeId from, NodeId to, double weight);
        // Aus den gesammelten Kanten das CSR bauen (einmalig nach dem Laden).
        void finalize();

        // Netzweite Hoechstgeschwindigkeit (m/s): obere Schranke fuer die
        // Umrechnung Zeit->Meter der Bounding-Box (Superset-Garantie).
        void note_speed_mps(double mps) { if (mps > max_speed_mps_) max_speed_mps_ = mps; }
        double max_speed_mps() const {
            return max_speed_mps_ > 0.0 ? max_speed_mps_ : (130.0 / 3.6);
        }

        // ---- Abfrage ----
        // Leichtgewichtige Sicht auf die Nachbarn eines Knotens: iteriert direkt
        // ueber die CSR-Arrays, jede Referenz liefert {target_node, weight}.
        struct NeighborRange {
            const NodeId* tgt;
            const double* wgt;
            uint32_t b, e;
            struct Ref { NodeId target_node; double weight; };
            struct Iter {
                const NodeId* tgt; const double* wgt; uint32_t i;
                Ref  operator*()  const { return { tgt[i], wgt[i] }; }
                Iter& operator++()       { ++i; return *this; }
                bool operator!=(const Iter& o) const { return i != o.i; }
            };
            Iter begin() const { return { tgt, wgt, b }; }
            Iter end()   const { return { tgt, wgt, e }; }
        };
        NeighborRange neighbors(NodeId v) const {
            return { target_.data(), weight_.data(), head_[v], head_[v + 1] };
        }

        const LatLng& node_coords(NodeId v) const { return coords_[v]; }
        bool   has_node(NodeId v) const { return v < coords_.size(); }
        size_t node_count() const { return coords_.size(); }
        size_t edge_count() const { return target_.size(); }

        // Naechster Knoten zu einer Koordinate (dichter Index; INVALID_NODE falls
        // der Graph leer ist).
        NodeId nearest_node(double lat, double lng) const;

        // Gitter-Index ueber alle Knoten aufbauen (beschleunigt nearest_node).
        // Einmalig nach finalize() aufrufen.
        void build_node_index();

        // Graph und POIs aus PBF-Datei laden (ruft intern finalize()).
        static Graph load_from_pbf(const std::string& filepath, POICollection& pois);

        // Wiederverwendbarer CSR-Builder: baut head/target/weight aus einer
        // Kantenliste (from,to,weight). Genutzt von finalize(); dieselbe Routine
        // baut spaeter die augmentierte CSR (Originalkanten + CH-Shortcuts).
        static void build_csr(
            size_t node_count,
            const std::vector<NodeId>& from,
            const std::vector<NodeId>& to,
            const std::vector<double>& weight,
            std::vector<uint32_t>& out_head,
            std::vector<NodeId>&   out_target,
            std::vector<double>&   out_weight);

    private:
        // CSR
        std::vector<LatLng> coords_;   // Index -> Koordinate
        std::vector<uint32_t> head_;   // Groesse N+1
        std::vector<NodeId>   target_; // Groesse M
        std::vector<double>   weight_; // Groesse M (Reisezeit, Sekunden)

        // Aufbau-Temporaer (nach finalize() geleert)
        std::unordered_map<uint64_t, NodeId> osm_to_idx_;
        std::vector<NodeId> build_from_, build_to_;
        std::vector<double> build_w_;

        double max_speed_mps_ = 0.0;

        // Gitter-Index ueber Knoten (fuer nearest_node).
        bool   node_index_built_ = false;
        double n_lat_min_ = 0.0, n_lat_max_ = 0.0, n_lng_min_ = 0.0, n_lng_max_ = 0.0;
        int    n_cells_ = 0;
        std::vector<std::vector<NodeId>> node_grid_;
        int    node_row_(double lat) const;
        int    node_col_(double lng) const;
    };

}
