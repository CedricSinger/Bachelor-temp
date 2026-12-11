#pragma once
// Contraction Hierarchy mit Klassenbits an den Abwärtskanten (G↓ je POI-Klasse), Felder in Rang-Nummern
// Eigene *.ch-Datei für genau einen Datensatz und eine Metrik

#include "sr/dataset.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sr {

    struct ContractionHierarchy {
        Metric metric = Metric::kTime;
        std::vector<uint32_t> rank;      // Graphknoten -> Rang
        std::vector<uint32_t> node_of;   // Rang -> Graphknoten (abgeleitet)

        // Aufwärtskanten (CSR über Rang)
        std::vector<uint32_t> up_head;
        std::vector<Edge> up;            // target = Rang
        std::vector<uint32_t> up_mid;    // Mittelknoten, kNoNode = Originalkante

        // Abwärtskanten (CSR über Rang)
        std::vector<uint32_t> down_head;
        std::vector<Edge> down;
        std::vector<uint32_t> down_mid;
        std::vector<uint64_t> down_mask; // Bit c: Kante liegt in G↓ der Klasse c

        // Anfrage-Layout: je Knoten Aufwärts- und Abwärtskanten in einem Array (abgeleitet)
        struct Arc {
            uint32_t target, weight;   // Rang, Gewicht
            uint64_t mask;             // nur abwärts: wie down_mask
        };
        struct ArcRange { uint32_t first, split; };
        std::vector<ArcRange> arc_range;   // n + 1 Einträge
        std::vector<Arc> arc;
        std::vector<uint32_t> arc_mid;     // wie up_mid/down_mid

        // Abwärtskanten rückwärts, für G↓ des Ziels
        std::vector<uint32_t> down_in_head;
        std::vector<Edge> down_in;

        // POI-Klassen des Builds
        std::vector<std::string> class_name, class_filter;
        std::vector<uint64_t> node_class;   // je Rang: Bit c = Knoten gehört zu Klasse c

        std::string meta;

        uint32_t node_count() const { return uint32_t(rank.size()); }
        uint64_t edge_count() const { return arc.size(); }

        // Klasse zu Name oder Filtertext
        std::optional<uint32_t> find_class(std::string_view name_or_filter) const;

        void write(const std::string& path) const;
        // Laden, prüft ob Datei zum Datensatz passt
        static ContractionHierarchy load(const std::string& path, const Dataset& d);
        // Abgeleitete Felder
        void build_derived();
    };

    struct ChBuildStats {
        uint64_t shortcuts = 0;          // eingefügte Abkürzungen (in fertiger CH)
        uint64_t removed_edges = 0;      // entfernte Kanten bei Hop-Grenze 3
        uint64_t witness_settled = 0;    // gesettlete Knoten in allen Zeugensuchen
        double order_s = 0;              // Kontraktion inkl. Knotenreihenfolge
    };

    // Graph der Metrik kontrahieren und Klassenbits setzen
    ContractionHierarchy build_ch(const Dataset& d, Metric m, const std::vector<std::vector<uint32_t>>& class_nodes,
                                  ChBuildStats& stats, bool progress = true);

}  // namespace sr
