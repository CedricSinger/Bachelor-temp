#include "sr/workspace.hpp"

#include <algorithm>
#include <string>

namespace sr {

    void Workspace::begin_query(uint32_t n) {
        if (n == 0) throw std::invalid_argument("workspace: empty graph");
        heap_.clear();                      // falls vorige Anfrage abgebrochen
        if (mark_stamp_.size() < n) {       // nur wachsen
            mark_stamp_.resize(n, 0);
            marks_.resize(n, 0);
            tmark_stamp_.resize(n, 0);
        }
        n_ = n;
        ++queries_;
        if (++qcur_ == 0) {
            std::fill(mark_stamp_.begin(), mark_stamp_.end(), 0);
            std::fill(tmark_stamp_.begin(), tmark_stamp_.end(), 0);
            qcur_ = 1;
        }
        // Überlaufschutz Schicht-Stempel
        if (cur_ >= kResetAbove) {
            for (Slot& x : slot_) x.stamp = 0;
            std::fill(layer_stamp_.begin(), layer_stamp_.end(), 0);
            cur_ = 0;
        }
    }

    void Workspace::prepare_layers(uint32_t layers) {
        if (layers == 0) throw std::invalid_argument("workspace: no layers");
        const uint64_t states = uint64_t(n_) * layers + 1;
        if (states >= 0xffffffffull)    // Ids uint32
            throw std::runtime_error("workspace: " + std::to_string(states) + " states exceed 32-bit state ids");
        // Speicher vor Allokation prüfen
        const uint64_t need = states * 20 + uint64_t(n_) * 16;
        if (need > max_bytes_)
            throw std::runtime_error("workspace: query needs " + std::to_string(need >> 20) + " MB (" +
                                     std::to_string(layers) + " layers), limit " + std::to_string(max_bytes_ >> 20) +
                                     " MB; the subset strategy stores only reached states");
        if (slot_.size() < states) {
            slot_.resize(states, Slot{0, 0, 0, 0});
            heap_.reserve_ids(states);
        }
        layers_ = layers;
        layer_stamp_.assign(layers + 1, 0);     // noch keine Schicht begonen
    }

    uint64_t Workspace::memory_bytes() const {
        return slot_.capacity() * sizeof(Slot) + layer_stamp_.capacity() * 4 + mark_stamp_.capacity() * 4 +
               marks_.capacity() * 8 + tmark_stamp_.capacity() * 4 + heap_.memory_bytes() + sparse_.memory_bytes();
    }

}  // namespace sr
