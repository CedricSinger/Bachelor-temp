#pragma once

#include "graph.hpp"
#include "poi.hpp"
#include <vector>
#include <optional>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <limits>

namespace routenplaner {

    class GridIndex;   // Vorwaertsdeklaration (Definition in spatial_index.hpp)

    // "Unendlich" fuer noch nicht erreichte Knoten in den dist-Arrays.
    inline constexpr double DIST_INF = std::numeric_limits<double>::infinity();

    // Ergebnis der Anfrage. travel_time = Reisezeit in Sekunden (Metrik),
    // distance_m = Streckenlaenge in Metern (aus der Kantengeometrie rekonstruiert).
    struct RouteResult {
        bool found = false;
        double travel_time = 0.0;   // Sekunden (Optimierungsziel)
        double distance_m = 0.0;    // Meter (nur zur Anzeige)
        std::vector<NodeId> node_path;
        std::vector<LatLng> geometry;
    };

    // Eine Kategorie der Sequenz = Tag-Filter (z.B. {(amenity, fuel)}).
    using Category = TagFilter;

    // Ein Teilstueck der Gesamtroute (s->C1, C1->C2, ..., Cl->t).
    struct RouteSegment {
        NodeId   from_node = INVALID_NODE;
        NodeId   to_node = INVALID_NODE;
        double   weight = 0.0;            // Reisezeit dieses Abschnitts (Sekunden)
        double   distance_m = 0.0;        // Streckenlaenge dieses Abschnitts (Meter)
        std::vector<LatLng> geometry;
        const POI* facility = nullptr;    // am Abschnittsende gewaehlte Facility (nullptr beim letzten Abschnitt nach t)
    };

    // Protokoll einer Verdopplungsrunde (fuer Debugging/Visualisierung).
    struct DoublingRound {
        double cap = 0.0;             // Zeit-Schranke D' dieser Runde (Sekunden)
        double bbox_radius_m = 0.0;   // Radius der Kategorie-Suche in Metern (= cap * v_max)
        bool   reached_target = false;
        double total_time = 0.0;      // Reisezeit s->...->t in Sekunden (falls reached_target)
        double time_ms = 0.0;         // Laufzeit dieser Runde (Wanduhr)
        size_t settled = 0;           // settled-Knoten ueber alle Phasen der Runde
    };

    // Aggregierte Laufzeit-Statistik eines Schritts, der mehrfach ausgefuehrt
    // wird (z.B. Dijkstra, Bounding-Box-Suche). Alle Zeiten in Millisekunden.
    struct TimingStat {
        uint64_t count = 0;
        double   total_ms = 0.0;
        double   min_ms = 0.0;
        double   max_ms = 0.0;
        void add(double ms) {
            if (count == 0 || ms < min_ms) min_ms = ms;
            if (count == 0 || ms > max_ms) max_ms = ms;
            total_ms += ms;
            ++count;
        }
        double avg_ms() const { return count ? total_ms / static_cast<double>(count) : 0.0; }
    };

    // Feingranulares Laufzeit-Profil einer sequenzierten Anfrage: die einzelnen
    // logischen Schritte des Algorithmus, getrennt gemessen. Mehrfach
    // ausgefuehrte Schritte werden aggregiert (count/avg/min/max), einmalige als
    // Einzelwert.
    struct StepProfile {
        TimingStat bbox_query;          // Kategorie-Suche im Grid (je Kategorie/Runde)
        TimingStat dijkstra;            // (Mehrquellen-)Dijkstra-Lauf (je Phase/Runde)
        TimingStat seeding;             // Aufbau der Seed-Mengen (je Phase/Runde)
        double     reconstruction_ms = 0.0;   // Pfad-/Segmentrekonstruktion (einmalig)
        double     total_ms = 0.0;            // Gesamtlaufzeit der Anfrage
        // Aggregierte Operationszaehler ueber alle Dijkstra-Laeufe der Anfrage.
        uint64_t   dijkstra_pops = 0;
        uint64_t   dijkstra_relaxations = 0;
        uint64_t   dijkstra_settled = 0;
    };

    // Dijkstra-Suchbaum, der von einem gewaehlten POI ausgeht (fuer die
    // Visualisierung): jede Kante als Polyline. candidates = die uebrigen
    // erreichbaren Facilities derselben Kategorie (Mitbewerber-seeds dieser Phase).
    struct ExplorationTree {
        std::vector<std::vector<LatLng>> edges;
        std::vector<const POI*> candidates;
    };

    struct SequencedRouteResult {
        bool found = false;
        double total_time = 0.0;              // Gesamt-Reisezeit s->...->t (Sekunden)
        double total_distance_m = 0.0;        // Gesamt-Streckenlaenge (Meter, nur Anzeige)
        std::vector<RouteSegment> segments;   // l+1 Abschnitte
        std::vector<const POI*> chosen;       // l gewaehlte Facilities
        std::vector<DoublingRound> rounds;    // Verlauf der Verdopplung
        int rounds_used = 0;
        double query_time_ms = 0.0;           // Gesamtlaufzeit der Anfrage
        StepProfile profile;                  // feingranulare Schritt-Timings
        // Suchbaeume je gewaehltem POI (nur falls with_exploration gesetzt).
        std::vector<ExplorationTree> exploration;
    };

    // Ergebnis eines (Mehrquellen-)Dijkstra-Laufs. dist/prev sind ueber den
    // dichten Knoten-Index direkt adressierte Arrays (Groesse N): dist[v]==DIST_INF
    // = unerreicht, prev[v]==INVALID_NODE = kein Vorgaenger (Quelle/seed, an dem
    // die Pfadrekonstruktion stoppt).
    struct DijkstraState {
        std::vector<double> dist;   // Groesse N
        std::vector<NodeId> prev;   // Groesse N
        // true, wenn der Lauf durch die Schranke begrenzt wurde (mind. eine
        // Kante/ein seed wegen Distanz > cap verworfen). false => die
        // erreichbare Region wurde vollstaendig exploriert; eine groessere
        // Schranke wuerde am Ergebnis nichts aendern.
        bool cap_limited = false;
        // Operationszaehler dieses Laufs (Diagnose der tatsaechlichen Arbeit).
        uint64_t pops = 0;          // Entnahmen aus der Priority-Queue
        uint64_t relaxations = 0;   // erfolgreiche dist-Verbesserungen (Pushes)
        uint64_t settled = 0;       // final gesettelte (nicht veraltete) Knoten

        void init(size_t n) {
            dist.assign(n, DIST_INF);
            prev.assign(n, INVALID_NODE);
            cap_limited = false;
            pops = relaxations = settled = 0;
        }
    };

    class Router {
    public:
        explicit Router(const Graph& graph);

        // Dijkstra zwischen Knoten
        RouteResult dijkstra(NodeId from, NodeId to) const;

        // Route zwischen Koordinaten
        RouteResult route(double from_lat, double from_lng,
                        double to_lat, double to_lng) const;

        // Sequenzierte Route mit iterativer Verdopplung (Knoten-Variante).
        // seq: Kategorien in Besuchsreihenfolge. d_start: Start-Schranke,
        // d_factor: Verdopplungsfaktor (>1).
        // incremental=false: jede Verdopplungsrunde von vorn (Baseline).
        // incremental=true:  Zustand + Frontier ueber Runden hinweg fortsetzen.
        SequencedRouteResult sequenced_route(
            NodeId s, NodeId t,
            const std::vector<Category>& seq,
            const GridIndex& grid,
            double d_start, double d_factor,
            bool with_exploration = false, bool incremental = false) const;

        // Koordinaten-Variante (snappt auf naechste Knoten).
        SequencedRouteResult sequenced_route(
            double s_lat, double s_lng, double t_lat, double t_lng,
            const std::vector<Category>& seq,
            const GridIndex& grid,
            double d_start, double d_factor,
            bool with_exploration = false, bool incremental = false) const;

    private:
        const Graph& graph_;

        // Route erstellen
        std::vector<LatLng> build_route(const std::vector<NodeId>& path) const;

        // Streckenlaenge eines Knotenpfads in Metern (Haversine je Kante). Die
        // Zeit-Metrik verwirft die Distanz; hier wird sie aus den Knoten-
        // koordinaten zurueckgerechnet (jede Kante = ein Segment zweier Knoten).
        double path_distance(const std::vector<NodeId>& path) const;

        // Mehrquellen-Dijkstra mit Zeitschranke. st muss bereits per init(N)
        // vorbereitet sein; die Funktion fuellt dist/prev/Zaehler.
        // seeds: (Knoten, Anfangszeit). Settled werden nur Knoten mit Zeit <= cap.
        // stop_node != INVALID_NODE: Fruehabbruch, sobald dieser Knoten gesettled
        // ist (fuer die letzte Phase = Ziel t).
        void capped_multisource(
            DijkstraState& st,
            const std::vector<std::pair<NodeId, double>>& seeds,
            double cap, NodeId stop_node = INVALID_NODE) const;

        // Zwei Implementierungen der Verdopplung (Auswahl via sequenced_route).
        SequencedRouteResult run_scratch(
            NodeId s, NodeId t, const std::vector<Category>& seq,
            const GridIndex& grid, double d_start, double d_factor,
            bool with_exploration) const;
        SequencedRouteResult run_incremental(
            NodeId s, NodeId t, const std::vector<Category>& seq,
            const GridIndex& grid, double d_start, double d_factor,
            bool with_exploration) const;

        // Gemeinsame Rekonstruktion (Segmente, gewaehlte Facilities, Suchbaeume)
        // aus den fertigen Phasen-States.
        void finalize_result(
            SequencedRouteResult& result,
            const std::vector<DijkstraState>& states,
            const std::vector<std::unordered_set<NodeId>>& cat_nodes,
            const std::vector<std::unordered_map<NodeId, const POI*>>& cat_poi,
            NodeId s, NodeId t, bool with_exploration) const;
    };

}
