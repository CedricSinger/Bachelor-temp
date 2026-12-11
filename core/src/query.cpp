#include "sr/query.hpp"

#include "sr/workspace.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace sr {

    // Kette s0 vor s1 vor s2 ...
    void QuerySpec::set_chain_rules() {
        rules.clear();
        for (size_t i = 0; i + 1 < stops.size(); ++i) rules.push_back({stops[i].id, stops[i + 1].id});
    }

    namespace {
        // Anteil frac von w, gerundet
        uint32_t part(double frac, uint32_t w) {
            return uint32_t(std::llround(std::clamp(frac, 0.0, 1.0) * double(w)));
        }
    }

    // Start und Ziel virtuell an Endknoten ihres Segments  anschließen
    VirtualEndpoints make_virtual_endpoints(const Dataset& d, const SnapPoint& s, const SnapPoint& t, Metric m) {
        VirtualEndpoints v;
        const bool s_ab = d.seg_passable(s.seg, false), s_ba = d.seg_passable(s.seg, true);
        const bool t_ab = d.seg_passable(t.seg, false), t_ba = d.seg_passable(t.seg, true);
        if (s_ab) v.start_seeds.push_back({s.node_b, part(1.0 - s.frac(m, false), d.seg_value(m, s.seg, false))});
        if (s_ba) v.start_seeds.push_back({s.node_a, part(s.frac(m, true), d.seg_value(m, s.seg, true))});
        if (t_ab) v.target_entries.push_back({t.node_a, part(t.frac(m, false), d.seg_value(m, t.seg, false))});
        if (t_ba) v.target_entries.push_back({t.node_b, part(1.0 - t.frac(m, true), d.seg_value(m, t.seg, true))});
        // Beide auf derselben Kante: direkter Weg wenn Richtung passt
        if (s.seg == t.seg) {
            if (s_ab && t.frac(m, false) >= s.frac(m, false)) {         // vorwärts
                v.direct = part(t.frac(m, false) - s.frac(m, false), d.seg_value(m, s.seg, false));
                v.direct_forward = true;
            }
            if (s_ba && s.frac(m, true) >= t.frac(m, true)) {           // rückwärts
                const uint32_t c = part(s.frac(m, true) - t.frac(m, true), d.seg_value(m, s.seg, true));
                if (!v.direct || c < *v.direct) { v.direct = c; v.direct_forward = false; }
            }
        }
        return v;
    }

    // Kahn-Sortierung: Rest -> Zyklus, mehrere freie Stopps -> nicht eindeutig
    RuleCheck check_rules(uint32_t m, const std::vector<std::pair<uint32_t, uint32_t>>& rules) {
        RuleCheck r;
        std::vector<std::vector<uint32_t>> succ(m);
        std::vector<uint32_t> indeg(m, 0);
        for (const auto& [a, b] : rules) {
            if (std::find(succ[a].begin(), succ[a].end(), b) != succ[a].end()) continue;   // doppelte Regel
            succ[a].push_back(b);
            ++indeg[b];
        }
        std::vector<uint32_t> ready;
        for (uint32_t k = 0; k < m; ++k)
            if (indeg[k] == 0) ready.push_back(k);
        bool unique = true;
        while (!ready.empty()) {
            if (ready.size() > 1) unique = false;
            const auto it = std::min_element(ready.begin(), ready.end());   // kleinste Id zuerst
            const uint32_t k = *it;
            ready.erase(it);
            r.order.push_back(k);
            for (uint32_t b : succ[k])
                if (--indeg[b] == 0) ready.push_back(b);
        }
        r.acyclic = r.order.size() == m;
        r.total_order = r.acyclic && unique;
        // Zyklus: Beteiligte behalten Eingangsgrad > 0
        if (!r.acyclic)
            for (uint32_t k = 0; k < m; ++k)
                if (indeg[k] > 0) r.in_cycle.push_back(k);
        return r;
    }

    // Fehler sammeln statt abbrechen
    PreparedQuery prepare_query(const Dataset& d, const SnapIndex& snap, const QuerySpec& q) {
        PreparedQuery p;
        p.metric = q.metric;
        const uint32_t m = uint32_t(q.stops.size());


        p.start = snap.snap(d, q.start);
        p.target = snap.snap(d, q.target);
        if (!p.start.found) p.errors.push_back("start: no road found");
        if (!p.target.found) p.errors.push_back("target: no road found");
        if (p.start.found && p.target.found) p.ends = make_virtual_endpoints(d, p.start, p.target, q.metric);


        // Stopps und Kategorien
        if (m > Workspace::kMaxStopsForMarks)       // 64-Bit-Maske
            p.errors.push_back("too many stops: " + std::to_string(m) + " (node marks support at most " +
                               std::to_string(Workspace::kMaxStopsForMarks) + ")");
        std::unordered_map<std::string, uint32_t> index;    // Id -> Index
        p.stop_nodes.resize(m);
        p.filters.resize(m);
        for (uint32_t k = 0; k < m; ++k) {
            const StopSpec& st = q.stops[k];
            if (st.id.empty()) { p.errors.push_back("stop " + std::to_string(k) + ": empty id"); continue; }
            if (!index.emplace(st.id, k).second) p.errors.push_back("stop '" + st.id + "': duplicate id");
            const ParsedFilter pf = parse_tag_filter(d, st.filter);
            if (!pf.ok()) { p.errors.push_back("stop '" + st.id + "': " + pf.error); continue; }
            for (const auto& u : pf.unknown) p.warnings.push_back("stop '" + st.id + "': '" + u + "' does not occur in the dataset");
            p.stop_nodes[k] = evaluate_filter(d, pf.filter);
            p.filters[k] = pf.filter;
            // Leere Kategorie = Fehler
            if (p.stop_nodes[k].empty())
                p.errors.push_back("stop '" + st.id + "': no matching facility for '" + st.filter + "'");
        }


        // Regeln: Ids in Indizes übersetzen
        std::vector<std::pair<uint32_t, uint32_t>> rules;
        for (const auto& [a, b] : q.rules) {
            const auto ia = index.find(a), ib = index.find(b);
            if (ia == index.end() || ib == index.end()) {
                p.errors.push_back("rule '" + a + "' before '" + b + "': unknown stop id");
                continue;
            }
            if (ia->second == ib->second) { p.errors.push_back("rule '" + a + "' before itself"); continue; }
            rules.push_back({ia->second, ib->second});
        }
        // Direkte Vorgänger je Stop
        p.preds.resize(m);
        for (const auto& [a, b] : rules)
            if (std::find(p.preds[b].begin(), p.preds[b].end(), a) == p.preds[b].end()) p.preds[b].push_back(a);
        const RuleCheck rc = check_rules(m, rules);
        if (!rc.acyclic) {
            std::string ids;
            for (uint32_t k : rc.in_cycle) ids += (ids.empty() ? "" : ", ") + q.stops[k].id;
            p.errors.push_back("rules contain a cycle (involved stops: " + ids + ")");
        }
        p.topo_order = rc.order;
        p.total_order = rc.total_order;
        return p;
    }

}  // namespace sr
