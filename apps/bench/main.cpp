// Messprogramm: Laden, Speicher, Tag-Filter, Snapping, Routensuche auf Anfragesätzen, Anfragegenerator
// Verweigert Messungen in nicht optimierten Builds

#include "sr/ch.hpp"
#include "sr/dataset.hpp"
#include "sr/query.hpp"
#include "sr/sequenced_route.hpp"
#include "sr/workspace.hpp"
#include "sr/system_info.hpp"
#include "sr/run_header.hpp"
#include "sr/snapping.hpp"
#include "sr/tag_filter.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <map>
#include <new>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace {

    void usage() {
        std::fprintf(stderr,
            "usage: bench --data FILE.srd [--info] [--filter TEXT]... [--snap LAT,LON] [--snap-bench N]\n"
            "  --info           load time and memory balance per structure\n"
            "  --filter TEXT    evaluate a tag filter, e.g. \"amenity=fuel\" or \"shop\" (any value)\n"
            "  --snap LAT,LON   snap one point onto the road network\n"
            "  --snap-bench N   snap N random points (graph nodes moved by up to 500 m)\n"
            "  --queries CSV    prepare each query of a query file (id,s_lat,s_lng,t_lat,t_lng,...)\n"
            "  --seq A;B;...    stop filters for --queries (default: B0 sequence)\n"
            "  --order O        fixed (stops in --seq order, default) | free (best of all orders)\n"
            "  --rules R        partial order instead of --order, e.g. \"0<1;2<3\" (indices into --seq)\n"
            "  --route M        with --queries: compute routes, M = comma-separated list of\n"
            "                   [ch-]naive|iterative[+enum|+bound|+prefix|+subset]\n"
            "                   (e.g. iterative,ch-iterative+prefix; costs are compared to the first)\n"
            "  --ch FILE.ch     contraction hierarchy from build_ch (for ch-*; --seq may use class names)\n"
            "  --out FILE.csv   per-query results for --route\n"
            "  --metric M       time (fastest route, default) | distance (shortest route)\n"
            "  --d-start S      iterative, metric time: first bound D' in seconds (default 600)\n"
            "  --d-start-km K   iterative, metric distance: first bound D' in km (default 10)\n"
            "  --warmup N       unmeasured warm-up queries per method for --route (default 5)\n"
            "  --schedule S     passes (default: each method runs the whole set after its own warm-up)\n"
            "                   | interleaved (per query all methods, rotating start method)\n"
            "  --repeat K       runs shorter than --repeat-below ms are repeated K times, median kept (default 1)\n"
            "  --repeat-below MS  (default 1000)\n"
            "  --timeout S      time limit per search in s (status 'timeout', default none)\n"
            "  --skip-after-timeouts N  skip a method for the rest of the set after N timeouts\n"
            "  --geometry       also build the route polyline (server condition; default off)\n"
            "  --pin-core N     pin the measurement to logical core N, high priority\n"
            "  --json FILE      summary of --route as JSON (build, machine, dataset, statistics)\n"
            "  --label TEXT     label for the JSON summary\n"
            "  --generate N     generate N queries (template method) into --gen-out\n"
            "  --gen-out FILE   --min-km A --max-km B --seed S (defaults 40, 50, 42)\n"
            "  --allow-unoptimized\n");
    }

    double mb(uint64_t b) { return double(b) / 1048576.0; }

    // Speicherbilanz je Array und Gruppe
    void print_memory(const sr::Dataset& d, const sr::SnapIndex& snap) {
        std::map<std::string, uint64_t> group_bytes;
        uint64_t total = 0;
        std::printf("\n%-24s %-26s %14s %12s\n", "group", "array", "elements", "MB");
        for (const auto& it : d.memory_report()) {
            std::printf("%-24s %-26s %14llu %12.1f\n", it.group.c_str(), it.name.c_str(),
                        (unsigned long long)it.elements, mb(it.bytes));
            group_bytes[it.group] += it.bytes;
            total += it.bytes;
        }
        std::printf("%-24s %-26s %14llu %12.1f\n", "snapping", "piece grid (built)",
                    (unsigned long long)snap.piece_count(), mb(snap.memory_bytes()));
        group_bytes["snapping"] += snap.memory_bytes();
        total += snap.memory_bytes();
        std::printf("\nper group:\n");
        for (const auto& [g, b] : group_bytes) std::printf("  %-24s %10.1f MB  (%llu bytes)\n", g.c_str(), mb(b), (unsigned long long)b);
        std::printf("  %-24s %10.1f MB  (%llu bytes)\n", "TOTAL", mb(total), (unsigned long long)total);
    }

    bool parse_latlon(const char* s, sr::Coord& c) {
        double lat, lon;
        if (std::sscanf(s, "%lf,%lf", &lat, &lon) != 2) return false;
        c.lat = int32_t(std::llround(lat * 1e7));
        c.lon = int32_t(std::llround(lon * 1e7));
        return true;
    }

    // Ergebnis einer Anbindung ausgeben
    void print_snap(const sr::Dataset& d, const sr::SnapPoint& s) {
        if (!s.found) { std::printf("  not found\n"); return; }
        auto w = [&](bool ba) { return d.seg_passable(s.seg, ba) ? d.seg_time[2 * size_t(s.seg) + ba] / 10.0 : -1.0; };
        std::printf("  segment %u (a=%u, b=%u), frac_ab %.4f, frac_ba %.4f, frac_len %.4f, point %.7f,%.7f, distance %.1f m\n", s.seg,
                    s.node_a, s.node_b, s.frac_ab, s.frac_ba, s.frac_len, s.point.lat_deg(), s.point.lon_deg(), s.dist_m);
        std::printf("  length %.1f m; a->b %s (%.1f s), b->a %s (%.1f s)\n", d.seg_length[s.seg] / 10.0,
                    d.seg_passable(s.seg, false) ? "yes" : "none", w(false), d.seg_passable(s.seg, true) ? "yes" : "none", w(true));
    }

    // Kennzahlen einer Messreihe
    struct Stat { double mean, median, p95, max, min, sd; };
    Stat stats(std::vector<double> v) {
        if (v.empty()) return {0, 0, 0, 0, 0, 0};
        std::sort(v.begin(), v.end());
        double sum = 0;
        for (double x : v) sum += x;
        const double mean = sum / double(v.size());
        double sq = 0;
        for (double x : v) sq += (x - mean) * (x - mean);
        const double sd = v.size() > 1 ? std::sqrt(sq / double(v.size() - 1)) : 0.0;
        return {mean, v[v.size() / 2], v[std::min(v.size() - 1, size_t(double(v.size()) * 0.95))], v.back(), v.front(), sd};
    }

    nlohmann::json stat_json(const std::vector<double>& v) {
        const Stat s = stats(v);
        return {{"n", v.size()}, {"mean", s.mean}, {"sd", s.sd}, {"median", s.median}, {"p95", s.p95}, {"min", s.min}, {"max", s.max}};
    }

    struct QueryRow { int id; sr::Coord s, t; };

    // Anfragesatz aus CSV lesen
    std::vector<QueryRow> read_queries(const std::string& csv) {
        std::ifstream in(csv);
        if (!in) throw std::runtime_error("cannot open query file " + csv);
        std::vector<QueryRow> rows;
        std::string line;
        std::getline(in, line);
        while (std::getline(in, line)) {
            double id, slat, slng, tlat, tlng;
            if (std::sscanf(line.c_str(), "%lf,%lf,%lf,%lf,%lf", &id, &slat, &slng, &tlat, &tlng) != 5) continue;
            rows.push_back({int(id), sr::Coord{int32_t(std::llround(slat * 1e7)), int32_t(std::llround(slng * 1e7))},
                            sr::Coord{int32_t(std::llround(tlat * 1e7)), int32_t(std::llround(tlng * 1e7))}});
        }
        if (rows.empty()) throw std::runtime_error("no queries in " + csv);
        return rows;
    }

    std::vector<std::string> split_seq(const std::string& seq) {
        std::vector<std::string> filters;
        std::stringstream ss(seq);
        std::string f;
        while (std::getline(ss, f, ';')) if (!f.empty()) filters.push_back(f);
        return filters;
    }

    // Einstellungen eines --route-Laufs
    struct RunContext {
        std::string data_path, query_file, seq, methods, out_csv, json_out, label, ch_path;
        std::string cmdline;
        const sr::ContractionHierarchy* ch = nullptr;
        sr::Metric metric = sr::Metric::kTime;
        bool free_order = false;   // alle m! Reihenfolgen
        std::string rules;         // Teilordnung, ersetzt --order
        uint32_t d_start_ds = 6000, d_start_dm = 100000, warmup = 5;
        double load_s = 0;
        bool interleaved = false;
        uint32_t repeat = 1;               // Median aus k Läufen ...
        double repeat_below_ms = 1000;     // ... wenn erster Lauf kürzer
        double timeout_s = 0;              // 0 = keins
        uint32_t skip_after = 0;
        bool geometry = false;
        int pin_core = -1;
    };

    // Ergebnis eines Verfahrens auf einer Anfrage
    struct Cell {
        std::string status = "pending";
        bool found = false;
        uint32_t cost = 0, time_ds = 0, rounds = 0, final_cap = 0, reps = 0;
        uint64_t pops = 0, rel = 0, phases = 0, states = 0, orders = 0;
        double length_m = 0, ms = 0;
        std::string order;
        bool ok() const { return status == "ok"; }
    };

    struct MethodRun {
        std::string name;
        sr::SequencedOptions opt;
        std::vector<Cell> cells;   // eine je Anfrage
        uint32_t timeouts = 0;
    };

    std::string csv_safe(std::string s) {
        for (char& c : s) if (c == ',' || c == '\n' || c == '\r') c = ';';
        return s;
    }

    // Verfahren auf einem Anfragesatz messen und Kosten vergleichen (Messplan passes oder interleaved, Median bei kurzen Läufen)
    void run_routes(const sr::Dataset& d, const sr::SnapIndex& snap, const RunContext& rc) {
        const auto rows = read_queries(rc.query_file);
        const size_t n = rows.size();
        // Mit --ch auch Klassennamen erlaubt
        std::vector<std::string> filters;
        std::vector<uint32_t> stop_class;
        for (const std::string& f : split_seq(rc.seq)) {
            const std::optional<uint32_t> c = rc.ch ? rc.ch->find_class(f) : std::nullopt;
            filters.push_back(c ? rc.ch->class_filter[*c] : f);
            if (c) stop_class.push_back(*c);
        }
        std::vector<std::pair<uint32_t, uint32_t>> rule_pairs;
        for (const std::string& r : split_seq(rc.rules)) {
            unsigned a = 0, b = 0;
            if (std::sscanf(r.c_str(), "%u<%u", &a, &b) != 2 || a >= filters.size() || b >= filters.size())
                throw std::runtime_error("--rules: cannot read '" + r + "' (expected i<j with stop indices from --seq)");
            rule_pairs.push_back({a, b});
        }
        const char* order_mode = !rule_pairs.empty() ? "rules" : rc.free_order ? "free" : "fixed";
        std::vector<MethodRun> runs;
        {
            std::stringstream ss(rc.methods);
            for (std::string m; std::getline(ss, m, ',');) {
                if (m.empty()) continue;
                const std::optional<sr::MethodSpec> spec = sr::parse_method_spec(m);
                if (!spec) throw std::runtime_error("unknown method '" + m + "' in --route ([ch-]naive|iterative[+enum|+bound|+prefix|+subset])");
                MethodRun mr;
                mr.name = m;
                mr.opt.method = spec->method;
                mr.opt.order = spec->order;
                mr.opt.d_start_ds = rc.d_start_ds;
                mr.opt.d_start_dm = rc.d_start_dm;
                mr.opt.with_geometry = rc.geometry;
                mr.opt.max_ms = rc.timeout_s * 1000.0;
                if (spec->ch) {
                    if (!rc.ch) throw std::runtime_error("method " + m + " needs --ch");
                    if (rc.ch->metric != rc.metric)
                        throw std::runtime_error(std::string("--ch was built for metric ") + sr::metric_name(rc.ch->metric) +
                                                 ", query metric is " + sr::metric_name(rc.metric));
                    if (stop_class.size() != filters.size())
                        throw std::runtime_error("method " + m + ": every --seq item must be a class of the ch");
                    mr.opt.ch = rc.ch;
                    mr.opt.stop_class = stop_class;
                }
                mr.cells.assign(n, Cell{});
                runs.push_back(std::move(mr));
            }
        }
        if (runs.empty()) throw std::runtime_error("--route: no method");
        const size_t M = runs.size();

        // 1. Alle Anfragen vorbereiten
        std::vector<sr::PreparedQuery> prepared(n);
        std::vector<double> prep_ms_q(n, 0);
        for (size_t qi = 0; qi < n; ++qi) {
            sr::QuerySpec q;
            q.start = rows[qi].s;
            q.target = rows[qi].t;
            q.metric = rc.metric;
            for (size_t k = 0; k < filters.size(); ++k) q.stops.push_back({"s" + std::to_string(k), filters[k]});
            if (!rule_pairs.empty()) {
                for (const auto& [a, b] : rule_pairs) q.rules.push_back({"s" + std::to_string(a), "s" + std::to_string(b)});
            } else if (!rc.free_order) {
                q.set_chain_rules();
            }
            sr::sys::Timer tp;
            prepared[qi] = sr::prepare_query(d, snap, q);
            prep_ms_q[qi] = tp.millis();
        }
        // |C_k| je Stopp
        std::vector<uint64_t> stop_sizes;
        for (const auto& p : prepared)
            if (p.ok()) { for (const auto& c : p.stop_nodes) stop_sizes.push_back(c.size()); break; }

        // Messplatz ruhig stellen (erst nach Laden)
        std::string pin_result = "not pinned";
        if (rc.pin_core >= 0) {
            const std::string err = sr::sys::pin_to_core(unsigned(rc.pin_core));
            pin_result = err.empty() ? "core " + std::to_string(rc.pin_core) + ", high priority" : "failed: " + err;
            std::fprintf(stderr, "[bench] pin: %s\n", pin_result.c_str());
        }

        sr::Workspace ws;
        const double timeout_ms = rc.timeout_s * 1000.0;

        // Eine Messung: Verfahren m auf Anfrage qi
        auto measure = [&](MethodRun& m, size_t qi) {
            Cell& c = m.cells[qi];
            c = Cell{};
            if (!prepared[qi].ok()) { c.status = "prepare_failed"; return; }
            if (rc.skip_after > 0 && m.timeouts >= rc.skip_after) { c.status = "skipped"; return; }
            try {
                std::vector<double> times;
                sr::Route r;
                for (uint32_t k = 0; k < std::max<uint32_t>(1, rc.repeat); ++k) {
                    sr::sys::Timer t;   // nur Suche
                    r = sr::sequenced_route(d, ws, prepared[qi], m.opt);
                    times.push_back(t.millis());
                    if (times.front() >= rc.repeat_below_ms) break;
                }
                std::sort(times.begin(), times.end());
                const size_t h = times.size() / 2;
                c.ms = times.size() % 2 ? times[h] : 0.5 * (times[h - 1] + times[h]);
                c.reps = uint32_t(times.size());
                c.status = "ok";
                c.found = r.found;
                c.cost = r.cost;
                c.time_ds = r.time_ds;
                c.length_m = r.length_m;
                c.pops = r.stats.pops;
                c.rel = r.stats.relaxed;
                c.rounds = r.stats.rounds;
                c.final_cap = r.stats.final_cap;
                c.phases = r.stats.phases;
                c.states = r.stats.states;
                c.orders = r.stats.orders;
                for (uint32_t k : r.order) c.order += (c.order.empty() ? "" : "-") + std::to_string(k);
            } catch (const sr::SearchTimeout&) {
                c.status = "timeout";
                c.ms = timeout_ms;
                ++m.timeouts;
            } catch (const std::bad_alloc&) {
                c.status = "error: out of memory";
            } catch (const std::exception& e) {
                c.status = csv_safe(std::string("error: ") + e.what());
            }
        };
        // Aufwärmen (nicht gemessen)
        auto warm_up = [&](MethodRun& m) {
            uint32_t done = 0;
            for (size_t qi = 0; qi < n && done < rc.warmup; ++qi) {
                if (!prepared[qi].ok()) continue;
                ++done;
                try { sr::sequenced_route(d, ws, prepared[qi], m.opt); } catch (const std::exception&) {}
            }
        };

        const bool is_time = rc.metric == sr::Metric::kTime;
        const double unit_div = is_time ? 10.0 : 10000.0;
        const char* unit = is_time ? "s" : "km";

        // CSV je Anfrage, nach jedem Durchgang neu geschrieben (Stand bleibt bei Abbruch erhalten)
        auto write_csv = [&]() {
            if (rc.out_csv.empty()) return;
            std::ofstream out(rc.out_csv);
            if (!out) throw std::runtime_error("cannot write " + rc.out_csv);
            out << "id,snap_s_m,snap_t_m,prepare_ms";
            for (const MethodRun& m : runs)
                for (const char* col : {"status", "cost", "time_s", "pops", "relaxed", "rounds", "phases", "states", "final_cap", "ms", "reps"})
                    out << "," << m.name << "_" << col;
            out << ",length_km,metric,order_mode,orders,order\n";
            char buf[320];
            for (size_t qi = 0; qi < n; ++qi) {
                const sr::PreparedQuery& p = prepared[qi];
                std::snprintf(buf, sizeof(buf), "%d,%.2f,%.2f,%.3f", rows[qi].id, p.start.dist_m, p.target.dist_m, prep_ms_q[qi]);
                out << buf;
                const Cell* ref = nullptr;   // erste gelöste Zelle
                for (const MethodRun& m : runs) {
                    const Cell& x = m.cells[qi];
                    if (!ref && x.ok()) ref = &x;
                    out << "," << x.status;
                    if (x.ok())
                        std::snprintf(buf, sizeof(buf), ",%u,%.1f,%llu,%llu,%u,%llu,%llu,%.1f,%.3f,%u", x.cost, x.time_ds / 10.0,
                                      (unsigned long long)x.pops, (unsigned long long)x.rel, x.rounds, (unsigned long long)x.phases,
                                      (unsigned long long)x.states, x.final_cap / unit_div, x.ms, x.reps);
                    else if (x.status == "timeout")
                        std::snprintf(buf, sizeof(buf), ",,,,,,,,,%.3f,", x.ms);
                    else
                        std::snprintf(buf, sizeof(buf), ",,,,,,,,,,");
                    out << buf;
                }
                if (ref)
                    std::snprintf(buf, sizeof(buf), ",%.3f,%s,%s,%llu,%s\n", ref->length_m / 1000.0, sr::metric_name(rc.metric),
                                  order_mode, (unsigned long long)ref->orders, ref->order.c_str());
                else
                    std::snprintf(buf, sizeof(buf), ",,%s,%s,,\n", sr::metric_name(rc.metric), order_mode);
                out << buf;
            }
        };

        // 2. Messen
        sr::sys::Timer total;
        auto progress = [&](const std::string& what, size_t done) {
            if (done % 10 == 0 || done == n)
                std::fprintf(stderr, "[bench] %s %zu/%zu queries (%.0f s)\n", what.c_str(), done, n, total.seconds());
        };
        if (!rc.interleaved) {
            for (MethodRun& m : runs) {
                warm_up(m);
                for (size_t qi = 0; qi < n; ++qi) {
                    measure(m, qi);
                    progress(m.name, qi + 1);
                }
                write_csv();
            }
        } else {
            for (MethodRun& m : runs) warm_up(m);
            for (size_t qi = 0; qi < n; ++qi) {
                for (size_t k = 0; k < M; ++k) measure(runs[(qi + k) % M], qi);
                write_csv();
                progress("interleaved", qi + 1);
            }
        }
        const double total_s = total.seconds();

        // 3. Auswerten
        std::vector<bool> common(n, true);
        for (size_t qi = 0; qi < n; ++qi)
            for (const MethodRun& m : runs) if (!m.cells[qi].ok()) common[qi] = false;
        // Alle Verfahren müssen dieselben Kosten liefern
        uint32_t mismatch = 0;
        for (size_t qi = 0; qi < n; ++qi) {
            const Cell& a = runs[0].cells[qi];
            if (!a.ok()) continue;
            for (size_t i = 1; i < M; ++i) {
                const Cell& b = runs[i].cells[qi];
                if (b.ok() && (b.found != a.found || b.cost != a.cost)) ++mismatch;
            }
        }
        struct Series { std::vector<double> ms, pops, rel, rounds, cap, phases, states; };
        auto series = [&](const MethodRun& m, bool only_common) {
            Series s;
            for (size_t qi = 0; qi < n; ++qi) {
                const Cell& c = m.cells[qi];
                if (!c.ok() || (only_common && !common[qi])) continue;
                s.ms.push_back(c.ms);
                s.pops.push_back(double(c.pops));
                s.rel.push_back(double(c.rel));
                s.rounds.push_back(c.rounds);
                s.cap.push_back(c.final_cap / unit_div);
                s.phases.push_back(double(c.phases));
                if (m.opt.order == sr::OrderStrategy::kSubset) s.states.push_back(double(c.states));
            }
            return s;
        };
        auto status_counts = [&](const MethodRun& m) {
            std::map<std::string, uint32_t> cnt;
            for (const Cell& c : m.cells) cnt[c.status.rfind("error", 0) == 0 ? "error" : c.status]++;
            return cnt;
        };
        std::vector<double> prep_ms, len_km, time_s, orders;
        uint32_t prep_failed = 0, not_found = 0, solved_all = 0;
        for (size_t qi = 0; qi < n; ++qi) {
            if (!prepared[qi].ok()) { ++prep_failed; continue; }
            prep_ms.push_back(prep_ms_q[qi]);
            if (common[qi]) ++solved_all;
            for (const MethodRun& m : runs) {
                const Cell& c = m.cells[qi];
                if (!c.ok()) continue;
                if (!c.found) ++not_found;
                else { len_km.push_back(c.length_m / 1000.0); time_s.push_back(c.time_ds / 10.0); }
                orders.push_back(double(c.orders));
                break;
            }
        }

        // Zusammenfassung auf stdout
        std::printf("\nroutes: %zu queries from %s, stops \"%s\" (%s order), metric %s\n", n, rc.query_file.c_str(),
                    rc.seq.c_str(), order_mode, sr::metric_name(rc.metric));
        std::printf("  schedule %s, warm-up %u, repeat %u (below %.0f ms), timeout %.1f s (0 = none), geometry %s, pin %s, %.1f s total\n",
                    rc.interleaved ? "interleaved" : "passes", rc.warmup, rc.repeat, rc.repeat_below_ms, rc.timeout_s,
                    rc.geometry ? "on" : "off", pin_result.c_str(), total_s);
        std::printf("  prepare failed %u, not found %u, solved by all methods %u, cost mismatches against %s %u%s\n", prep_failed,
                    not_found, solved_all, runs[0].name.c_str(), mismatch, M > 1 ? "" : " (only one method run)");
        for (const MethodRun& m : runs) {
            std::string txt;
            for (const auto& [k, v] : status_counts(m)) txt += " " + k + " " + std::to_string(v);
            std::printf("  status %-24s%s\n", m.name.c_str(), txt.c_str());
        }
        auto line = [](const std::string& name, const std::vector<double>& v, int prec) {
            if (v.empty()) return;
            const Stat s = stats(v);
            std::printf("  %-34s n %4zu  mean %12.*f  sd %12.*f  median %12.*f  p95 %12.*f  max %12.*f\n", name.c_str(), v.size(),
                        prec, s.mean, prec, s.sd, prec, s.median, prec, s.p95, prec, s.max);
        };
        line("prepare_query [ms]", prep_ms, 3);
        for (const MethodRun& m : runs) {
            const Series s = series(m, false);
            line(m.name + " time [ms]", s.ms, 1);
            if (solved_all < s.ms.size()) line(m.name + " time [ms] (common)", series(m, true).ms, 1);
            line(m.name + " pops", s.pops, 0);
            line(m.name + " relaxed edges", s.rel, 0);
            line(m.name + " phases", s.phases, 1);
            line(m.name + " states", s.states, 0);
            if (m.opt.method == sr::Method::kIterative) {
                line(m.name + " rounds", s.rounds, 2);
                line(m.name + (is_time ? " final D' [s]" : " final D' [km]"), s.cap, 0);
            }
        }
        line("route time [s]", time_s, 1);
        line("route length [km]", len_km, 2);
        line("orders per query", orders, 1);
        std::printf("  workspace memory %.1f MB\n", mb(ws.memory_bytes()));

        // JSON-Zusammenfassung (--json)
        if (!rc.json_out.empty()) {
            uint64_t hot = 0, total_b = 0;
            for (const auto& it : d.memory_report()) {
                total_b += it.bytes;
                if (it.group == "graph (query hot path)") hot += it.bytes;
            }
            std::string prep_total;
            {
                const size_t pos = d.protocol.rfind("\ntotal ");
                if (pos != std::string::npos) prep_total = d.protocol.substr(pos + 1, d.protocol.find('\n', pos + 1) - pos - 1);
            }
            nlohmann::json j;
            j["label"] = rc.label;
            j["command_line"] = rc.cmdline;
            j["build"] = sr::build::summary();
            j["optimized"] = sr::build::optimized();
            j["machine"] = sr::sys::machine_summary();
            j["dataset"] = {{"file", rc.data_path}, {"nodes", d.node_count()}, {"edges", d.edge_count()}, {"pois", d.poi_count()},
                            {"load_s", rc.load_s}, {"memory_total_mb", mb(total_b)}, {"memory_hot_path_mb", mb(hot)},
                            {"preprocessing", prep_total}};
            if (rc.ch) j["ch"] = {{"file", rc.ch_path}, {"edges", rc.ch->edge_count()}, {"classes", rc.ch->class_name}};
            j["measurement"] = {{"schedule", rc.interleaved ? "interleaved" : "passes"}, {"warmup", rc.warmup},
                                {"repeat", rc.repeat}, {"repeat_below_ms", rc.repeat_below_ms}, {"timeout_s", rc.timeout_s},
                                {"skip_after_timeouts", rc.skip_after}, {"geometry", rc.geometry}, {"pin", pin_result},
                                {"total_s", total_s}};
            j["queries"] = {{"file", rc.query_file}, {"count", n}, {"sequence", rc.seq}, {"stop_sizes", stop_sizes},
                            {"order", order_mode}, {"rules", rc.rules}, {"prepare_failed", prep_failed},
                            {"not_found", not_found}, {"solved_by_all", solved_all}, {"cost_mismatches", mismatch}};
            j["orders_per_query"] = stat_json(orders);
            j["metric"] = sr::metric_name(rc.metric);
            if (is_time) j["d_start_s"] = rc.d_start_ds / 10.0;
            else j["d_start_km"] = rc.d_start_dm / 10000.0;
            j["workspace_mb"] = mb(ws.memory_bytes());
            j["prepare_ms"] = stat_json(prep_ms);
            for (const MethodRun& m : runs) {
                const Series s = series(m, false);
                const Series sc = series(m, true);
                nlohmann::json jm = {{"status", status_counts(m)}, {"time_ms", stat_json(s.ms)},
                                     {"time_ms_common", stat_json(sc.ms)}, {"pops", stat_json(s.pops)},
                                     {"pops_common", stat_json(sc.pops)}, {"relaxed", stat_json(s.rel)},
                                     {"phases", stat_json(s.phases)}};
                if (!s.states.empty()) jm["states"] = stat_json(s.states);
                if (m.opt.method == sr::Method::kIterative) {
                    jm["rounds"] = stat_json(s.rounds);
                    jm[std::string("final_cap_") + unit] = stat_json(s.cap);
                }
                j["methods"][m.name] = jm;
            }
            j["route_time_s"] = stat_json(time_s);
            j["route_length_km"] = stat_json(len_km);
            std::ofstream(rc.json_out) << j.dump(2) << "\n";
        }
    }

    // Anfragegenerator wie in der Vorlage: s zufälig, t zufällig unter Knoten mit Netzdistanz in [min_km, max_km]
    void generate_queries(const sr::Dataset& d, uint32_t n, double min_km, double max_km, uint64_t seed, const std::string& out_file) {
        const uint32_t N = d.node_count();
        std::mt19937_64 rng(seed);
        std::uniform_int_distribution<uint32_t> pick(0, N - 1);
        sr::Workspace ws;
        std::vector<uint64_t> len(N, 0);
        std::vector<uint32_t> cand;
        std::ofstream out(out_file);
        if (!out) throw std::runtime_error("cannot write " + out_file);
        out << "id,s_lat,s_lng,t_lat,t_lng,net_km,net_time_s\n";
        const uint64_t lo = uint64_t(min_km * 10000.0), hi = uint64_t(max_km * 10000.0);
        sr::sys::Timer t;
        uint32_t made = 0, attempts = 0;
        while (made < n) {
            ++attempts;
            const uint32_t s = pick(rng);
            // Voller Dijkstra nach Fahrzeit, Länge des Baumwegs mitführen
            const sr::MetricGraph& g = d.graph(sr::Metric::kTime);
            ws.prepare(N, 1);
            sr::IndexedHeap4& heap = ws.heap();
            ws.set(s, 0, sr::Workspace::kNoParent);
            len[s] = 0;
            heap.push_or_decrease(s, 0);
            while (!heap.empty()) {
                const auto [v, dv] = heap.pop();
                for (uint32_t e = d.head[v]; e < d.head[v + 1]; ++e) {
                    const sr::Edge ed = g.edges[e];
                    const uint32_t nd = dv + ed.weight;
                    if (nd < ws.dist(ed.target)) {
                        ws.set(ed.target, nd, v);
                        len[ed.target] = len[v] + d.seg_length[g.edge_geom[e] >> 1];
                        heap.push_or_decrease(ed.target, nd);
                    }
                }
            }
            // Kandidaten für t im Fenster
            cand.clear();
            for (uint32_t v = 0; v < N; ++v)
                if (ws.reached(v) && len[v] >= lo && len[v] <= hi) cand.push_back(v);
            if (cand.empty()) continue;
            const uint32_t tnode = cand[std::uniform_int_distribution<size_t>(0, cand.size() - 1)(rng)];
            char buf[256];
            std::snprintf(buf, sizeof(buf), "%u,%.7f,%.7f,%.7f,%.7f,%.4f,%.1f\n", made, d.node_coord[s].lat_deg(), d.node_coord[s].lon_deg(),
                          d.node_coord[tnode].lat_deg(), d.node_coord[tnode].lon_deg(), len[tnode] / 10000.0, ws.dist(tnode) / 10.0);
            out << buf;
            ++made;
            if (made % 25 == 0) std::fprintf(stderr, "[gen] %u/%u queries (%.0f s)\n", made, n, t.seconds());
        }
        std::printf("\ngenerated %u queries (%u start nodes drawn), window %.0f-%.0f km, seed %llu, %.1f s -> %s\n", made, attempts,
                    min_km, max_km, (unsigned long long)seed, t.seconds(), out_file.c_str());
    }

    // Anfragevorbereitung und Workspace-Reset messen (ohne Suche)
    void run_query_preparation(const sr::Dataset& d, const sr::SnapIndex& snap, const std::string& csv,
                               const std::string& seq) {
        std::ifstream in(csv);
        if (!in) throw std::runtime_error("cannot open query file " + csv);
        std::vector<std::string> filters;
        {
            std::stringstream ss(seq);
            std::string f;
            while (std::getline(ss, f, ';')) filters.push_back(f);
        }
        std::string line;
        std::getline(in, line);
        sr::Workspace ws;
        std::vector<double> prep_ms, ws_us, sdist, tdist;
        uint32_t n = 0, failed = 0, warnings = 0;
        while (std::getline(in, line)) {
            double id, slat, slng, tlat, tlng;
            if (std::sscanf(line.c_str(), "%lf,%lf,%lf,%lf,%lf", &id, &slat, &slng, &tlat, &tlng) != 5) continue;
            sr::QuerySpec q;
            q.start = sr::Coord{int32_t(std::llround(slat * 1e7)), int32_t(std::llround(slng * 1e7))};
            q.target = sr::Coord{int32_t(std::llround(tlat * 1e7)), int32_t(std::llround(tlng * 1e7))};
            for (size_t k = 0; k < filters.size(); ++k) q.stops.push_back({"s" + std::to_string(k), filters[k]});
            q.set_chain_rules();
            sr::sys::Timer t;
            const sr::PreparedQuery p = sr::prepare_query(d, snap, q);
            prep_ms.push_back(t.millis());
            t.reset();
            ws.prepare(d.node_count(), p.stop_count() + 1);
            for (uint32_t k = 0; k < p.stop_count(); ++k)
                for (uint32_t v : p.stop_nodes[k]) ws.mark(v, k);
            ws_us.push_back(t.millis() * 1000.0);
            ++n;
            if (!p.ok()) ++failed;
            warnings += uint32_t(p.warnings.size());
            sdist.push_back(p.start.dist_m);
            tdist.push_back(p.target.dist_m);
        }
        if (n == 0) throw std::runtime_error("no queries in " + csv);
        const Stat a = stats(prep_ms), b = stats(ws_us), c = stats(sdist), e = stats(tdist);
        std::printf("\nquery preparation: %u queries from %s, stops \"%s\" (fixed order)\n", n, csv.c_str(), seq.c_str());
        std::printf("  failed %u, warnings %u\n", failed, warnings);
        std::printf("  prepare_query [ms]              mean %.3f  median %.3f  p95 %.3f  max %.3f\n", a.mean, a.median, a.p95, a.max);
        std::printf("  workspace prepare + marks [us]  mean %.1f  median %.1f  p95 %.1f  max %.1f (first call allocates)\n",
                    b.mean, b.median, b.p95, b.max);
        std::printf("  snap distance start [m]  mean %.2f  median %.2f  max %.2f; target mean %.2f  max %.2f\n",
                    c.mean, c.median, c.max, e.mean, e.max);
        std::printf("  workspace memory %.1f MB (%u layers)\n", ws.memory_bytes() / 1048576.0, ws.layers());
    }

}  // namespace

int main(int argc, char* argv[]) {
    sr::print_run_header(stdout, "bench");

    std::string data;
    bool info = false, allow_unoptimized = false;
    std::vector<std::string> filters;   // darf mehrfach vorkommen
    std::vector<std::string> snaps;
    uint32_t snap_bench = 0;
    std::string queries_csv, seq = "amenity=atm;amenity=fuel;amenity=post_box;shop=supermarket";
    std::string route_methods, out_csv, ch_path;
    uint32_t d_start_s = 600, warmup = 5, generate = 0;
    double d_start_km = 10.0;
    sr::Metric metric = sr::Metric::kTime;
    bool free_order = false;
    std::string rules;
    std::string json_out, label, gen_out;
    double min_km = 40, max_km = 50;
    uint64_t gen_seed = 42;
    bool interleaved = false, geometry = false;
    uint32_t repeat = 1, skip_after = 0;
    double repeat_below_ms = 1000, timeout_s = 0;
    int pin_core = -1;
    std::string cmdline;
    for (int i = 0; i < argc; ++i) cmdline += (i ? " " : "") + std::string(argv[i]);

    // Kommandozeile
    for (int i = 1; i < argc; ++i) {
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
        const char* a = argv[i];
        const char* v = nullptr;
        if (!std::strcmp(a, "--data") && (v = next())) data = v;
        else if (!std::strcmp(a, "--info")) info = true;
        else if (!std::strcmp(a, "--filter") && (v = next())) filters.push_back(v);
        else if (!std::strcmp(a, "--snap") && (v = next())) snaps.push_back(v);
        else if (!std::strcmp(a, "--snap-bench") && (v = next())) snap_bench = uint32_t(std::stoul(v));
        else if (!std::strcmp(a, "--queries") && (v = next())) queries_csv = v;
        else if (!std::strcmp(a, "--seq") && (v = next())) seq = v;
        else if (!std::strcmp(a, "--route") && (v = next())) route_methods = v;
        else if (!std::strcmp(a, "--ch") && (v = next())) ch_path = v;
        else if (!std::strcmp(a, "--out") && (v = next())) out_csv = v;
        else if (!std::strcmp(a, "--d-start") && (v = next())) d_start_s = uint32_t(std::stoul(v));
        else if (!std::strcmp(a, "--d-start-km") && (v = next())) d_start_km = std::stod(v);
        else if (!std::strcmp(a, "--metric") && (v = next()) && (!std::strcmp(v, "time") || !std::strcmp(v, "distance")))
            metric = !std::strcmp(v, "time") ? sr::Metric::kTime : sr::Metric::kDistance;
        else if (!std::strcmp(a, "--order") && (v = next()) && (!std::strcmp(v, "fixed") || !std::strcmp(v, "free")))
            free_order = !std::strcmp(v, "free");
        else if (!std::strcmp(a, "--rules") && (v = next())) rules = v;
        else if (!std::strcmp(a, "--warmup") && (v = next())) warmup = uint32_t(std::stoul(v));
        else if (!std::strcmp(a, "--json") && (v = next())) json_out = v;
        else if (!std::strcmp(a, "--label") && (v = next())) label = v;
        else if (!std::strcmp(a, "--generate") && (v = next())) generate = uint32_t(std::stoul(v));
        else if (!std::strcmp(a, "--gen-out") && (v = next())) gen_out = v;
        else if (!std::strcmp(a, "--min-km") && (v = next())) min_km = std::stod(v);
        else if (!std::strcmp(a, "--max-km") && (v = next())) max_km = std::stod(v);
        else if (!std::strcmp(a, "--seed") && (v = next())) gen_seed = std::stoull(v);
        else if (!std::strcmp(a, "--schedule") && (v = next()) && (!std::strcmp(v, "passes") || !std::strcmp(v, "interleaved")))
            interleaved = !std::strcmp(v, "interleaved");
        else if (!std::strcmp(a, "--repeat") && (v = next())) repeat = uint32_t(std::stoul(v));
        else if (!std::strcmp(a, "--repeat-below") && (v = next())) repeat_below_ms = std::stod(v);
        else if (!std::strcmp(a, "--timeout") && (v = next())) timeout_s = std::stod(v);
        else if (!std::strcmp(a, "--skip-after-timeouts") && (v = next())) skip_after = uint32_t(std::stoul(v));
        else if (!std::strcmp(a, "--geometry")) geometry = true;
        else if (!std::strcmp(a, "--pin-core") && (v = next())) pin_core = std::stoi(v);
        else if (!std::strcmp(a, "--allow-unoptimized")) allow_unoptimized = true;
        else { usage(); return 1; }
    }
    // Schutz gegen Messungen im Debug-Build
    if (!sr::build::optimized() && !allow_unoptimized) {
        std::fprintf(stderr, "bench: refusing to measure in an unoptimized build (use --allow-unoptimized)\n");
        return 3;
    }
    if (data.empty()) { usage(); return 1; }

    try {
        // Laden
        sr::sys::Timer t;
        const sr::Dataset d = sr::Dataset::load(data);
        const double load_s = t.seconds();
        t.reset();
        sr::SnapIndex snap;
        snap.build(d);
        const double snap_s = t.seconds();
        std::printf("[bench] dataset: %s\n", data.c_str());
        std::printf("[bench] graph %u nodes, %llu edges, %u segments, %u POIs\n", d.node_count(),
                    (unsigned long long)d.edge_count(), d.segment_count(), d.poi_count());
        std::printf("[bench] load %.2f s (incl. derived arrays), snap index %.2f s (%llu pieces)\n",
                    load_s, snap_s, (unsigned long long)snap.piece_count());

        // --ch
        std::optional<sr::ContractionHierarchy> ch;
        if (!ch_path.empty()) {
            t.reset();
            ch = sr::ContractionHierarchy::load(ch_path, d);
            std::printf("[bench] ch: %s, %llu edges, %zu classes, metric %s, load %.2f s\n", ch_path.c_str(),
                        (unsigned long long)ch->edge_count(), ch->class_name.size(), sr::metric_name(ch->metric), t.seconds());
        }
        std::printf("[bench] process memory: %s\n", sr::sys::memory_summary().c_str());

        if (info) print_memory(d, snap);

        // --filter
        for (const std::string& text : filters) {
            const sr::ParsedFilter pf = sr::parse_tag_filter(d, text);
            std::printf("\nfilter \"%s\"\n", text.c_str());
            if (!pf.ok()) { std::printf("  syntax error: %s\n", pf.error.c_str()); continue; }
            for (const auto& u : pf.unknown) std::printf("  unknown in dataset: %s\n", u.c_str());
            std::vector<uint32_t> nodes;
            const int reps = 50;
            std::vector<double> ms;
            for (int r = 0; r < reps; ++r) {
                sr::sys::Timer tf;
                nodes = sr::evaluate_filter(d, pf.filter);
                ms.push_back(tf.millis());
            }
            const Stat s = stats(ms);
            std::printf("  nodes %llu, time median %.3f ms, mean %.3f ms, max %.3f ms (%d runs)\n",
                        (unsigned long long)nodes.size(), s.median, s.mean, s.max, reps);
        }

        // --snap
        for (const std::string& txt : snaps) {
            sr::Coord c;
            if (!parse_latlon(txt.c_str(), c)) { std::printf("\nsnap: cannot parse '%s'\n", txt.c_str()); continue; }
            std::printf("\nsnap %s\n", txt.c_str());
            print_snap(d, snap.snap(d, c));
        }

        // --snap-bench
        if (snap_bench > 0) {
            std::mt19937_64 rng(42);
            std::uniform_int_distribution<uint32_t> pick(0, d.node_count() - 1);
            // Zufällige Punkte bis 500 m neben Knoten
            std::uniform_real_distribution<double> off(-500.0, 500.0);
            std::vector<double> us, dist;
            uint64_t cells = 0, found = 0;
            for (uint32_t i = 0; i < snap_bench; ++i) {
                sr::Coord c = d.node_coord[pick(rng)];
                const double dlat = off(rng) / sr::kMetersPerDegLat;
                const double dlon = off(rng) / (sr::kMetersPerDegLat * std::cos(c.lat_deg() * 3.14159265358979323846 / 180.0));
                c.lat += int32_t(std::llround(dlat * 1e7));
                c.lon += int32_t(std::llround(dlon * 1e7));
                sr::sys::Timer ts;
                const sr::SnapPoint s = snap.snap(d, c, &cells);
                us.push_back(ts.millis() * 1000.0);
                if (s.found) { ++found; dist.push_back(s.dist_m); }
            }
            const Stat s = stats(us), sd = stats(dist);
            std::printf("\nsnap benchmark: %u random points (graph node + up to 500 m offset), seed 42\n", snap_bench);
            std::printf("  time [us]  mean %.1f  median %.1f  p95 %.1f  max %.1f\n", s.mean, s.median, s.p95, s.max);
            std::printf("  distance [m] mean %.1f  median %.1f  p95 %.1f  max %.1f; found %llu; cells per query %.1f\n",
                        sd.mean, sd.median, sd.p95, sd.max, (unsigned long long)found, double(cells) / snap_bench);
        }

        // --queries
        if (!queries_csv.empty() && route_methods.empty()) run_query_preparation(d, snap, queries_csv, seq);
        if (!queries_csv.empty() && !route_methods.empty()) {
            RunContext rc;
            rc.data_path = data;
            rc.query_file = queries_csv;
            rc.seq = seq;
            rc.methods = route_methods;
            rc.ch_path = ch_path;
            rc.ch = ch ? &*ch : nullptr;
            rc.out_csv = out_csv;
            rc.json_out = json_out;
            rc.label = label;
            rc.metric = metric;
            rc.free_order = free_order;
            rc.rules = rules;
            rc.d_start_ds = d_start_s * 10;   // s -> ds
            rc.d_start_dm = uint32_t(std::llround(d_start_km * 10000.0));
            rc.warmup = warmup;
            rc.load_s = load_s;
            rc.cmdline = cmdline;
            rc.interleaved = interleaved;
            rc.repeat = repeat;
            rc.repeat_below_ms = repeat_below_ms;
            rc.timeout_s = timeout_s;
            rc.skip_after = skip_after;
            rc.geometry = geometry;
            rc.pin_core = pin_core;
            run_routes(d, snap, rc);
        }

        // --generate
        if (generate > 0) {
            if (gen_out.empty()) throw std::runtime_error("--generate needs --gen-out");
            generate_queries(d, generate, min_km, max_km, gen_seed, gen_out);
        }
        std::printf("\n[bench] process memory at end: %s\n", sr::sys::memory_summary().c_str());
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "bench: error: %s\n", e.what());
        return 1;
    }
}
