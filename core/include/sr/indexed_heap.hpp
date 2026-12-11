#pragma once
// Indexierter 4-ärer Min-Heap mit Decrease-Key (jeder Zustand höchstens einmal enthalten -> Pops = gesettlete Zustände)

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace sr {

    class IndexedHeap4 {
    public:
        static constexpr uint32_t kNotInHeap = 0xffffffffu;

        // Größe des Id-Raums
        void reserve_ids(size_t n) { if (pos_.size() < n) pos_.resize(n, kNotInHeap); }

        bool empty() const { return h_.empty(); }
        size_t size() const { return h_.size(); }
        bool contains(uint32_t id) const { return pos_[id] != kNotInHeap; }
        uint32_t top_key() const { return h_[0].key; }
        uint32_t top_id() const { return h_[0].id; }

        // Einfügen bzw. Schlüssel senken
        void push_or_decrease(uint32_t id, uint32_t key) {
            uint32_t i = pos_[id];
            if (i == kNotInHeap) {
                i = uint32_t(h_.size());
                h_.push_back({key, id});
                ++pushes_;
            } else {
                h_[i].key = key;
                ++decreases_;
            }
            sift_up(i);
        }

        // Minimum entfernen
        std::pair<uint32_t, uint32_t> pop() {
            const Item top = h_[0];
            pos_[top.id] = kNotInHeap;
            const Item last = h_.back();
            h_.pop_back();
            if (!h_.empty()) {
                h_[0] = last;
                pos_[last.id] = 0;
                sift_down(0);
            }
            return {top.id, top.key};
        }

        // Leeren, Kapazität bleibt
        void clear() {
            for (const Item& it : h_) pos_[it.id] = kNotInHeap;
            h_.clear();
            pushes_ = decreases_ = 0;
        }

        // Zähler seit clear()
        uint64_t pushes() const { return pushes_; }
        uint64_t decreases() const { return decreases_; }
        uint64_t memory_bytes() const { return pos_.capacity() * 4 + h_.capacity() * sizeof(Item); }

        // Nur für Tests
        bool check_invariants() const {
            for (size_t i = 0; i < h_.size(); ++i) {
                if (pos_[h_[i].id] != i) return false;
                if (i > 0 && h_[(i - 1) / 4].key > h_[i].key) return false;
            }
            return true;
        }

    private:
        struct Item {
            uint32_t key;
            uint32_t id;
        };

        // Nach oben sieben (Loch-Technik)
        void sift_up(uint32_t i) {
            const Item it = h_[i];
            while (i > 0) {
                const uint32_t p = (i - 1) / 4;
                if (h_[p].key <= it.key) break;
                h_[i] = h_[p];
                pos_[h_[i].id] = i;
                i = p;
            }
            h_[i] = it;
            pos_[it.id] = i;
        }

        // Nach unten sieben
        void sift_down(uint32_t i) {
            const Item it = h_[i];
            const uint32_t n = uint32_t(h_.size());
            while (true) {
                const uint32_t first = 4 * i + 1;
                if (first >= n) break;
                uint32_t best = first;
                const uint32_t last = first + 4 < n ? first + 4 : n;    // letzte Ebene evtl. unvollständig
                for (uint32_t c = first + 1; c < last; ++c)
                    if (h_[c].key < h_[best].key) best = c;
                if (h_[best].key >= it.key) break;
                h_[i] = h_[best];
                pos_[h_[i].id] = i;
                i = best;
            }
            h_[i] = it;
            pos_[it.id] = i;
        }

        std::vector<Item> h_;
        std::vector<uint32_t> pos_;     // kNotInHeap = nicht enthalten
        uint64_t pushes_ = 0, decreases_ = 0;
    };

}  // namespace sr
