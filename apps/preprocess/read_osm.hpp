#pragma once
// Einlesen des PBF in zwei Durchläufen:
// 1. Nur Ways: Fahrbare Ways filtern, Richtung und Geschwindigkeit je Richtung bestimmen (osm_model.cpp), geschlossene Ways mit Haupt-Key zu Flächen-POIs machen, Knoten-IDs speichern
// 2. Nur Knoten: Koordinaten nur für Knoten-IDs (aus 1.) speichern, getaggte Knoten zu POIs machen, ausgeschlossene Tags entfernen (außer mit Haupt-Key)
// Dann Verarbeitung: Segmente bilden (mit Metriken Länge und Zeit), Flächen-POIs richtig setzen (auf Schwerpunkt)

#include "exclusion.hpp"
#include "protocol.hpp"
#include "work_graph.hpp"

#include "sr/tag_filter.hpp"

#include <string>
#include <vector>

namespace sr::prep {

    struct ReadOptions {
        const KeyList* main_keys = nullptr;
        // POI-Klassen, wenn nicht leer -> nur POIs aufnehmen, die zu diesen Klassen gehören
        // (standardmäßig aus config/poi_classes.txt gelesen, kann beim Start mit preprocess --classes eingestellt werden)
        const std::vector<TextFilter>* classes = nullptr;
    };

    // Graph auslesen (Knoten, Segmente und POIs)
    void read_osm(const std::string& pbf_path, const ExclusionList& exclusions, const ReadOptions& opt,
                  WorkGraph& graph, PoiSet& pois, Protocol& proto);

    // Schwerpunktberechnung für Flächen-POIs
    Coord polygon_centroid(const std::vector<Coord>& pts);

}  // namespace sr::prep
