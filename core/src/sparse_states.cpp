#include "sr/sparse_states.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>

namespace sr {

    void SparseStates::reset() {
        entries_.clear();
        if (++cur_ == 0) {      // bei Überlauf alles leeren
            for (Bucket& b : table_) b.stamp = 0;
            cur_ = 1;
        }
    }

    std::pair<uint32_t, bool> SparseStates::find_or_add(uint32_t set, uint32_t node) {
        if ((uint64_t(entries_.size()) + 1) * 2 > table_.size()) grow();    // höchstens halb voll
        uint32_t b = slot_of(set, node);
        while (true) {
            Bucket& x = table_[b];
            if (x.stamp != cur_) {      // freier Platz -> neu
                x.stamp = cur_;
                x.entry = uint32_t(entries_.size());
                entries_.push_back({set, node, kNone, kNone, false});
                return {x.entry, true};
            }
            const Entry& e = entries_[x.entry];
            if (e.set == set && e.node == node) return {x.entry, false};
            b = (b + 1) & mask_;
        }
    }

    void SparseStates::grow() {
        const uint64_t cap = std::max<uint64_t>(uint64_t(1) << 16, uint64_t(table_.size()) * 2);
        // Speicher vor Allokation prüfen
        const uint64_t need = cap * sizeof(Bucket) + (cap / 2) * (sizeof(Entry) + 4);
        if (need > max_bytes_ || cap > (uint64_t(1) << 32))
            throw std::runtime_error("subset search: " + std::to_string(entries_.size()) + " states reached, more would need " +
                                     std::to_string(need >> 20) + " MB (limit " + std::to_string(max_bytes_ >> 20) + " MB)");
        table_.assign(cap, Bucket{0, 0});
        mask_ = uint32_t(cap - 1);
        shift_ = 64;
        for (uint64_t c = cap; c > 1; c >>= 1) --shift_;
        entries_.reserve(cap / 2);
        for (uint32_t i = 0; i < entries_.size(); ++i) {    // neu einsortieren
            uint32_t b = slot_of(entries_[i].set, entries_[i].node);
            while (table_[b].stamp == cur_) b = (b + 1) & mask_;
            table_[b] = {cur_, i};
        }
    }

}  // namespace sr
