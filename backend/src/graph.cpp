#include "graph.hpp"
#include "poi.hpp"
#include <limits>
#include <iostream>
#include <unordered_set>
#include <unordered_map>
#include <string_view>
#include <cctype>
#include <algorithm>

#include <osmium/io/pbf_input.hpp>
#include <osmium/handler.hpp>
#include <osmium/visitor.hpp>
#include <osmium/index/map/flex_mem.hpp>
#include <osmium/handler/node_locations_for_ways.hpp>

namespace routenplaner {

    double LatLng::distance_to(const LatLng& other) const {
        constexpr double R = 6371000.0;
        double lat1 = lat * M_PI / 180.0;
        double lat2 = other.lat * M_PI / 180.0;
        double dlat = (other.lat - lat) * M_PI / 180.0;
        double dlng = (other.lng - lng) * M_PI / 180.0;

        double a = std::sin(dlat / 2) * std::sin(dlat / 2) +
                std::cos(lat1) * std::cos(lat2) *
                std::sin(dlng / 2) * std::sin(dlng / 2);
        double c = 2 * std::atan2(std::sqrt(a), std::sqrt(1.0 - a));
        return R * c;
    }

    // ---- Aufbau: OSM-ID -> dichter Index, Kanten sammeln ----

    NodeId Graph::add_node(uint64_t osm_id, double lat, double lng) {
        auto [it, inserted] = osm_to_idx_.try_emplace(
            osm_id, static_cast<NodeId>(coords_.size()));
        if (inserted) coords_.push_back({lat, lng});
        return it->second;
    }

    void Graph::add_edge(NodeId from, NodeId to, double weight) {
        build_from_.push_back(from);
        build_to_.push_back(to);
        build_w_.push_back(weight);
    }

    void Graph::add_edge_both_ways(NodeId from, NodeId to, double weight) {
        add_edge(from, to, weight);
        add_edge(to, from, weight);
    }

    void Graph::build_csr(
        size_t node_count,
        const std::vector<NodeId>& from,
        const std::vector<NodeId>& to,
        const std::vector<double>& weight,
        std::vector<uint32_t>& out_head,
        std::vector<NodeId>&   out_target,
        std::vector<double>&   out_weight)
    {
        const size_t N = node_count;
        const size_t M = from.size();

        // Zaehlen der Ausgangsgrade -> Praefixsumme -> Einsortieren.
        out_head.assign(N + 1, 0);
        for (NodeId f : from) ++out_head[f + 1];
        for (size_t v = 0; v < N; ++v) out_head[v + 1] += out_head[v];

        out_target.resize(M);
        out_weight.resize(M);
        std::vector<uint32_t> cursor(out_head.begin(), out_head.end() - 1);  // Schreibposition je Knoten
        for (size_t e = 0; e < M; ++e) {
            NodeId f = from[e];
            uint32_t pos = cursor[f]++;
            out_target[pos] = to[e];
            out_weight[pos] = weight[e];
        }
    }

    void Graph::finalize() {
        build_csr(coords_.size(), build_from_, build_to_, build_w_,
                  head_, target_, weight_);

        // Aufbau-Temporaere freigeben.
        std::unordered_map<uint64_t, NodeId>().swap(osm_to_idx_);
        std::vector<NodeId>().swap(build_from_);
        std::vector<NodeId>().swap(build_to_);
        std::vector<double>().swap(build_w_);
    }

    // ---- Gitter-Index fuer nearest_node ----

    int Graph::node_row_(double lat) const {
        int r = static_cast<int>((lat - n_lat_min_) / (n_lat_max_ - n_lat_min_) * n_cells_);
        return std::max(0, std::min(n_cells_ - 1, r));
    }

    int Graph::node_col_(double lng) const {
        int c = static_cast<int>((lng - n_lng_min_) / (n_lng_max_ - n_lng_min_) * n_cells_);
        return std::max(0, std::min(n_cells_ - 1, c));
    }

    void Graph::build_node_index() {
        if (coords_.empty()) return;

        n_lat_min_ = n_lat_max_ = coords_[0].lat;
        n_lng_min_ = n_lng_max_ = coords_[0].lng;
        for (const LatLng& c : coords_) {
            n_lat_min_ = std::min(n_lat_min_, c.lat);
            n_lat_max_ = std::max(n_lat_max_, c.lat);
            n_lng_min_ = std::min(n_lng_min_, c.lng);
            n_lng_max_ = std::max(n_lng_max_, c.lng);
        }
        n_lat_max_ += 1e-9;
        n_lng_max_ += 1e-9;

        // Ziel ~4 Knoten pro Zelle
        n_cells_ = static_cast<int>(std::sqrt(static_cast<double>(coords_.size()) / 4.0));
        n_cells_ = std::max(50, std::min(2000, n_cells_));

        node_grid_.assign(static_cast<size_t>(n_cells_) * n_cells_, {});
        for (NodeId id = 0; id < coords_.size(); ++id) {
            const LatLng& c = coords_[id];
            node_grid_[static_cast<size_t>(node_row_(c.lat)) * n_cells_ + node_col_(c.lng)]
                .push_back(id);
        }
        node_index_built_ = true;
    }

    NodeId Graph::nearest_node(double lat, double lng) const {
        if (coords_.empty()) return INVALID_NODE;
        LatLng target{lat, lng};

        // Linearer Fallback, falls kein Index aufgebaut wurde.
        if (!node_index_built_) {
            NodeId best = INVALID_NODE;
            double best_dist = std::numeric_limits<double>::max();
            for (NodeId id = 0; id < coords_.size(); ++id) {
                double d = target.distance_to(coords_[id]);
                if (d < best_dist) { best_dist = d; best = id; }
            }
            return best;
        }

        // Gitter: von der Zelle des Punkts aus ringweise nach aussen suchen.
        int r0 = node_row_(lat), c0 = node_col_(lng);
        NodeId best = INVALID_NODE;
        double best_d2 = std::numeric_limits<double>::max();   // quadrat. Distanz in m^2

        // Planare Naeherung (equirectangular) um den Anfragepunkt: kein Trig im
        // inneren Loop. Liefert bei kurzen Distanzen denselben naechsten Knoten
        // wie Haversine.
        const double m_per_deg_lat = 111000.0;
        const double m_per_deg_lng = 111000.0 * std::cos(lat * M_PI / 180.0);

        // Kleinste Zellenkante in Metern (konservativ fuer das Abbruchkriterium).
        double cell_lat_m = (n_lat_max_ - n_lat_min_) / n_cells_ * m_per_deg_lat;
        double cell_lng_m = (n_lng_max_ - n_lng_min_) / n_cells_ * std::abs(m_per_deg_lng);
        double cell_m = std::max(1.0, std::min(cell_lat_m, cell_lng_m));

        for (int ring = 0; ring <= n_cells_; ++ring) {
            int r_lo = std::max(0, r0 - ring), r_hi = std::min(n_cells_ - 1, r0 + ring);
            int c_lo = std::max(0, c0 - ring), c_hi = std::min(n_cells_ - 1, c0 + ring);

            for (int r = r_lo; r <= r_hi; ++r) {
                for (int c = c_lo; c <= c_hi; ++c) {
                    // nur den Rand des aktuellen Rings betrachten
                    if (ring > 0 && r > r_lo && r < r_hi && c > c_lo && c < c_hi) continue;
                    for (NodeId id : node_grid_[static_cast<size_t>(r) * n_cells_ + c]) {
                        const LatLng& nc = coords_[id];
                        double dx = (nc.lng - lng) * m_per_deg_lng;
                        double dy = (nc.lat - lat) * m_per_deg_lat;
                        double d2 = dx * dx + dy * dy;
                        if (d2 < best_d2) { best_d2 = d2; best = id; }
                    }
                }
            }

            // Abbruch: kein Knoten weiter aussen kann naeher sein als best (Quadrate).
            double ring_m = static_cast<double>(ring) * cell_m;
            if (best != INVALID_NODE && ring_m * ring_m > best_d2) break;
            // gesamtes Gitter abgedeckt
            if (r_lo == 0 && c_lo == 0 && r_hi == n_cells_ - 1 && c_hi == n_cells_ - 1) break;
        }
        return best;
    }



    // ---- PBF laden ----
    namespace {

    const std::unordered_set<std::string> ROUTABLE_HIGHWAYS = {
        "motorway", "trunk", "primary", "secondary", "tertiary",
        "unclassified", "residential", "living_street",
        "motorway_link", "trunk_link", "primary_link",
        "secondary_link", "tertiary_link"
    };

    // --- Geschwindigkeitsmodell (fuer die Zeit-Metrik) --------------------
    // Angenommene Fahrgeschwindigkeit je Strassenklasse in km/h, falls kein
    // (brauchbares) maxspeed-Tag vorhanden ist. Werte in Anlehnung an typische
    // Auto-Profile (z.B. OSRM): bewusst moderat, damit die geschaetzte Reisezeit
    // realistisch bleibt. Bei Bedarf hier zentral anpassen.
    const std::unordered_map<std::string, double> DEFAULT_SPEED_KMH = {
        {"motorway",      120.0}, {"motorway_link", 60.0},
        {"trunk",          90.0}, {"trunk_link",    50.0},
        {"primary",        80.0}, {"primary_link",  50.0},
        {"secondary",      65.0}, {"secondary_link",45.0},
        {"tertiary",       55.0}, {"tertiary_link", 40.0},
        {"unclassified",   45.0},
        {"residential",    30.0},
        {"living_street",   7.0},
    };

    // maxspeed-Tag -> km/h, oder 0 falls nicht auswertbar. Deckt Zahlen (mit
    // optionaler Einheit "mph"/"km/h") sowie gaengige impliziten Werte ab.
    double parse_maxspeed(const char* value) {
        if (!value) return 0.0;
        std::string_view s(value);
        if (s.empty()) return 0.0;

        // Implizite / laenderbezogene Werte (nur die haeufigsten in DE).
        if (s == "none")            return 130.0;   // unbegrenzt -> Annahme 130
        if (s == "walk")            return 7.0;
        if (s == "DE:urban"         || s == "urban")         return 50.0;
        if (s == "DE:rural"         || s == "rural")         return 100.0;
        if (s == "DE:motorway")     return 130.0;
        if (s == "DE:living_street" || s == "living_street") return 7.0;

        // Fuehrende Zahl parsen.
        double num = 0.0; bool any = false; size_t i = 0;
        while (i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '.')) {
            if (s[i] != '.') { num = num * 10.0 + (s[i] - '0'); }
            any = true; ++i;
        }
        if (!any || num <= 0.0) return 0.0;

        // Einheit: "mph" -> in km/h umrechnen; sonst km/h annehmen.
        if (s.find("mph") != std::string_view::npos) num *= 1.60934;
        return num;
    }

    // Kantengeschwindigkeit in km/h: maxspeed falls brauchbar, sonst Default
    // der Strassenklasse, sonst konservative 30 km/h.
    double edge_speed_kmh(const char* highway, const char* maxspeed) {
        double v = parse_maxspeed(maxspeed);
        if (v > 0.0) return v;
        if (highway) {
            auto it = DEFAULT_SPEED_KMH.find(highway);
            if (it != DEFAULT_SPEED_KMH.end()) return it->second;
        }
        return 30.0;
    }

    class OSMHandler : public osmium::handler::Handler {
        public:
            OSMHandler(Graph& graph, POICollection& pois) : graph_(graph), pois_(pois) {}

            void node(const osmium::Node& node) {
                if (!node.location().valid()) return;

                const auto& tags = node.tags();
                if (tags.empty()) return;   // jeder getaggte Knoten ist ein POI

                POI poi;
                poi.id     = static_cast<uint64_t>(node.id());
                poi.coords = {node.location().lat(), node.location().lon()};
                TagDict& dict = pois_.dict();
                poi.tags.reserve(tags.size());
                for (const auto& tag : tags)
                    poi.tags.emplace_back(dict.intern(tag.key()), dict.intern(tag.value()));
                pois_.add(std::move(poi));
            }

            void way(const osmium::Way& way) {
                const char* highway = way.tags()["highway"];
                if (!highway || ROUTABLE_HIGHWAYS.find(highway) == ROUTABLE_HIGHWAYS.end()) return;

                bool oneway = false;
                bool reverse = false;

                const char* junction = way.tags()["junction"];
                if (junction && std::string_view(junction) == "roundabout") {
                    oneway = true;
                }

                const char* oneway_tag = way.tags()["oneway"];
                if (oneway_tag) {
                    std::string_view ow(oneway_tag);
                    if (ow == "yes" || ow == "1" || ow == "true") {
                        oneway = true;
                    } else if (ow == "-1") {
                        oneway = true;
                        reverse = true;
                    }
                }

                // Geschwindigkeit des gesamten Wegs (gilt fuer alle Segmente).
                // Metrik = Reisezeit: weight = Strecke / Geschwindigkeit.
                const double speed_kmh = edge_speed_kmh(highway, way.tags()["maxspeed"]);
                const double speed_mps = speed_kmh / 3.6;
                graph_.note_speed_mps(speed_mps);   // fuer die max-Geschwindigkeits-Schranke

                const auto& nodes = way.nodes();
                for (size_t i = 0; i + 1 < nodes.size(); ++i) {
                    const auto& n1 = nodes[i];
                    const auto& n2 = nodes[i + 1];

                    if (!n1.location().valid() || !n2.location().valid()) continue;

                    LatLng l1{n1.location().lat(), n1.location().lon()};
                    LatLng l2{n2.location().lat(), n2.location().lon()};

                    NodeId a = graph_.add_node(n1.ref(), l1.lat, l1.lng);
                    NodeId b = graph_.add_node(n2.ref(), l2.lat, l2.lng);

                    double dist    = l1.distance_to(l2);   // Meter
                    double seconds = dist / speed_mps;     // Kantengewicht = Reisezeit (s)

                    if (oneway) {
                        if (reverse) graph_.add_edge(b, a, seconds);
                        else         graph_.add_edge(a, b, seconds);
                    } else {
                        graph_.add_edge_both_ways(a, b, seconds);
                    }
                }
            }

        private:
            Graph& graph_;
            POICollection& pois_;
    };

    }



    Graph Graph::load_from_pbf(const std::string& filepath, POICollection& pois) {
        using Index = osmium::index::map::FlexMem<osmium::unsigned_object_id_type, osmium::Location>;
        using LocationHandler = osmium::handler::NodeLocationsForWays<Index>;

        std::cout << "Reading graph from: " << filepath << std::endl;

        Graph graph;
        Index index;

        osmium::io::File input_file{filepath};
        osmium::io::Reader reader{input_file,
            osmium::osm_entity_bits::node | osmium::osm_entity_bits::way};

        LocationHandler location_handler{index};
        OSMHandler osm_handler{graph, pois};

        osmium::apply(reader, location_handler, osm_handler);
        reader.close();

        graph.finalize();   // CSR aus den gesammelten Kanten bauen

        std::cout << "Graph loaded: " << graph.node_count() << " nodes, "
                  << graph.edge_count() << " edges, "
                  << pois.size() << " POIs" << std::endl;

        return graph;
    }

}
