// Strategie kSubset: eine Dijkstra-Suche über Zustände (erledigte Stopps S, Knoten v) -> 2^m Schichten statt m! Reihenfolgen

#include "search_setup.hpp"

#include <algorithm>
#include <bit>
#include <stdexcept>
#include <string>

namespace sr::detail {

    namespace {

        constexpr uint32_t kNone = SparseStates::kNone;
        constexpr uint32_t kTargetNode = 0xfffffffeu;      // Knotennummer des virtuellen Ziels
        constexpr uint32_t kMaxSubsetStops = 20;           // Grenze für Verwaltung je Schicht

        template <class G>
        class SubsetSearch {
        public:
            SubsetSearch(const SearchSetup<G>& s, Route& best, RouteStats& st)
                : s_(s), ws_(s.ws), sp_(s.ws.sparse()), heap_(s.ws.heap()), best_(best), st_(st) {
                layer_.assign(size_t(1) << s.m, Layer{});
            }

            void run();

        private:
            // Verwaltung je Schicht S
            struct Layer {
                uint64_t avail = 0;       // als nächste erlaubte Stopps
                uint64_t down_mask = 0;   // CH: Klassenbits dieser Stopps
                uint64_t remaining = 0;   // offene (Knoten, Stopp)-Paare
                uint32_t round = 0;       // Runde für remaining
                bool known = false;
            };
            Layer& layer(uint32_t set) {
                Layer& L = layer_[set];
                if (!L.known) {
                    L.avail = s_.available(set);
                    L.down_mask = s_.down_for(L.avail).class_mask;
                    L.known = true;
                }
                if (L.round != round_) {
                    L.remaining = s_.hits_needed(L.avail);
                    L.round = round_;
                }
                return L;
            }

            bool round(uint32_t cap);
            void take_route(uint32_t target);

            const SearchSetup<G>& s_;
            Workspace& ws_;
            SparseStates& sp_;
            IndexedHeap4& heap_;
            Route& best_;
            RouteStats& st_;
            std::vector<Layer> layer_;
            uint32_t round_ = 0;
            bool cut_ = false;
            uint32_t target_ = kNone;
            uint64_t pops_ = 0;
        };

        // Iterative Verdopplung
        template <class G>
        void SubsetSearch<G>::run() {
            uint32_t cap = s_.first_cap;
            while (true) {
                ++st_.rounds;
                ++st_.phases;
                const bool found = round(cap);
                st_.states = sp_.size();
                st_.final_cap = cap;
                st_.pops_last_round_per_phase = {pops_};
                if (found) { take_route(target_); return; }
                if (!cut_ || cap == kInf) return;   // keine Route
                cap = s_.next_cap(cap);
            }
        }

        // Eine Runde mit Schranke cap, true = Ziel gesettlet
        template <class G>
        bool SubsetSearch<G>::round(uint32_t cap) {
            ++round_;
            s_.check_time();
            cut_ = false;
            pops_ = 0;
            sp_.reset();
            const uint32_t all = uint32_t(s_.all);

            auto improve = [&](uint32_t set, uint32_t node, uint32_t nd, uint32_t parent, bool via_down) {
                const auto [i, added] = sp_.find_or_add(set, node);
                SparseStates::Entry& x = sp_[i];
                if (nd < x.dist) {
                    x.dist = nd;
                    x.parent = parent;
                    x.down = via_down;
                    if (added) heap_.reserve_ids(sp_.size());
                    heap_.push_or_decrease(i, nd);
                } else if constexpr (G::kCh) {
                    if (nd == x.dist && !via_down && x.down) {
                        x.parent = parent;
                        x.down = false;
                    }
                }
            };

            // Startzustände
            for (const auto& x : s_.start) {
                if (x.cost > cap) { cut_ = true; continue; }
                improve(0, x.node, x.cost, kNone, false);
            }
            // Ohne Stopps: direkter Weg als Kandidat
            if (s_.direct) {
                if (*s_.direct > cap) cut_ = true;
                else improve(all, kTargetNode, *s_.direct, kNone, false);
            }

            bool found = false;
            while (!heap_.empty()) {
                const auto [i, dk] = heap_.pop();
                if ((++pops_ & 4095) == 0) s_.check_time();
                const SparseStates::Entry e = sp_[i];         // Kopie (improve kann Speicher vergrößern)
                if (e.node == kTargetNode) { found = true; target_ = i; break; }
                DownFilter f;
                if (e.set != all) {
                    Layer& L = layer(e.set);
                    if (L.remaining == 0) continue;   // Schicht geschlossen
                    // Stopps erledigen: Übergang nach S + {k} mit Kosten 0
                    const uint64_t hit = ws_.marks(e.node) & L.avail;
                    if (hit) {
                        for (uint64_t h = hit; h; h &= h - 1) {
                            const uint32_t k = uint32_t(std::countr_zero(h));
                            improve(e.set | (1u << k), e.node, dk, i, false);
                        }
                        L.remaining -= uint64_t(std::popcount(hit));
                        if (L.remaining == 0) continue;
                    }
                    f.class_mask = L.down_mask;
                } else {
                    // Alle erledigt -> virtuelles Ziel
                    for (const auto& t : s_.target) {
                        if (t.node != e.node) continue;
                        const uint32_t nd = dk + t.cost;
                        if (nd > cap) { cut_ = true; continue; }
                        improve(all, kTargetNode, nd, i, false);
                    }
                    f.to_target = true;
                }
                const bool from_down = G::kCh && e.down;
                s_.g.for_each_arc(e.node, from_down, f, ws_, [&](uint32_t w, uint32_t weight, bool via_down) {
                    ++st_.relaxed;
                    const uint32_t nd = dk + weight;
                    if (nd > cap) { cut_ = true; return; }
                    improve(e.set, w, nd, i, via_down);
                });
            }
            st_.pops += pops_;
            st_.pushes += heap_.pushes();
            st_.decreases += heap_.decreases();
            heap_.clear();
            return found;
        }

        // Route aus Zustandskette (Wechsel von S = erledigter Stopp)
        template <class G>
        void SubsetSearch<G>::take_route(uint32_t target) {
            Route r;
            r.found = true;
            r.metric = s_.q.metric;
            r.cost = sp_[target].dist;
            std::vector<uint32_t> chain;
            for (uint32_t x = sp_[target].parent; x != kNone; x = sp_[x].parent) chain.push_back(x);
            std::reverse(chain.begin(), chain.end());
            std::vector<Step> steps;
            for (size_t i = 1; i < chain.size(); ++i) {
                const SparseStates::Entry& a = sp_[chain[i - 1]];
                const SparseStates::Entry& b = sp_[chain[i]];
                if (a.set != b.set) {
                    const uint32_t k = uint32_t(std::countr_zero(a.set ^ b.set));
                    steps.push_back({kNoEdge, s_.g.to_node(b.node), k});
                    r.order.push_back(k);
                } else {
                    s_.g.expand(a.node, b.node, b.dist - a.dist, steps);
                }
            }
            build_route(s_.d, s_.q, chain.empty() ? kNoNode : s_.g.to_node(sp_[chain.front()].node), steps,
                        s_.opt.with_geometry, r);
            best_ = std::move(r);
        }

    }  // namespace

    template <class G>
    void run_subset(const SearchSetup<G>& s, Route& best, RouteStats& st) {
        if (s.m > kMaxSubsetStops)
            throw std::invalid_argument("subset strategy supports at most " + std::to_string(kMaxSubsetStops) + " stops");
        SubsetSearch<G> search(s, best, st);
        search.run();
    }

    template void run_subset<PlainGraph>(const SearchSetup<PlainGraph>&, Route&, RouteStats&);
    template void run_subset<ChGraph>(const SearchSetup<ChGraph>&, Route&, RouteStats&);

}  // namespace sr::detail
