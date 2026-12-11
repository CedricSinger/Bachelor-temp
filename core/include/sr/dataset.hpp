#pragma once
// Struktur des Datensatzes

#include "sr/dataset_format.hpp"
#include "sr/geo.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sr {

    // Metrik für Kantengewichte: Zeit oder Distanz (wird auch in Dataset::graphs als Index verwendet)
    enum class Metric : uint8_t { kTime = 0, kDistance = 1 };
    constexpr size_t kMetricCount = 2;
    inline const char* metric_name(Metric m) { return m == Metric::kTime ? "time" : "distance"; }

    // Gerichtete Kante im CSR 
    // (Ziel und Gewicht in einem struct da Dijkstra für jeden Knoten beide braucht, werden zusammen in Cache geladen statt separat)
    struct Edge {
        uint32_t target;
        uint32_t weight;   // Zehntelsekunden bzw. Dezimeter, >= 1
    };
    static_assert(sizeof(Edge) == 8);

    // Markierung "keine Kante" (z. B. Rekonstruktion: keine passende Kante gefunden)
    constexpr uint32_t kNoEdge = 0xffffffffu;

    // Graph für eine Metrik (getrennt da immer nur eins verwendet wird und Größe von 8 Bytes eingehalten werden kann)
    // Reihenfolge nach Start und bei gleichem Start nach Ziel (Cache muss weniger Zeilen laden da alle Kanten für einen Knoten am Stück gespeichert)
    struct MetricGraph {
        std::vector<Edge> edges;        // Gewicht in der Einheit der entsprechenden Metrik
        //Segment auf dem die Kante liegt ( ID mit Bitshift nach links, im rechten Bit wird Richtung gespeichert: 0 = a -> b, immer noch ~2,1 Mrd. Segmente möglich, Deutschland-Graph braucht deutlich weniger)
        std::vector<uint32_t> edge_geom;
    };

    // Datensatz: Einfache Aneinaderreihung von Arrays (in C++ Vektoren)
    struct Dataset {


        // Graph

        //Koordinaten
        std::vector<Coord> node_coord;
        // CSR-Head (gleich für beide Metriken)
        std::vector<uint32_t> head;
        // Graphen für beide Metriken
        std::array<MetricGraph, kMetricCount> graphs;       // [Metric::kTime], [Metric::kDistance]
        const MetricGraph& graph(Metric m) const { return graphs[size_t(m)]; }



        // Segmente (physische Strassenstücke)

        // Bei parallelen Straßen zwischen denselben zwei Knoten behält jeder Graph nur die günstigste. Die anderen Segmente haben in dieser Metrik keine Kante, und wer „gewinnt“, kann je nach Metrik verschieden sein. Gibt es also im Zeit-Graphen eine Kante über Segment s, heißt das nicht, dass es im Distanz-Graphen auch eine über s gibt. Wenn der Start mitten auf so einer Straße liegt, braucht das Snapping trotzdem ihre Länge und Zeit. Die stehen dann nur noch beim Segment.
        std::vector<uint32_t> seg_length;       // Dezimeter
        // Zwei Einträge nacheinander je Segment da die Fahrzeit je Richtung verschieden sein kann, kNoWeight = gesperrt
        std::vector<uint32_t> seg_time;     //[2s] = Zeit a -> b, [2s+1] = b -> a (ds)



        // Geometrie(Verlauf der Segmente)
        
        // CSR wie für Kanten, hier für Zwischenpunkte pro Segment
        std::vector<uint32_t> geom_head;
        std::vector<Coord> geom_coord;
        // Anteil der Metrik (Zeit/Länge) vom Start des Segments bis zu Punkt x
        std::vector<float> geom_frac;       // Anteil der Zeit a->b zwischen a und Punkt
        std::vector<float> geom_frac_ba;    // Anteil der Zeit b->a zwischen a und Punkt
        std::vector<float> geom_frac_len;   // Anteil der Strecke zwischen a und Punkt
        // Start und Ende des Segments
        std::vector<SegEnds> geom_ends;



        // POIs

        // POI-Eigenschaften, alle mit gleichem Index
        std::vector<int64_t> poi_osm_id;        // OSM-ID
        std::vector<uint8_t> poi_osm_type;      // kPoiNode / kPoiWay
        std::vector<Coord> poi_coord;           // Position (bei Flächen Schwerpunkt)
        std::vector<uint32_t> poi_anchor;       // Knoten an den der POI angebunden ist (kNoNode falls keiner in Reichweite)
        std::vector<float> poi_snap_m;          // Luftlinie zum angebundenen Knoten
        // Tags (als CSR da Anzahl pro POI variabel)
        std::vector<uint32_t> poi_tag_head;
        std::vector<TagPair> poi_tag;
        // Umkehrung von poi_anchor (POIs am Knoten x, x = Index in node_poi_head)
        std::vector<uint32_t> node_poi_head;
        std::vector<uint32_t> node_poi;



        // Dictionary

        // Bildet Tags auf 4-Byte-IDs ab (deutlich weniger Speicherbedarf und schnellere Vergleiche wie mit Strings)
        // Richtung ID -> Text (CSR über Zeichen)
        std::vector<uint32_t> dict_head;
        std::vector<char> dict_chars;
        // Richtung Text -> ID
        std::vector<uint32_t> dict_sorted;



        // Kategorie-Index

        // Zu jedem Tag Liste der Graph-Knoten, an denen mindestens ein POI mit diesem Tag hängt (poi_anchor-Werte, also direkter Verweis auf Knoten). (ohne Index müsste jede Anfrage alle POIs durchsuchen)
        // CSR aus Key-Value Pairs und allen Knoten die daran hängen
        std::vector<TagPair> kv_pair;
        std::vector<uint32_t> kv_head, kv_node;
        // Nur Keys statt Key-Value Pairs (für allgemeine Suche nach Key, bspw. "Shop" ohne Spezifizierung welcher)
        std::vector<uint32_t> key, key_head, key_node;

        // Protokoll der Vorverarbeitung (Klartext, bench liest Zeile "total")
        std::string protocol;



        // Laden

        static Dataset load(const std::string& path);
        // Baut node_poi aus geladenen Arrays
        void build_derived();



        //Zugriff

        uint32_t node_count() const {
            return static_cast<uint32_t>(node_coord.size());
        }

        uint64_t edge_count() const {
            return graphs[0].edges.size();
        }

        // Segment in Richtung a -> b (ba = false) bzw. b -> a befahrbar?
        bool seg_passable(uint32_t s, bool ba) const {
            return seg_time[2 * size_t(s) + ba] != kNoWeight;
        }

        // Wert von Segment s (in Richtung (ba) nach Metrik m)
        uint32_t seg_value(Metric m, uint32_t s, bool ba) const {
            if (m == Metric::kTime) return seg_time[2 * size_t(s) + ba];
            return seg_length[s] > 0 ? seg_length[s] : 1;
        }

        uint32_t segment_count() const {
            return static_cast<uint32_t>(geom_ends.size());
        }

        uint32_t poi_count() const {
            return static_cast<uint32_t>(poi_anchor.size());
        }

        // Punkte eines Segments in Richtung a -> b (a = 0 , b = Anzahl +1)
        uint32_t segment_point_count(uint32_t s) const {
            return geom_head[s + 1] - geom_head[s] + 2;
        }

        // Koordinaten von Punkt k in Segment s
        Coord segment_point(uint32_t s, uint32_t k) const {
            const uint32_t cnt = geom_head[s + 1] - geom_head[s];
            if (k == 0) return node_coord[geom_ends[s].a];
            if (k == cnt + 1) return node_coord[geom_ends[s].b];
            return geom_coord[geom_head[s] + k - 1];
        }

        // String zu ID suchen, Ausgabe als View auf dict_chars (keine Kopie oder Allokation für schnellere binäre Suche)
        std::string_view str(uint32_t id) const {
            return std::string_view(dict_chars.data() + dict_head[id], dict_head[id + 1] - dict_head[id]);
        }
        // ID zu String suchen über dict_sorted (leer, wenn unbekannt)
        std::optional<uint32_t> find_string(std::string_view s) const;

        // Liste der Knoten an denen POIs mit tag key=value/key hängen (verweist auf Abschnitt im Kategorie-Index)
        struct NodeList {
            const uint32_t* begin = nullptr;
            const uint32_t* end = nullptr;
            size_t size() const { return size_t(end - begin); }
        };

        NodeList nodelist_kv(uint32_t key, uint32_t value) const;
        NodeList nodelist_key(uint32_t key) const;

        // Speicher prüfen für Benchmark
        struct MemoryItem { std::string group, name; uint64_t elements, bytes; };
        std::vector<MemoryItem> memory_report() const;
    };

}  // namespace sr
