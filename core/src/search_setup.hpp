#pragma once
// Je Anfrage einmal vorbereitete Daten aller Suchen, Stopp-Mengen als Bitmasken (max. 64 Stopps)

#include "search_graph.hpp"

#include "sr/dataset.hpp"
#include "sr/query.hpp"
#include "sr/sequenced_route.hpp"
#include "sr/workspace.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace sr::detail {

    constexpr uint32_t kInf = Workspace::kInf;

    template <class G>
    struct SearchSetup {
        const Dataset& d;
        const G& g;
        Workspace& ws;
        const PreparedQuery& q;
        const SequencedOptions& opt;

        uint32_t m = 0;                     // Anzahl Stopps
        uint64_t all = 0;                   // Maske "alle Stopps erledigt"
        std::vector<uint64_t> pred_mask;    // Bit p: p muss vor k liegen
        std::vector<uint64_t> class_bit;    // CH: Klassenbit von Stopp k
        std::vector<uint64_t> stop_size;    // |C_k|
        std::vector<VirtualEndpoints::Link> start, target;     // Endknoten mit Teilkosten
        std::optional<uint32_t> direct;     // Start und Ziel auf derselben Straße
        uint32_t first_cap = kInf;          // D' der ersten Runde
        bool timed = false;                 // Zeitlimit aktiv
        std::chrono::steady_clock::time_point deadline{};

        // Markierungen der Stopps (und bei CH G↓ des Ziels) setzen
        SearchSetup(const Dataset& d_, const G& g_, Workspace& ws_, const PreparedQuery& q_, const SequencedOptions& opt_)
            : d(d_), g(g_), ws(ws_), q(q_), opt(opt_) {
            m = q.stop_count();
            all = m == 64 ? ~uint64_t(0) : (uint64_t(1) << m) - 1;
            pred_mask.assign(m, 0);
            class_bit.assign(m, 0);
            stop_size.assign(m, 0);
            for (uint32_t k = 0; k < m; ++k) {
                for (uint32_t p : q.preds[k]) pred_mask[k] |= uint64_t(1) << p;
                if constexpr (G::kCh) class_bit[k] = uint64_t(1) << opt.stop_class[k];
                stop_size[k] = q.stop_nodes[k].size();
            }
            for (const auto& s : q.ends.start_seeds) start.push_back({g.to_search(s.node), s.cost});
            for (const auto& t : q.ends.target_entries) target.push_back({g.to_search(t.node), t.cost});
            direct = m == 0 ? q.ends.direct : std::nullopt;
            const uint32_t d_start = q.metric == Metric::kTime ? opt.d_start_ds : opt.d_start_dm;
            first_cap = opt.method == Method::kNaive ? kInf : std::max<uint32_t>(1, d_start);
            if (opt.max_ms > 0) {
                timed = true;
                deadline = std::chrono::steady_clock::now() +
                           std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                               std::chrono::duration<double, std::milli>(opt.max_ms));
            }

            ws.begin_query(g.node_count());
            for (uint32_t k = 0; k < m; ++k)
                for (uint32_t v : q.stop_nodes[k]) ws.mark(g.to_search(v), k);
            g.mark_target_region(ws, target);
        }

        // Stopps die als nächste drankommen dürfen
        uint64_t available(uint64_t done) const {
            uint64_t r = 0;
            for (uint32_t k = 0; k < m; ++k)
                if (!(done >> k & 1) && !(pred_mask[k] & ~done)) r |= uint64_t(1) << k;
            return r;
        }
        // CH-Filter für Phase die stops sucht
        DownFilter down_for(uint64_t stops) const {
            DownFilter f;
            for (uint32_t k = 0; k < m; ++k)
                if (stops >> k & 1) f.class_mask |= class_bit[k];
            return f;
        }
        // Summe |C_k| über stops
        uint64_t hits_needed(uint64_t stops) const {
            uint64_t r = 0;
            for (uint32_t k = 0; k < m; ++k)
                if (stops >> k & 1) r += stop_size[k];
            return r;
        }
        // Zeitlimit prüfen
        void check_time() const {
            if (timed && std::chrono::steady_clock::now() > deadline)
                throw SearchTimeout("search time limit of " + std::to_string(opt.max_ms / 1000.0) + " s exceeded");
        }
        // Nächste Schranke (Überlauf -> keine)
        uint32_t next_cap(uint32_t cap) const { return cap > kInf / opt.factor ? kInf : cap * opt.factor; }
    };

    // Schranke aus D' und bester bisheriger Route (nur noch strikt besser)
    inline uint32_t bounded(uint32_t cap, uint32_t best_cost) {
        return best_cost == kInf ? cap : std::min(cap, best_cost - 1);
    }

    // Einstiege der Strategien
    template <class G> void run_layered(const SearchSetup<G>& s, Route& best, RouteStats& st);   // kEnumerate/kBound/kPrefix
    template <class G> void run_subset(const SearchSetup<G>& s, Route& best, RouteStats& st);    // kSubset

}  // namespace sr::detail
