#include "read_osm.hpp"

#include "osm_model.hpp"

#include "sr/system_info.hpp"

#include <osmium/handler.hpp>
#include <osmium/io/pbf_input.hpp>
#include <osmium/io/reader.hpp>
#include <osmium/visitor.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>

// Objekte von libosmium nur während des Aufrufs gültig -> Benötigtes kopieren

namespace sr::prep {

    namespace {

        // Erfüllt Objekt mind. eine Klasse?
        bool in_any_class(const std::vector<TextFilter>& classes, const osmium::TagList& tags, const ExclusionList& excl) {
            auto get = [&](const char* key) -> const char* {
                const char* v = tags[key];
                return v && excl.match(key, v) < 0 ? v : nullptr;
            };
            for (const TextFilter& c : classes)
                if (text_filter_matches(c, get)) return true;
            return false;
        }

        // Fahrbarer Way (Knoten-IDs hintereinander in refs)
        struct WayRec {
            uint64_t ref_begin;
            uint32_t ref_count;
            double speed_fwd_mps;
            double speed_bwd_mps;
            uint8_t dir;
            uint8_t motorway;
        };

        // Flächen-POI
        struct AreaRec {
            int64_t id;
            uint64_t ref_begin;
            uint32_t ref_count;              // inkl. wiederholtem Startpunkt
            uint32_t tag_begin, tag_count;
        };



        // Pass 1: Ways

        struct WayPass : osmium::handler::Handler {
            const ExclusionList& excl;
            const KeyList& main_keys;
            PoiSet& pois;
            const std::vector<TextFilter>* classes;     // nullptr = alle POIs

            std::vector<int64_t> refs;
            std::vector<WayRec> ways;
            std::vector<int64_t> area_refs;
            std::vector<AreaRec> areas;
            std::vector<TagPair> area_tags;
            std::vector<TagPair> scratch;       // wiederverwendeter Puffer

            WayPass(const ExclusionList& e, const KeyList& k, PoiSet& p, const std::vector<TextFilter>* c)
                : excl(e), main_keys(k), pois(p), classes(c) {}

            // Flächen-POI: geschlossen und mit Haupt-Key
            void area_poi(const osmium::Way& w) {
                const auto& nodes = w.nodes();
                if (nodes.size() < 4 || !w.is_closed()) return;
                bool has_main = false;
                for (const auto& t : w.tags())
                    if (excl.match(t.key(), t.value()) < 0 && main_keys.contains(t.key())) { has_main = true; break; }
                if (!has_main) return;
                if (classes && !in_any_class(*classes, w.tags(), excl)) return;
                scratch.clear();
                for (const auto& t : w.tags()) {
                    if (excl.match(t.key(), t.value()) >= 0) continue;
                    scratch.push_back({pois.dict.intern(t.key()), pois.dict.intern(t.value())});
                }
                areas.push_back({w.id(), area_refs.size(), uint32_t(nodes.size()), uint32_t(area_tags.size()), uint32_t(scratch.size())});
                area_tags.insert(area_tags.end(), scratch.begin(), scratch.end());
                for (const auto& nr : nodes) area_refs.push_back(nr.ref());
            }

            void way(const osmium::Way& w) {
                area_poi(w);        // Way kann beides sein
                const auto& tags = w.tags();
                const WayModel m = evaluate_way([&tags](const char* key) { return tags[key]; });
                if (m.drop != WayDrop::kKept) return;

                const auto& nodes = w.nodes();
                if (nodes.size() < 2) return;
                const std::string_view hw = tags["highway"];
                const uint8_t motorway = hw == "motorway" || hw == "motorway_link";
                ways.push_back({refs.size(), static_cast<uint32_t>(nodes.size()), m.speed_fwd_kmh / 3.6, m.speed_bwd_kmh / 3.6, m.dir, motorway});    // km/h -> m/s
                for (const auto& nr : nodes) refs.push_back(nr.ref());
            }
        };



        // Pass 2: Knoten (Koordinaten der benötigten Knoten, getaggte Knoten zu POIs)

        struct NodePass : osmium::handler::Handler {
            const std::vector<int64_t>& needed;        // sortiert, eindeutig
            std::vector<Coord>& coord;                 // parallel zu needed
            const std::vector<int64_t>& area_needed;
            std::vector<Coord>& area_coord;
            const ExclusionList& excl;
            const KeyList& main_keys;
            PoiSet& pois;
            const std::vector<TextFilter>* classes;

            size_t pos = 0, apos = 0;           // Lesezeiger
            int64_t last_id = INT64_MIN;
            bool unsorted = false;
            uint64_t needed_found = 0;
            std::vector<TagPair> scratch;

            NodePass(const std::vector<int64_t>& n, std::vector<Coord>& c, const std::vector<int64_t>& an,
                     std::vector<Coord>& ac, const ExclusionList& e, const KeyList& k, PoiSet& p,
                     const std::vector<TextFilter>* cl)
                : needed(n), coord(c), area_needed(an), area_coord(ac), excl(e), main_keys(k), pois(p), classes(cl) {}

            void node(const osmium::Node& n) {
                const int64_t id = n.id();
                if (id < last_id) unsorted = true;
                last_id = id;
                const osmium::Location loc = n.location();
                const bool valid = loc.valid();

                // Zeiger vorrücken (IDs und PBF beide aufsteigend)
                while (pos < needed.size() && needed[pos] < id) ++pos;
                if (pos < needed.size() && needed[pos] == id && valid) {
                    coord[pos] = Coord{loc.y(), loc.x()};
                    ++needed_found;
                }
                while (apos < area_needed.size() && area_needed[apos] < id) ++apos;
                if (apos < area_needed.size() && area_needed[apos] == id && valid) {
                    area_coord[apos] = Coord{loc.y(), loc.x()};
                }

                const auto& tags = n.tags();
                if (tags.empty() || !valid) return;

                scratch.clear();
                bool any_excluded = false, has_main = false;
                for (const auto& t : tags) {
                    if (excl.match(t.key(), t.value()) >= 0) {
                        any_excluded = true;
                    } else {
                        scratch.push_back({pois.dict.intern(t.key()), pois.dict.intern(t.value())});
                        if (main_keys.contains(t.key())) has_main = true;
                    }
                }
                // Mit ausgeschlossenem Tag nur mit Haupt-Key behalten
                if (any_excluded && !has_main) return;
                if (classes && !in_any_class(*classes, tags, excl)) return;
                pois.osm_id.push_back(id);
                pois.osm_type.push_back(kPoiNode);
                pois.coord.push_back(Coord{loc.y(), loc.x()});
                pois.tags.insert(pois.tags.end(), scratch.begin(), scratch.end());
                pois.tag_head.push_back(static_cast<uint32_t>(pois.tags.size()));
            }
        };

    }  // namespace

    // Flächenschwerpunkt (Shoelace) in lokaler Ebene
    Coord polygon_centroid(const std::vector<Coord>& pts_in) {
        std::vector<Coord> pts(pts_in);
        if (pts.size() > 1 && pts.front().lat == pts.back().lat && pts.front().lon == pts.back().lon) pts.pop_back();
        if (pts.empty()) return Coord{};
        const double lat0 = pts[0].lat_deg(), lon0 = pts[0].lon_deg();
        const double k = std::cos(lat0 * std::numbers::pi / 180.0);
        double a2 = 0, cx = 0, cy = 0, mx = 0, my = 0;                   // doppelte Fläche, Schwerpunktsummen, Eckpunktsumme
        for (size_t i = 0; i < pts.size(); ++i) {
            const size_t j = (i + 1) % pts.size();
            const double xi = (pts[i].lon_deg() - lon0) * k, yi = pts[i].lat_deg() - lat0;
            const double xj = (pts[j].lon_deg() - lon0) * k, yj = pts[j].lat_deg() - lat0;
            const double cross = xi * yj - xj * yi;
            a2 += cross;
            cx += (xi + xj) * cross;
            cy += (yi + yj) * cross;
            mx += xi;
            my += yi;
        }
        // Fläche ~0 -> Mittel der Eckpunkte
        double x, y;
        if (std::abs(a2) > 1e-14) { x = cx / (3.0 * a2); y = cy / (3.0 * a2); }
        else { x = mx / double(pts.size()); y = my / double(pts.size()); }
        return Coord{int32_t(std::llround((lat0 + y) * 1e7)), int32_t(std::llround((lon0 + x / k) * 1e7))};
    }

    void read_osm(const std::string& pbf_path, const ExclusionList& excl, const ReadOptions& opt,
                  WorkGraph& g, PoiSet& pois, Protocol& proto) {
        if (!opt.main_keys) throw std::invalid_argument("read_osm: main key list missing");


        // Pass 1
        sr::sys::Timer t1;
        WayPass wp(excl, *opt.main_keys, pois, opt.classes);
        {
            osmium::io::Reader reader{pbf_path, osmium::osm_entity_bits::way};
            osmium::apply(reader, wp);
            reader.close();
        }

        // Benötigte Knoten-IDs sortiert und eindeutig (Flächen-POIs getrennt)
        std::vector<int64_t> needed(wp.refs);
        std::sort(needed.begin(), needed.end());
        needed.erase(std::unique(needed.begin(), needed.end()), needed.end());
        std::vector<int64_t> area_needed(wp.area_refs);
        std::sort(area_needed.begin(), area_needed.end());
        area_needed.erase(std::unique(area_needed.begin(), area_needed.end()), area_needed.end());
        proto.stage("pass 1 (ways)", t1.seconds(), {.nodes = needed.size()});


        // Pass 2
        sr::sys::Timer t2;
        std::vector<Coord> coord(needed.size()), area_coord(area_needed.size());
        NodePass np(needed, coord, area_needed, area_coord, excl, *opt.main_keys, pois, opt.classes);
        {
            osmium::io::Reader reader{pbf_path, osmium::osm_entity_bits::node};
            osmium::apply(reader, np);
            reader.close();
        }
        if (np.unsorted)
            throw std::runtime_error("PBF nodes are not sorted by ID; two-pass reading requires sorted input "
                                     "(osmium sort)");


        // Flächen-POIs: fehlt eine Ecke -> verwerfen
        std::vector<Coord> pts;
        for (const AreaRec& a : wp.areas) {
            pts.clear();
            bool ok = true;
            for (uint32_t i = 0; i < a.ref_count; ++i) {
                const int64_t ref = wp.area_refs[a.ref_begin + i];
                const auto it = std::lower_bound(area_needed.begin(), area_needed.end(), ref);
                const Coord c = area_coord[size_t(it - area_needed.begin())];
                if (!c.valid()) { ok = false; break; }
                pts.push_back(c);
            }
            if (!ok) continue;
            pois.osm_id.push_back(a.id);
            pois.osm_type.push_back(kPoiWay);
            pois.coord.push_back(polygon_centroid(pts));
            pois.tags.insert(pois.tags.end(), wp.area_tags.begin() + a.tag_begin, wp.area_tags.begin() + a.tag_begin + a.tag_count);
            pois.tag_head.push_back(static_cast<uint32_t>(pois.tags.size()));
        }
        // Zwischendaten freigeben
        std::vector<int64_t>().swap(wp.area_refs);
        std::vector<AreaRec>().swap(wp.areas);
        std::vector<TagPair>().swap(wp.area_tags);
        pois.dict.release_lookup();
        proto.stage("pass 2 (nodes)", t2.seconds(), {.nodes = np.needed_found, .pois = pois.size()});


        // Segmente bilden
        sr::sys::Timer t3;
        g.coord = std::move(coord);
        if (needed.size() >= kNoNode) throw std::runtime_error("too many nodes for 32-bit ids");

        g.seg.reserve(wp.refs.size() - wp.ways.size());
        for (const WayRec& w : wp.ways) {
            uint32_t prev = 0;
            for (uint32_t i = 0; i < w.ref_count; ++i) {
                const int64_t ref = wp.refs[w.ref_begin + i];
                const auto it = std::lower_bound(needed.begin(), needed.end(), ref);
                const uint32_t cur = static_cast<uint32_t>(it - needed.begin());
                if (i > 0) {
                    if (prev != cur && g.coord[prev].valid() && g.coord[cur].valid()) {
                        Segment s;
                        s.a = prev;
                        s.b = cur;
                        s.len_m = distance_m(g.coord[prev], g.coord[cur]);
                        s.time_ab = s.len_m / w.speed_fwd_mps;      // ungerundet
                        s.time_ba = s.len_m / w.speed_bwd_mps;
                        s.dir = w.dir;
                        s.motorway = w.motorway;
                        g.seg.push_back(s);
                    }
                }
                prev = cur;
            }
        }
        std::vector<int64_t>().swap(wp.refs);
        std::vector<WayRec>().swap(wp.ways);
        std::vector<int64_t>().swap(needed);
        g.keep.assign(g.coord.size(), 0);

        std::vector<uint8_t> used(g.coord.size(), 0);
        for (const auto& s : g.seg) used[s.a] = used[s.b] = 1;
        uint64_t used_nodes = 0;
        for (uint8_t u : used) used_nodes += u;
        proto.stage("raw graph", t3.seconds(), {.nodes = used_nodes, .edges = g.directed_edge_count()});
    }

}  // namespace sr::prep
