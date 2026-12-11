// Suche über Schichten mit iterativer Verdopplung von D' und Strategien kEnumerate, kBound, kPrefix

#include "search_setup.hpp"

#include <algorithm>
#include <bit>
#include <utility>

namespace sr::detail {

    namespace {

        constexpr uint32_t kNoParent = Workspace::kNoParent;

        // Alle regelkonformen Reihenfolgen lexikographisch aufzählen (fn = false -> Abbruch)
        template <class G, class Fn>
        void for_each_order(const SearchSetup<G>& s, Fn&& fn) {
            std::vector<uint32_t> order;
            order.reserve(s.m);
            bool go_on = true;
            auto place = [&](auto&& self, uint64_t done) -> void {
                if (order.size() == s.m) { go_on = fn(static_cast<const std::vector<uint32_t>&>(order)); return; }
                const uint64_t avail = s.available(done);
                for (uint32_t k = 0; k < s.m && go_on; ++k) {
                    if (!(avail >> k & 1)) continue;
                    order.push_back(k);
                    self(self, done | (uint64_t(1) << k));
                    order.pop_back();
                }
            };
            place(place, 0);
        }

        template <class G>
        class LayerSearch {
        public:
            LayerSearch(const SearchSetup<G>& s, Route& best, RouteStats& st)
                : s_(s), ws_(s.ws), heap_(s.ws.heap()), best_(best), st_(st) {
                seeds_.resize(s.m + 1);
                hits_.resize(s.m + 1);
                path_pops_.assign(s.m + 1, 0);
            }

            void enumerate(bool bound);
            void prefix();

        private:
            struct Seed { uint32_t node, dist, parent; };                   // Startwert einer Phase
            struct Hit { uint32_t node, dist, state; uint64_t stops; };     // gesettleter gesuchter Knoten
            struct PhaseResult {
                bool found = false;   // letzte Phase: virtuelles Ziel gesettlet
                bool cut = false;     // mind. ein Zustand wegen Schranke verworfen
                uint64_t pops = 0;
            };
            struct RoundResult { bool found = false, cut = false; };

            PhaseResult phase(uint32_t j, const std::vector<Seed>& seeds, uint64_t collect, const DownFilter& f, uint32_t cap,
                              std::vector<Hit>& hits);
            RoundResult round_fixed(const std::vector<uint32_t>& order, uint32_t cap);
            void descend(uint32_t j, uint64_t done);
            void take_route(const std::vector<uint32_t>& order, uint32_t cap);
            void start_seeds() {
                seeds_[0].clear();
                for (const auto& x : s_.start) seeds_[0].push_back({x.node, x.cost, kNoParent});
            }
            uint32_t best_cost() const { return best_.found ? best_.cost : kInf; }
            bool cannot_improve() const { return best_.found && best_.cost == 0; }
            void finish();

            const SearchSetup<G>& s_;
            Workspace& ws_;
            IndexedHeap4& heap_;
            Route& best_;
            RouteStats& st_;
            // Startwerte und Treffer je Schicht
            std::vector<std::vector<Seed>> seeds_;
            std::vector<std::vector<Hit>> hits_;
            std::vector<uint64_t> path_pops_;   // Pops je Phase auf aktuellem Pfad
            std::vector<uint64_t> best_pops_;
            uint32_t best_cap_ = 0;             // Schranke der besten Route
            uint32_t last_cap_ = 0;             // zuletzt benutzte Schranke
            // nur kPrefix
            std::vector<uint32_t> order_;
            uint32_t round_cap_ = kInf;
            bool round_cut_ = false;
        };



        // Mehrquellen-Dijkstra in Schicht j

        // collect = gesuchte Stopps (0 = Ziel), cap = Schranke, hits = gesettlete gesuchte Knoten
        template <class G>
        typename LayerSearch<G>::PhaseResult LayerSearch<G>::phase(uint32_t j, const std::vector<Seed>& seeds, uint64_t collect,
                                                                   const DownFilter& f, uint32_t cap, std::vector<Hit>& hits) {
            PhaseResult pr;
            ++st_.phases;
            s_.check_time();
            ws_.begin_layer(j);     // Schichten davor bleiben
            hits.clear();
            const bool final_phase = collect == 0;
            const uint32_t base = ws_.state(j, 0);
            const uint32_t target = ws_.target_state();
            // Phase fertig wenn alle gesuchen Knoten gesettlet
            const uint64_t need = final_phase ? 0 : s_.hits_needed(collect);
            uint64_t got = 0;

            // Nur echte Verbesserungen (CH: Aufwärtsweg gewinnt bei Gleichstand)
            auto improve = [&](uint32_t ns, uint32_t nd, uint32_t parent, bool via_down) {
                const uint32_t old = ws_.dist(ns);
                if (nd < old) {
                    ws_.set(ns, nd, parent);
                    if constexpr (G::kCh) ws_.set_down(ns, via_down);
                    heap_.push_or_decrease(ns, nd);
                } else if constexpr (G::kCh) {
                    if (nd == old && !via_down && ws_.down(ns)) {
                        ws_.set(ns, nd, parent);
                        ws_.set_down(ns, false);
                    }
                }
            };

            // Startwerte eintragen
            for (const Seed& sd : seeds) {
                if (sd.dist > cap) { pr.cut = true; continue; }
                improve(base + sd.node, sd.dist, sd.parent, false);
            }
            // Ohne Stopps: direkter Weg als Kandidat
            if (final_phase && s_.direct) {
                if (*s_.direct > cap) pr.cut = true;
                else improve(target, *s_.direct, kNoParent, false);
            }

            while (!heap_.empty()) {
                const auto [x, dk] = heap_.pop();
                if ((++pr.pops & 4095) == 0) s_.check_time();
                if (x == target) { pr.found = true; break; }   // Ziel gesettlet
                const uint32_t v = x - base;
                if (!final_phase) {
                    // Gesuchter Knoten -> Startwert für nächste Phase
                    const uint64_t hit = ws_.marks(v) & collect;
                    if (hit) {
                        hits.push_back({v, dk, x, hit});
                        got += uint64_t(std::popcount(hit));
                        if (got == need) break;
                    }
                } else {
                    // Letzte Phase: Endknoten der Zielstraße -> virtuelles Ziel
                    for (const auto& e : s_.target) {
                        if (e.node != v) continue;
                        const uint32_t nd = dk + e.cost;
                        if (nd > cap) { pr.cut = true; continue; }
                        improve(target, nd, x, false);
                    }
                }
                const bool from_down = G::kCh && ws_.down(x);
                s_.g.for_each_arc(v, from_down, f, ws_, [&](uint32_t w, uint32_t weight, bool via_down) {
                    ++st_.relaxed;
                    const uint32_t nd = dk + weight;
                    if (nd > cap) { pr.cut = true; return; }
                    improve(base + w, nd, x, via_down);
                });
            }
            st_.pops += pr.pops;
            st_.pushes += heap_.pushes();
            st_.decreases += heap_.decreases();
            heap_.clear();
            return pr;
        }



        // Eine Runde für feste Reihenfolge
        template <class G>
        typename LayerSearch<G>::RoundResult LayerSearch<G>::round_fixed(const std::vector<uint32_t>& order, uint32_t cap) {
            RoundResult rr;
            start_seeds();
            for (uint32_t j = 0; j <= s_.m; ++j) {
                const bool final_phase = j == s_.m;
                const uint64_t collect = final_phase ? 0 : uint64_t(1) << order[j];
                const DownFilter f = final_phase ? DownFilter{0, true} : s_.down_for(collect);
                const PhaseResult pr = phase(j, seeds_[j], collect, f, cap, hits_[j]);
                path_pops_[j] = pr.pops;
                rr.cut |= pr.cut;
                if (pr.found) { rr.found = true; return rr; }
                if (final_phase) return rr;
                seeds_[j + 1].clear();
                for (const Hit& h : hits_[j]) seeds_[j + 1].push_back({h.node, h.dist, h.state});
                if (seeds_[j + 1].empty()) return rr;   // nächste Kategorie nicht erreichbar
            }
            return rr;
        }



        // kEnumerate und kBound (zusätzlich Schranke B - 1)
        template <class G>
        void LayerSearch<G>::enumerate(bool bound) {
            for_each_order(s_, [&](const std::vector<uint32_t>& order) {
                if (bound && cannot_improve()) return false;
                ++st_.orders;
                uint32_t cap = s_.first_cap;
                while (true) {
                    const uint32_t c = bound ? bounded(cap, best_cost()) : cap;
                    ++st_.rounds;
                    last_cap_ = c;
                    const RoundResult rr = round_fixed(order, c);
                    if (rr.found) {
                        // Nur strikte Verbesserung übernehmen
                        const uint32_t cost = ws_.dist(ws_.target_state());
                        if (!best_.found || cost < best_.cost) take_route(order, c);
                        break;
                    }
                    if (!rr.cut || c == kInf) break;                            // keine Route
                    if (bound && best_.found && c >= best_.cost - 1) break;     // nicht besser möglich
                    cap = s_.next_cap(cap);
                }
                return true;
            });
            finish();
        }



        // kPrefix: Baum der Reihenfolgen mit Branch-and-Bound (gemeinsamer Anfang nur einmal gerechnet)
        template <class G>
        void LayerSearch<G>::prefix() {
            uint32_t cap = s_.first_cap;
            while (true) {
                ++st_.rounds;
                round_cap_ = cap;
                round_cut_ = false;
                last_cap_ = cap;
                start_seeds();
                order_.clear();
                descend(0, 0);
                if (best_.found) break;                     // optimal
                if (!round_cut_ || cap == kInf) break;      // keine Route
                cap = s_.next_cap(cap);
            }
            finish();
        }

        // Baumknoten: Phase in Schicht j, dann Kinder
        template <class G>
        void LayerSearch<G>::descend(uint32_t j, uint64_t done) {
            if (cannot_improve()) return;
            const uint32_t c = bounded(round_cap_, best_cost());
            if (done == s_.all) {
                // Blatt: letzte Phase zum Ziel
                ++st_.orders;
                const PhaseResult pr = phase(j, seeds_[j], 0, DownFilter{0, true}, c, hits_[j]);
                path_pops_[j] = pr.pops;
                round_cut_ |= pr.cut;
                if (pr.found) take_route(order_, c);
                return;
            }
            const uint64_t avail = s_.available(done);
            const PhaseResult pr = phase(j, seeds_[j], avail, s_.down_for(avail), c, hits_[j]);
            path_pops_[j] = pr.pops;
            round_cut_ |= pr.cut;
            for (uint32_t k = 0; k < s_.m; ++k) {
                const uint64_t bit = uint64_t(1) << k;
                if (!(avail & bit)) continue;
                // Startwerte von Kind k = Treffer zu Stopp k
                seeds_[j + 1].clear();
                for (const Hit& h : hits_[j])
                    if (h.stops & bit) seeds_[j + 1].push_back({h.node, h.dist, h.state});
                if (seeds_[j + 1].empty()) continue;   // Zweig abgeschnitten
                order_.push_back(k);
                descend(j + 1, done | bit);
                order_.pop_back();
            }
        }



        // Route ablesen
        template <class G>
        void LayerSearch<G>::take_route(const std::vector<uint32_t>& order, uint32_t cap) {
            Route r;
            r.found = true;
            r.metric = s_.q.metric;
            r.cost = ws_.dist_any(ws_.target_state());
            r.order = order;
            std::vector<uint32_t> chain;
            for (uint32_t x = ws_.parent_any(ws_.target_state()); x != kNoParent; x = ws_.parent_any(x)) chain.push_back(x);
            std::reverse(chain.begin(), chain.end());
            std::vector<Step> steps;
            for (size_t i = 1; i < chain.size(); ++i) {
                const uint32_t a = chain[i - 1], b = chain[i];
                if (ws_.layer_of(a) != ws_.layer_of(b))
                    steps.push_back({kNoEdge, s_.g.to_node(ws_.node_of(b)), order[ws_.layer_of(a)]});
                else
                    s_.g.expand(ws_.node_of(a), ws_.node_of(b), ws_.dist_any(b) - ws_.dist_any(a), steps);
            }
            build_route(s_.d, s_.q, chain.empty() ? kNoNode : s_.g.to_node(ws_.node_of(chain.front())), steps,
                        s_.opt.with_geometry, r);
            best_ = std::move(r);
            best_pops_ = path_pops_;
            best_cap_ = cap;
        }

        // Zähler der gewählten Route
        template <class G>
        void LayerSearch<G>::finish() {
            st_.final_cap = best_.found ? best_cap_ : last_cap_;
            st_.pops_last_round_per_phase = best_pops_;
        }

    }  // namespace

    template <class G>
    void run_layered(const SearchSetup<G>& s, Route& best, RouteStats& st) {
        s.ws.prepare_layers(s.m + 1);
        LayerSearch<G> search(s, best, st);
        if (s.opt.order == OrderStrategy::kPrefix) search.prefix();
        else search.enumerate(s.opt.order == OrderStrategy::kBound);
    }

    template void run_layered<PlainGraph>(const SearchSetup<PlainGraph>&, Route&, RouteStats&);
    template void run_layered<ChGraph>(const SearchSetup<ChGraph>&, Route&, RouteStats&);

}  // namespace sr::detail
