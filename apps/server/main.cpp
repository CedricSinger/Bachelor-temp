// HTTP-Server für das Frontend: Routenanfragen, POIs und statische Dateien
// Ein Thread, ein Workspace, Anfragen nacheinander

#include "sr/dataset.hpp"
#include "sr/query.hpp"
#include "sr/run_header.hpp"
#include "sr/ch.hpp"
#include "sr/sequenced_route.hpp"
#include "sr/snapping.hpp"
#include "sr/tag_filter.hpp"
#include "sr/workspace.hpp"

#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/version.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace beast = boost::beast;
namespace http = beast::http;
namespace asio = boost::asio;
using tcp = asio::ip::tcp;
using json = nlohmann::json;

namespace {

    // Alles was ein Endpunkt braucht
    struct Context {
        const sr::Dataset& d;
        const sr::SnapIndex& snap;
        sr::Workspace& ws;
        std::string web_root;   // --web
        sr::BBox box;           // Ausdehnung des Datensatzes
        std::array<const sr::ContractionHierarchy*, sr::kMetricCount> ch{};   // nullptr = keine CH
        std::string data_file{};
    };




    // Hilfsfunktionen

    // Prozent-Kodierung auflösen
    std::string url_decode(std::string_view s) {
        std::string out;
        out.reserve(s.size());
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '%' && i + 2 < s.size() && std::isxdigit((unsigned char)s[i + 1]) && std::isxdigit((unsigned char)s[i + 2])) {
                out.push_back(char(std::stoi(std::string(s.substr(i + 1, 2)), nullptr, 16)));
                i += 2;
            } else if (s[i] == '+') {
                out.push_back(' ');
            } else {
                out.push_back(s[i]);
            }
        }
        return out;
    }

    // Query-String -> Schlüssel/Wert
    std::map<std::string, std::string> parse_query(std::string_view q) {
        std::map<std::string, std::string> params;
        while (!q.empty()) {
            const size_t amp = q.find('&');
            const std::string_view pair = q.substr(0, amp);
            const size_t eq = pair.find('=');
            if (eq != std::string_view::npos) params[url_decode(pair.substr(0, eq))] = url_decode(pair.substr(eq + 1));
            else if (!pair.empty()) params[url_decode(pair)] = "";
            if (amp == std::string_view::npos) break;
            q.remove_prefix(amp + 1);
        }
        return params;
    }

    // [lat, lon] in Grad
    json coord_json(sr::Coord c) { return json::array({c.lat_deg(), c.lon_deg()}); }

    // POI als JSON (Herkunft, Position, Tags))
    json poi_json(const sr::Dataset& d, uint32_t p) {
        json tags = json::object();
        for (uint32_t k = d.poi_tag_head[p]; k < d.poi_tag_head[p + 1]; ++k)
            tags[std::string(d.str(d.poi_tag[k].key))] = std::string(d.str(d.poi_tag[k].value));
        return json{{"osm_id", d.poi_osm_id[p]},
                    {"osm_type", d.poi_osm_type[p] == sr::kPoiWay ? "way" : "node"},
                    {"lat", d.poi_coord[p].lat_deg()},
                    {"lon", d.poi_coord[p].lon_deg()},
                    {"snap_m", d.poi_snap_m[p]},
                    {"tags", std::move(tags)}};
    }

    // [lat, lon] -> Coord
    sr::Coord parse_latlon(const json& j) {
        if (!j.is_array() || j.size() != 2 || !j[0].is_number() || !j[1].is_number())
            throw std::invalid_argument("expected [lat, lon]");
        return sr::Coord{int32_t(std::llround(j[0].get<double>() * 1e7)), int32_t(std::llround(j[1].get<double>() * 1e7))};
    }




    // Endpunkte

    json handle_info(const Context& c) {
        return json{{"dataset", c.data_file},
                    {"nodes", c.d.node_count()},
                    {"edges", c.d.edge_count()},
                    {"pois", c.d.poi_count()},
                    {"bbox", {c.box.min_lat, c.box.min_lon, c.box.max_lat, c.box.max_lon}},
                    {"ch_time", c.ch[size_t(sr::Metric::kTime)] != nullptr},
                    {"ch_distance", c.ch[size_t(sr::Metric::kDistance)] != nullptr},
                    {"build", sr::build::summary()}};
    }

    // Routenanfrage: JSON -> Vorbereitung -> Suche -> Antwort (Validierungsfehler als ok:false statt HTTP-Fehler)
    json handle_route(Context& c, const json& req) {
        sr::sys::Timer t_total;



        // JSON -> QuerySpec
        sr::QuerySpec q;
        q.start = parse_latlon(req.at("start"));
        q.target = parse_latlon(req.at("target"));
        if (req.contains("stops")) {
            uint32_t k = 0;
            for (const auto& s : req.at("stops")) {
                sr::StopSpec st;
                st.id = s.contains("id") ? s.at("id").get<std::string>() : "s" + std::to_string(k);
                st.filter = s.at("filter").get<std::string>();
                q.stops.push_back(std::move(st));
                ++k;
            }
        }
        // Regeln: "chain" (Standard), "free" oder Liste  von Paaren
        if (!req.contains("rules") || (req.at("rules").is_string() && req.at("rules").get<std::string>() == "chain")) {
            q.set_chain_rules();
        } else if (req.at("rules").is_string()) {
            if (req.at("rules").get<std::string>() != "free")
                throw std::invalid_argument("unknown rules '" + req.at("rules").get<std::string>() + "'");
        } else {
            for (const auto& r : req.at("rules")) q.rules.push_back({r.at(0).get<std::string>(), r.at(1).get<std::string>()});
        }
        const std::string metric = req.value("metric", std::string("time"));
        if (metric == "distance") q.metric = sr::Metric::kDistance;
        else if (metric != "time") throw std::invalid_argument("unknown metric '" + metric + "'");
        sr::SequencedOptions opt;
        const std::string method = req.value("method", std::string("iterative"));
        const std::optional<sr::MethodSpec> spec = sr::parse_method_spec(method);
        if (!spec) throw std::invalid_argument("unknown method '" + method + "'");
        opt.method = spec->method;
        opt.order = spec->order;
        // CH: Klasse je Stopp zuordnen
        if (spec->ch) {
            const sr::ContractionHierarchy* ch = c.ch[size_t(q.metric)];
            if (!ch) throw std::invalid_argument("method " + method + ": no ch for metric " + metric + " (server --ch)");
            for (sr::StopSpec& s : q.stops) {
                const auto cls = ch->find_class(s.filter);
                if (!cls) throw std::invalid_argument("method " + method + ": '" + s.filter + "' is not a POI class of the ch");
                s.filter = ch->class_filter[*cls];
                opt.stop_class.push_back(*cls);
            }
            opt.ch = ch;
        }
        // Erste Schranke in Einheit der Metrik
        opt.d_start_ds = uint32_t(std::max(1.0, req.value("d_start_s", 600.0) * 10.0));
        opt.d_start_dm = uint32_t(std::max(1.0, req.value("d_start_km", 10.0) * 10000.0));



        // Vorbereitung
        sr::sys::Timer t_prep;
        const sr::PreparedQuery p = sr::prepare_query(c.d, c.snap, q);
        const double prep_ms = t_prep.millis();
        json res;
        res["warnings"] = p.warnings;
        res["errors"] = p.errors;
        // Lotfußpunkte immer zurückgeben
        if (p.start.found) res["snap_start"] = {{"point", coord_json(p.start.point)}, {"dist_m", p.start.dist_m}};
        if (p.target.found) res["snap_target"] = {{"point", coord_json(p.target.point)}, {"dist_m", p.target.dist_m}};
        if (!p.ok()) { res["ok"] = false; return res; }



        // Suche
        sr::sys::Timer t_route;
        const sr::Route r = sr::sequenced_route(c.d, c.ws, p, opt);
        const double route_ms = t_route.millis();



        // Antwort
        res["ok"] = true;
        res["found"] = r.found;
        const bool is_time = q.metric == sr::Metric::kTime;
        const json final_cap = opt.method == sr::Method::kNaive ? json(nullptr)
                                                               : json(r.stats.final_cap / (is_time ? 10.0 : 10000.0));
        // Messwerte für Profiltabelle
        res["stats"] = {{"method", method},
                        {"metric", metric},
                        {"prepare_ms", prep_ms},
                        {"route_ms", route_ms},
                        {"pops", r.stats.pops},
                        {"relaxed", r.stats.relaxed},
                        {"rounds", r.stats.rounds},
                        {"orders", r.stats.orders},
                        {"order_strategy", sr::order_strategy_name(opt.order)},
                        {"phases", r.stats.phases},
                        {"states", r.stats.states},
                        {"fixed_order", p.total_order},
                        {is_time ? "final_cap_s" : "final_cap_km", final_cap}};
        if (!r.found) return res;   // keine Route

        res["metric"] = metric;
        res["time_s"] = r.time_ds / 10.0;
        res["length_km"] = r.length_m / 1000.0;
        json order = json::array();
        for (uint32_t k : r.order) order.push_back(q.stops[k].id);
        res["order"] = std::move(order);

        // Polyline an den Stopps in Abschnitte teilen (GeoJSON)
        json legs = json::array();
        size_t from = 0;
        uint32_t prev_arrival = 0;
        auto add_leg = [&](size_t to, uint32_t arrival) {
            json coords = json::array();
            for (size_t i = from; i <= to && i < r.geometry.size(); ++i)
                coords.push_back({r.geometry[i].lon_deg(), r.geometry[i].lat_deg()});
            legs.push_back({{"type", "Feature"},
                            {"geometry", {{"type", "LineString"}, {"coordinates", std::move(coords)}}},
                            {"properties", {{"leg", legs.size()}, {"time_s", (arrival - prev_arrival) / 10.0}}}});
            from = to;
            prev_arrival = arrival;
        };
        json visits = json::array();
        for (const auto& v : r.visits) {
            add_leg(v.geom_index, v.arrival_ds);
            json jv = {{"stop_id", q.stops[v.stop].id},
                       {"filter", q.stops[v.stop].filter},
                       {"node", coord_json(c.d.node_coord[v.node])},
                       {"arrival_s", v.arrival_ds / 10.0}};
            if (v.poi != sr::kNoNode) jv["poi"] = poi_json(c.d, v.poi);
            visits.push_back(std::move(jv));
        }
        add_leg(r.geometry.size() - 1, r.time_ds);
        res["legs"] = {{"type", "FeatureCollection"}, {"features", std::move(legs)}};
        res["visits"] = std::move(visits);
        res["stats"]["total_ms"] = t_total.millis();
        return res;
    }

    // POIs eines Filters im Ausschnitt (begrenzt auf limit)
    json handle_pois(const Context& c, const std::map<std::string, std::string>& params) {
        const auto fit = params.find("filter");
        if (fit == params.end() || fit->second.empty()) throw std::invalid_argument("missing filter");
        const sr::ParsedFilter pf = sr::parse_tag_filter(c.d, fit->second);
        if (!pf.ok()) throw std::invalid_argument(pf.error);
        double lat0 = -90, lon0 = -180, lat1 = 90, lon1 = 180;
        if (const auto b = params.find("bbox"); b != params.end() &&
            std::sscanf(b->second.c_str(), "%lf,%lf,%lf,%lf", &lat0, &lon0, &lat1, &lon1) != 4)
            throw std::invalid_argument("bbox must be lat_min,lon_min,lat_max,lon_max");
        size_t limit = 3000;
        if (const auto l = params.find("limit"); l != params.end()) limit = std::min<size_t>(20000, std::stoul(l->second));

        const auto nodes = sr::evaluate_filter(c.d, pf.filter);
        json features = json::array();
        size_t matched = 0;   // auch über Limit
        for (uint32_t v : nodes) {
            for (uint32_t k = c.d.node_poi_head[v]; k < c.d.node_poi_head[v + 1]; ++k) {
                const uint32_t p = c.d.node_poi[k];
                const sr::Coord pc = c.d.poi_coord[p];
                if (pc.lat_deg() < lat0 || pc.lat_deg() > lat1 || pc.lon_deg() < lon0 || pc.lon_deg() > lon1) continue;
                if (!sr::poi_matches_filter(c.d, p, pf.filter)) continue;
                if (++matched > limit) continue;
                json props = poi_json(c.d, p);
                features.push_back({{"type", "Feature"},
                                    {"geometry", {{"type", "Point"}, {"coordinates", {pc.lon_deg(), pc.lat_deg()}}}},
                                    {"properties", std::move(props)}});
            }
        }
        return json{{"type", "FeatureCollection"}, {"features", std::move(features)},
                    {"matched", matched}, {"truncated", matched > limit}, {"category_nodes", nodes.size()},
                    {"unknown", pf.unknown}};
    }




    // Dateiserver

    // Content-Type nach Dateiendung
    const char* mime_type(const std::string& path) {
        auto ends = [&](const char* ext) { return path.size() >= std::strlen(ext) && path.compare(path.size() - std::strlen(ext), std::string::npos, ext) == 0; };
        if (ends(".html")) return "text/html; charset=utf-8";
        if (ends(".js")) return "application/javascript; charset=utf-8";
        if (ends(".css")) return "text/css; charset=utf-8";
        if (ends(".json")) return "application/json";
        if (ends(".png")) return "image/png";
        if (ends(".svg")) return "image/svg+xml";
        if (ends(".ico")) return "image/x-icon";
        return "application/octet-stream";
    }

    // Pfadschutz: nichts außerhalb des Web-Verzeichnisses
    bool safe_path(const std::string& decoded) {
        if (decoded.empty() || decoded[0] != '/') return false;
        if (decoded.find('\\') != std::string::npos || decoded.find('\0') != std::string::npos) return false;
        if (decoded.find(':') != std::string::npos) return false;
        size_t pos = 0;
        while (pos < decoded.size()) {
            const size_t next = decoded.find('/', pos + 1);
            const std::string seg = decoded.substr(pos + 1, next == std::string::npos ? std::string::npos : next - pos - 1);
            if (seg == "..") return false;
            if (next == std::string::npos) break;
            pos = next;
        }
        return true;
    }




    // HTTP

    http::response<http::string_body> make(http::status st, const std::string& body, const char* type, unsigned version) {
        http::response<http::string_body> res{st, version};
        res.set(http::field::server, "sequenced-routes");
        res.set(http::field::content_type, type);
        res.set(http::field::cache_control, "no-store");
        res.keep_alive(false);      // sonst blockiert offene Verbindung den Server
        res.body() = body;
        res.prepare_payload();
        return res;
    }

    // Router: Endpunkt wählen, Ausnahmen -> HTTP 400
    http::response<http::string_body> handle(Context& c, const http::request<http::string_body>& req) {
        const std::string target(req.target());
        const size_t qpos = target.find('?');
        const std::string path = url_decode(target.substr(0, qpos));
        const auto params = parse_query(qpos == std::string::npos ? std::string_view() : std::string_view(target).substr(qpos + 1));
        const unsigned v = req.version();
        try {
            if (path == "/api/info" && req.method() == http::verb::get)
                return make(http::status::ok, handle_info(c).dump(), "application/json", v);
            if (path == "/api/route" && req.method() == http::verb::post) {
                const json body = json::parse(req.body());
                return make(http::status::ok, handle_route(c, body).dump(), "application/json", v);
            }
            if (path == "/api/pois" && req.method() == http::verb::get)
                return make(http::status::ok, handle_pois(c, params).dump(), "application/json", v);
            if (path.rfind("/api/", 0) == 0)
                return make(http::status::not_found, json{{"error", "unknown endpoint"}}.dump(), "application/json", v);
            // Sonst statische Datei
            if (req.method() != http::verb::get)
                return make(http::status::method_not_allowed, "method not allowed", "text/plain", v);
            std::string file = path == "/" ? "/index.html" : path;
            if (!safe_path(file)) return make(http::status::forbidden, "forbidden", "text/plain", v);
            std::ifstream in(c.web_root + file, std::ios::binary);
            if (!in) return make(http::status::not_found, "not found", "text/plain", v);
            std::ostringstream ss;
            ss << in.rdbuf();
            return make(http::status::ok, ss.str(), mime_type(file), v);
        } catch (const json::exception& e) {
            return make(http::status::bad_request, json{{"error", std::string("invalid JSON: ") + e.what()}}.dump(), "application/json", v);
        } catch (const std::exception& e) {
            return make(http::status::bad_request, json{{"error", e.what()}}.dump(), "application/json", v);
        }
    }

}  // namespace

int main(int argc, char* argv[]) {
    sr::print_run_header(stdout, "server");

    // Kommandozeile
    std::string data, web = "frontend", host = "127.0.0.1";
    std::vector<std::string> ch_paths;   // je Metrik eine
    unsigned short port = 8080;
    for (int i = 1; i < argc; ++i) {
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
        const char* a = argv[i];
        const char* v = nullptr;
        if (!std::strcmp(a, "--data") && (v = next())) data = v;
        else if (!std::strcmp(a, "--web") && (v = next())) web = v;
        else if (!std::strcmp(a, "--port") && (v = next())) port = (unsigned short)std::stoi(v);
        else if (!std::strcmp(a, "--host") && (v = next())) host = v;
        else if (!std::strcmp(a, "--ch") && (v = next())) ch_paths.push_back(v);
        else {
            std::fprintf(stderr, "usage: server --data FILE.srd [--ch FILE.ch]... [--web DIR] [--port 8080] [--host 127.0.0.1]\n");
            return 1;
        }
    }
    if (data.empty()) { std::fprintf(stderr, "server: --data is required\n"); return 1; }

    try {
        sr::sys::Timer t;
        const sr::Dataset d = sr::Dataset::load(data);
        sr::SnapIndex snap;
        snap.build(d);
        sr::Workspace ws;
        sr::BBox box;
        for (const auto& cc : d.node_coord) box.extend(cc);
        Context ctx{d, snap, ws, web, box};
        ctx.data_file = data;
        std::vector<sr::ContractionHierarchy> chs;
        chs.reserve(ch_paths.size());   // Adressen bleiben stabil
        for (const std::string& path : ch_paths) {
            chs.push_back(sr::ContractionHierarchy::load(path, d));
            const sr::Metric m = chs.back().metric;
            if (ctx.ch[size_t(m)]) throw std::runtime_error(std::string("two --ch files for metric ") + sr::metric_name(m));
            ctx.ch[size_t(m)] = &chs.back();
            std::printf("[server] ch %s: metric %s, %llu edges, %zu classes\n", path.c_str(), sr::metric_name(m),
                        (unsigned long long)chs.back().edge_count(), chs.back().class_name.size());
        }
        std::printf("[server] dataset %s: %u nodes, %llu edges, %u POIs, loaded in %.1f s\n", data.c_str(), d.node_count(),
                    (unsigned long long)d.edge_count(), d.poi_count(), t.seconds());
        std::printf("[server] memory: %s\n", sr::sys::memory_summary().c_str());

        asio::io_context ioc{1};
        tcp::acceptor acceptor{ioc, {asio::ip::make_address(host), port}};
        std::printf("[server] listening on http://%s:%u (web root '%s'), one request at a time\n", host.c_str(), port, web.c_str());
        std::fflush(stdout);
        // Hauptschleife: annehmen, lesen, beantworten, schließen
        for (;;) {
            tcp::socket socket{ioc};
            acceptor.accept(socket);
            beast::error_code ec;
            beast::flat_buffer buffer;
            http::request_parser<http::string_body> parser;
            parser.body_limit(1 << 20);     // max. 1 MiB
            http::read(socket, buffer, parser, ec);
            if (ec) continue;
            const auto& req = parser.get();
            sr::sys::Timer tr;
            auto res = handle(ctx, req);
            http::write(socket, res, ec);
            socket.shutdown(tcp::socket::shutdown_send, ec);
            if (std::string_view(req.target()).rfind("/api/", 0) == 0) {
                std::printf("[server] %s %s -> %u (%.1f ms)\n", std::string(req.method_string()).c_str(),
                            std::string(req.target()).substr(0, 120).c_str(), res.result_int(), tr.millis());
                std::fflush(stdout);
            }
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "server: error: %s\n", e.what());
        return 1;
    }
}
