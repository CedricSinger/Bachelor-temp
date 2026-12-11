#pragma once
// Inhalt einer Datensatzdatei (*.srd), geschrieben von preprocess, gelesen von core


#include <cstdint>

namespace sr {

    // OSM-Tag als Paar von 4-Byte Dioctionary-IDs (8 Byte je Tag)
    struct TagPair {
        uint32_t key;
        uint32_t value;
        // Vom Compiler erzeugte Vergleiche: == für Gleichheit, <=> ordnet zuerst nach key, dann nach value, die Ordnung nutzt der Kategorie-Index (sortiert, binäre Suche).
        friend bool operator==(const TagPair&, const TagPair&) = default;
        friend auto operator<=>(const TagPair&, const TagPair&) = default;
    };
    static_assert(sizeof(TagPair) == 8);

    // Die beiden Endknoten eines (komprimierten) Segments, in Segmentrichtung a -> b.
    struct SegEnds {
        uint32_t a;
        uint32_t b;
    };
    static_assert(sizeof(SegEnds) == 8);

    // Herkunft eines POI (nur relevant für Verweis auf Original-OSM-ID)
    constexpr uint8_t kPoiNode = 0;
    constexpr uint8_t kPoiWay = 1;

    // Unterstes Bit in edge_geom (Richtungsmarker)
    constexpr uint32_t kGeomReversedBit = 1;

    // Markierung "kein Knoten" (bspw. POI ohne Anbindung)
    constexpr uint32_t kNoNode = 0xffffffffu;
    // Markierung "Richtung nicht befahrbar" in seg_time (bspw. Einbahnstraße)
    constexpr uint32_t kNoWeight = 0xffffffffu;

}  // namespace sr