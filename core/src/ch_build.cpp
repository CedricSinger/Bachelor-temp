// Aufbau der Contraction Hierarchy (Geisberger et al. 2008, Priorität aus Kantendifferenz, gelöschten Nachbarn und Suchraum)
// Zeugensuche mit Hop-Grenze, fehlender Zeuge -> höchstens überflüssige Abkürzung

#include "sr/ch.hpp"

#include "sr/indexed_heap.hpp"
#include "sr/system_info.hpp"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <queue>
#include <stdexcept>
#include <string>

namespace sr {

    namespace {

        constexpr uint32_t kInf = 0xffffffffu;

        constexpr uint32_t kMaxSettled = 2000;      // je Zeugensuche

        // Kante des Restgraphen (mid = kNoNode -> Originalkante)
        struct Arc { uint32_t to, w, mid; };
        // Vorgemerkte Abkürzung
        struct Shortcut { uint32_t from, to, w; };

        // Restgraph als Adjazenzlisten in beide Richtungen
        class Contractor {
        public:
            Contractor(const Dataset& d, Metric m) : n_(d.node_count()), out_(n_), in_(n_) {
                const auto& edges = d.graph(m).edges;
                for (uint32_t u = 0; u < n_; ++u)
                    for (uint32_t e = d.head[u]; e < d.head[u + 1]; ++e)
                        if (edges[e].target != u) add_or_update(u, edges[e].target, edges[e].weight, kNoNode);
                dist_.assign(n_, kInf);
                hops_.assign(n_, 0);
                stamp_.assign(n_, 0);
                tstamp_.assign(n_, 0);
                heap_.reserve_ids(n_);
            }

            // Knoten mit kleinster Priorität kontrahieren (pq_ ohne Decrease-Key, veraltete Einträge über prio_ erkennen)
            void run(ContractionHierarchy& ch, ChBuildStats& st, bool progress) {
                sys::Timer t;
                contracted_.assign(n_, 0);
                deleted_.assign(n_, 0);
                prio_.assign(n_, 0);
                rank_.assign(n_, kNoNode);
                remaining_ = n_;
                reevaluate_all();
                std::vector<Shortcut> sc;
                uint32_t next_rank = 0;
                while (remaining_ > 0) {
                    const auto [p, v] = pq_.top();
                    pq_.pop();
                    if (contracted_[v] || p != prio_[v]) continue;
                    // Lazy update
                    prio_[v] = priority(v, sc);
                    drop_stale();
                    if (!pq_.empty() && prio_[v] > pq_.top().first) { pq_.push({prio_[v], v}); continue; }
                    contract(v, sc, next_rank++);
                    switch_hop_limit(progress, t);
                }
                st.shortcuts = shortcuts_;
                st.removed_edges = removed_;
                st.witness_settled = settled_total_;
                st.order_s = t.seconds();
                assemble(ch);
            }

        private:


            // Restgraph

            static Arc* find(std::vector<Arc>& list, uint32_t to) {
                for (Arc& a : list) if (a.to == to) return &a;
                return nullptr;
            }
            static void erase(std::vector<Arc>& list, uint32_t to) {
                for (size_t i = 0; i < list.size(); ++i)
                    if (list[i].to == to) { list[i] = list.back(); list.pop_back(); return; }
            }
            // Kante einfügen oder ersetzen falls kürzer
            bool add_or_update(uint32_t u, uint32_t x, uint32_t w, uint32_t mid) {
                if (Arc* a = find(out_[u], x)) {
                    if (w < a->w) { a->w = w; a->mid = mid; Arc* b = find(in_[x], u); b->w = w; b->mid = mid; }
                    return false;
                }
                out_[u].push_back({x, w, mid});
                in_[x].push_back({u, w, mid});
                ++arcs_;
                return true;
            }


            // Zeugensuche

            // Dijkstra von u ohne skip, höchstens hop_ Kanten
            void begin_search() {
                if (++cur_ == 0) { std::fill(stamp_.begin(), stamp_.end(), 0); std::fill(tstamp_.begin(), tstamp_.end(), 0); cur_ = 1; }
                targets_ = 0;
            }
            void add_target(uint32_t x) { if (tstamp_[x] != cur_) { tstamp_[x] = cur_; ++targets_; } }
            uint32_t dist(uint32_t x) const { return stamp_[x] == cur_ ? dist_[x] : kInf; }
            uint32_t search(uint32_t u, uint32_t skip, uint32_t maxd) {
                uint32_t settled = 0, left = targets_;
                stamp_[u] = cur_; dist_[u] = 0; hops_[u] = 0;
                heap_.push_or_decrease(u, 0);
                while (!heap_.empty() && left > 0 && settled < kMaxSettled) {
                    const auto [y, dy] = heap_.pop();
                    if (dy > maxd) break;
                    ++settled;
                    if (tstamp_[y] == cur_) --left;
                    if (hops_[y] >= hop_) continue;
                    for (const Arc& a : out_[y]) {
                        if (a.to == skip) continue;
                        const uint32_t nd = dy + a.w;
                        if (nd > maxd || nd >= dist(a.to)) continue;
                        stamp_[a.to] = cur_; dist_[a.to] = nd; hops_[a.to] = uint8_t(hops_[y] + 1);
                        heap_.push_or_decrease(a.to, nd);
                    }
                }
                heap_.clear();
                settled_total_ += settled;
                return settled;
            }

            // Nötige Abkürzungen für Kontraktion von v, Rückgabe = Priorität
            int64_t priority(uint32_t v, std::vector<Shortcut>& sc) {
                sc.clear();
                uint64_t settled = 0;
                for (const Arc& in : in_[v]) {
                    const uint32_t u = in.to;
                    begin_search();
                    uint32_t maxd = 0;
                    for (const Arc& o : out_[v]) {
                        if (o.to == u) continue;
                        add_target(o.to);
                        maxd = std::max(maxd, in.w + o.w);
                    }
                    if (targets_ == 0) continue;
                    settled += search(u, v, maxd);
                    for (const Arc& o : out_[v])
                        if (o.to != u && dist(o.to) > in.w + o.w) sc.push_back({u, o.to, in.w + o.w});
                }
                const int64_t e = int64_t(sc.size()) - int64_t(in_[v].size() + out_[v].size());
                return 190 * e + 120 * int64_t(deleted_[v]) + int64_t(settled);
            }

            void drop_stale() {
                while (!pq_.empty() && (contracted_[pq_.top().second] || pq_.top().first != prio_[pq_.top().second])) pq_.pop();
            }

            // Alle verbleibenden Knoten neu  bewerten
            void reevaluate_all() {
                std::vector<Shortcut> sc;
                pq_ = {};
                for (uint32_t v = 0; v < n_; ++v) {
                    if (contracted_[v]) continue;
                    prio_[v] = priority(v, sc);
                    pq_.push({prio_[v], v});
                }
            }

            // v kontrahieren: Kanten zu Auf-/Abwärtskanten, aus Restgraph löschen, Abkürzungen einfügen, Nachbarn neu bewerten
            void contract(uint32_t v, const std::vector<Shortcut>& sc, uint32_t r) {
                rank_[v] = r;
                contracted_[v] = 1;
                --remaining_;
                up_head_.push_back(uint32_t(up_.size()));
                std::vector<uint32_t>& nb = nb_;
                nb.clear();
                for (const Arc& a : out_[v]) { up_.push_back(a); erase(in_[a.to], v); nb.push_back(a.to); }
                for (const Arc& a : in_[v]) { down_.push_back({a.to, v, a.w, a.mid}); erase(out_[a.to], v); nb.push_back(a.to); }
                arcs_ -= out_[v].size() + in_[v].size();
                std::vector<Arc>().swap(out_[v]);
                std::vector<Arc>().swap(in_[v]);
                for (const Shortcut& s : sc) {
                    add_or_update(s.from, s.to, s.w, v);
                    ++shortcuts_;
                }
                std::sort(nb.begin(), nb.end());
                nb.erase(std::unique(nb.begin(), nb.end()), nb.end());
                std::vector<Shortcut> tmp;
                for (uint32_t x : nb) {
                    ++deleted_[x];
                    prio_[x] = priority(x, tmp);
                    pq_.push({prio_[x], x});
                }
            }

            // Hop-Grenze anheben sobald Restgraph dicht genug
            void switch_hop_limit(bool progress, const sys::Timer& t) {
                if (remaining_ == 0) return;
                const double deg = double(arcs_) / remaining_;
                const uint32_t old = hop_;
                if (hop_ == 1 && deg > 3.3) hop_ = 2;
                else if (hop_ == 2 && deg > 10) hop_ = 3;
                else if (hop_ == 3 && deg > 10) hop_ = 5;
                if (hop_ == old) return;
                if (hop_ == 3) remove_non_shortest();
                if (progress)
                    std::fprintf(stderr, "[build_ch] %.1f s: hop limit %u -> %u at %u remaining nodes (degree %.1f)\n",
                                 t.seconds(), old, hop_, remaining_, deg);
                reevaluate_all();
            }

            // Kanten entfernen für die es kürzeren Weg gibt
            void remove_non_shortest() {
                for (uint32_t u = 0; u < n_; ++u) {
                    if (contracted_[u] || out_[u].empty()) continue;
                    begin_search();
                    uint32_t maxd = 0;
                    for (const Arc& a : out_[u]) { add_target(a.to); maxd = std::max(maxd, a.w); }
                    search(u, kNoNode, maxd);
                    for (size_t i = 0; i < out_[u].size();) {
                        const Arc a = out_[u][i];
                        if (dist(a.to) < a.w) { erase(in_[a.to], u); out_[u][i] = out_[u].back(); out_[u].pop_back(); --arcs_; ++removed_; }
                        else ++i;
                    }
                }
            }

            // Ergebnis in Rang-Nummern als CSR
            void assemble(ContractionHierarchy& ch) {
                ch.rank = rank_;
                up_head_.push_back(uint32_t(up_.size()));
                ch.up_head = std::move(up_head_);
                ch.up.resize(up_.size());
                ch.up_mid.resize(up_.size());
                for (size_t e = 0; e < up_.size(); ++e) {
                    ch.up[e] = Edge{rank_[up_[e].to], up_[e].w};
                    ch.up_mid[e] = up_[e].mid == kNoNode ? kNoNode : rank_[up_[e].mid];
                }
                std::vector<Arc>().swap(up_);
                ch.down_head.assign(n_ + 1, 0);
                for (const auto& e : down_) ++ch.down_head[rank_[e.from] + 1];
                for (uint32_t r = 0; r < n_; ++r) ch.down_head[r + 1] += ch.down_head[r];
                std::vector<uint32_t> fill(ch.down_head.begin(), ch.down_head.end() - 1);
                ch.down.resize(down_.size());
                ch.down_mid.resize(down_.size());
                for (const auto& e : down_) {
                    const uint32_t i = fill[rank_[e.from]]++;
                    ch.down[i] = Edge{rank_[e.to], e.w};
                    ch.down_mid[i] = e.mid == kNoNode ? kNoNode : rank_[e.mid];
                }
                std::vector<DownArc>().swap(down_);
            }

            struct DownArc { uint32_t from, to, w, mid; };

            uint32_t n_;
            std::vector<std::vector<Arc>> out_, in_;
            uint64_t arcs_ = 0;
            uint32_t remaining_ = 0, hop_ = 1;
            std::vector<uint8_t> contracted_;
            std::vector<uint32_t> deleted_, rank_;
            std::vector<int64_t> prio_;
            std::priority_queue<std::pair<int64_t, uint32_t>, std::vector<std::pair<int64_t, uint32_t>>, std::greater<>> pq_;
            // Zeugensuche
            std::vector<uint32_t> dist_, stamp_, tstamp_;
            std::vector<uint8_t> hops_;
            uint32_t cur_ = 0, targets_ = 0;
            IndexedHeap4 heap_;
            std::vector<uint32_t> nb_;
            // Ergebnis (Graphknoten-Nummern bis assemble)
            std::vector<uint32_t> up_head_;
            std::vector<Arc> up_;
            std::vector<DownArc> down_;
            uint64_t shortcuts_ = 0, removed_ = 0, settled_total_ = 0;
        };

    }  // namespace

    ContractionHierarchy build_ch(const Dataset& d, Metric m, const std::vector<std::vector<uint32_t>>& class_nodes,
                                  ChBuildStats& stats, bool progress) {
        if (class_nodes.size() > 64) throw std::invalid_argument("build_ch: more than 64 classes");
        ContractionHierarchy ch;
        ch.metric = m;
        {
            Contractor c(d, m);
            c.run(ch, stats, progress);
        }
        const uint32_t n = ch.node_count();
        // Klassenbits: v in G↓_C wenn v zu C gehört oder Abwärtskante zu Knoten in G↓_C hat (aufsteigender Rang reicht)
        ch.node_class.assign(n, 0);
        for (size_t c = 0; c < class_nodes.size(); ++c)
            for (uint32_t v : class_nodes[c]) ch.node_class[ch.rank[v]] |= uint64_t(1) << c;
        std::vector<uint64_t> mask(ch.node_class);
        for (uint32_t r = 0; r < n; ++r)
            for (uint32_t e = ch.down_head[r]; e < ch.down_head[r + 1]; ++e) mask[r] |= mask[ch.down[e].target];
        ch.down_mask.resize(ch.down.size());
        for (size_t e = 0; e < ch.down.size(); ++e) ch.down_mask[e] = mask[ch.down[e].target];
        ch.meta = std::string("format=sr-ch-1\nmetric=") + metric_name(m) + "\ndataset_nodes=" + std::to_string(d.node_count()) +
                  "\ndataset_edges=" + std::to_string(d.edge_count()) + "\n";
        ch.build_derived();
        return ch;
    }

}  // namespace sr
