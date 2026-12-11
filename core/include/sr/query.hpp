#pragma once
// Anfrage (Start, Ziel, Stopps mit Tag-Filter, Regeln "a vor b") und ihre Vorbereitung für die Suche

#include "sr/dataset.hpp"
#include "sr/snapping.hpp"
#include "sr/tag_filter.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace sr {

    struct StopSpec {
        std::string id;       // Name für Regeln
        std::string filter;
    };

    // Anfrage wie sie von außen kommt
    struct QuerySpec {
        Coord start, target;
        Metric metric = Metric::kTime;
        std::vector<StopSpec> stops;
        std::vector<std::pair<std::string, std::string>> rules;   // (a, b): Stopp a vor Stopp b

        // Feste Reihenfolge = Kette in Listenreihenfolge
        void set_chain_rules();
    };

    // Virtueller Start bzw. Ziel auf einer Kante (Teilkosten zu den Endknoten)
    struct VirtualEndpoints {
        struct Link { uint32_t node; uint32_t cost; };
        std::vector<Link> start_seeds;      // Start -> Knoten (bis zu 2)
        std::vector<Link> target_entries;   // Knoten -> Ziel (bis zu 2)
        std::optional<uint32_t> direct;     // Start -> Ziel auf derselben Kante
        bool direct_forward = true;
    };

    VirtualEndpoints make_virtual_endpoints(const Dataset& d, const SnapPoint& s, const SnapPoint& t, Metric m);

    // Ergebnis der Vorbereitung (nur noch Knoten-IDs und ganzzahlige Kosten)
    struct PreparedQuery {
        Metric metric = Metric::kTime;
        SnapPoint start, target;
        VirtualEndpoints ends;
        std::vector<std::vector<uint32_t>> stop_nodes;   // C_k je Stopp, sortiert
        std::vector<TagFilter> filters;                  // für POI-Zuordnung
        std::vector<std::vector<uint32_t>> preds;        // Stopps die vor k liegen müssen
        std::vector<uint32_t> topo_order;                // eine regelkonforme Reihenfolge
        bool total_order = false;                        // genau eine Reihenfolge erlaubt

        std::vector<std::string> errors, warnings;
        bool ok() const { return errors.empty(); }
        uint32_t stop_count() const { return uint32_t(stop_nodes.size()); }
    };

    PreparedQuery prepare_query(const Dataset& d, const SnapIndex& snap, const QuerySpec& q);

    // Regelprüfung (Kahn-Sortierung)
    struct RuleCheck {
        bool acyclic = false;
        bool total_order = false;
        std::vector<uint32_t> order;
        std::vector<uint32_t> in_cycle;     // Stopps die an einem Zyklus hängen
    };
    RuleCheck check_rules(uint32_t m, const std::vector<std::pair<uint32_t, uint32_t>>& rules);

}  // namespace sr
