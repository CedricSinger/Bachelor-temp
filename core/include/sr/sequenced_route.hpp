#pragma once
// Sequenced Route Query: kürzeste Route s -> t, die nacheinander je eine Facility aus C_1..C_m besucht
// Verfahren = Graph (normal/CH) + Schranke (naive/iterative) + Strategie für freie Reihenfolge, alle liefern dieselben Kosten

#include "sr/dataset.hpp"
#include "sr/query.hpp"
#include "sr/workspace.hpp"

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace sr {

    enum class Method { kNaive, kIterative };     // ohne Schranke | D' verdoppeln

    enum class OrderStrategy { kEnumerate, kBound, kPrefix, kSubset };     // alle Reihenfolgen | + Schranke | Präfixbaum | Teilmengen-Dijkstra

    struct ContractionHierarchy;

    struct SequencedOptions {
        Method method = Method::kIterative;
        OrderStrategy order = OrderStrategy::kEnumerate;
        uint32_t d_start_ds = 6000;   // D' der ersten Runde (600 s)
        uint32_t d_start_dm = 100000; // D' der ersten Runde bei Strecke (10 km)
        uint32_t factor = 2;          // Vervielfachung von D' je Runde
        bool with_geometry = true;    // false: ohne Polylinie
        // Zeitlimit in ms (0 = keins) -> SearchTimeout
        double max_ms = 0;
        // CH-Variante: jeder Stopp braucht Klasse
        const ContractionHierarchy* ch = nullptr;
        std::vector<uint32_t> stop_class{};
    };

    // Zeitlimit überschritten (Workspace bleibt benutzbar)
    struct SearchTimeout : std::runtime_error {
        using std::runtime_error::runtime_error;
    };

    // Verfahren als Text, z. B. "ch-iterative+prefix"
    struct MethodSpec {
        Method method = Method::kIterative;
        OrderStrategy order = OrderStrategy::kEnumerate;
        bool ch = false;
    };
    std::optional<MethodSpec> parse_method_spec(std::string_view text);   // nullopt = unbekannt
    std::string method_spec_name(const MethodSpec& m);                    // kanonischer Text
    const char* order_strategy_name(OrderStrategy o);                     // "enum", "bound", ...

    // Zähler einer Anfrage
    struct RouteStats {
        uint64_t pops = 0;        // gesettlete Zustände über alle Runden
        uint64_t relaxed = 0;     // betrachtete Kanten
        uint64_t pushes = 0, decreases = 0;
        uint32_t rounds = 0;      // Runden
        uint32_t final_cap = 0;   // D' der erfolgreichen Runde
        uint64_t orders = 0;      // gerechnete Reihenfolgen
        uint64_t phases = 0;      // gestartete Dijkstra-Phasen
        uint64_t states = 0;      // kSubset: erreichte Zustände
        std::vector<uint64_t> pops_last_round_per_phase;
    };

    struct Route {
        bool found = false;
        Metric metric = Metric::kTime;
        uint32_t cost = 0;                    // optimierter Wert in Einheit der Metrik
        uint32_t time_ds = 0;                 // Reisezeit
        double length_m = 0.0;                // Länge entlang der Route (immer)
        std::vector<uint32_t> nodes;          // Graphknoten in Fahrtreihenfolge
        std::vector<uint32_t> edges;          // benutzte Kanten
        struct StopVisit {
            uint32_t stop;         // Stopp-Index (Eingabereihenfolge)
            uint32_t node;         // Anbindungsknoten der Facility
            uint32_t poi;          // passender POI an diesem Knoten
            uint32_t arrival_ds;   // Ankunftszeit ab Start
            uint32_t geom_index;   // Abschnittsgrenze in geometry
        };
        std::vector<StopVisit> visits;        // je Stopp in Fahrtreihenfolge
        std::vector<Coord> geometry;          // Polylinie Start -> Ziel
        std::vector<uint32_t> order;          // order[i] = Stopp des i-ten Besuchs
        RouteStats stats;
    };

    // Vorbedingung q.ok(), bei Gleichstand erste Reihenfolge der Aufzählung (kSubset: irgendeine)
    Route sequenced_route(const Dataset& d, Workspace& ws, const PreparedQuery& q, const SequencedOptions& opt);

}  // namespace sr
