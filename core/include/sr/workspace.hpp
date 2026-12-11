#pragma once
// Speicher einer Suche, über alle Anfragen wiederverwendet
// Zustand (Schicht j, Knoten v) = state j * n + v, Reset über Zeitstempel in O(1)

#include "sr/indexed_heap.hpp"
#include "sr/sparse_states.hpp"

#include <cstdint>
#include <stdexcept>
#include <vector>

namespace sr {

    class Workspace {
    public:
        // "Unendlich" und "kein Vorgänger"
        static constexpr uint32_t kInf = 0xffffffffu;
        static constexpr uint32_t kNoParent = 0xffffffffu;
        static constexpr uint32_t kMaxStopsForMarks = 64;

        // max_bytes: Obergrenze für Zustandsspeicher (sonst Ausnahme statt bad_alloc)
        explicit Workspace(uint64_t max_bytes = 6ull << 30) : max_bytes_(max_bytes), sparse_(max_bytes) {}



        // Ablauf

        // Neue Anfrage mit n Knoten
        void begin_query(uint32_t n);
        // Zustände für layers Schichten + Ziel
        void prepare_layers(uint32_t layers);
        // Schicht j neu beginnen
        void begin_layer(uint32_t j) {
            if (cur_ == kLastStamp) throw std::runtime_error("workspace: too many layer restarts in one query");
            ++cur_;
            layer_stamp_[j] = cur_;
            if (j + 1 == layers_) layer_stamp_[layers_] = cur_;     // Ziel gehört zur letzten Schicht
        }
        // Alles zusammen: neue Anfrage, Schichten, Schicht 0
        void prepare(uint32_t n, uint32_t layers) {
            begin_query(n);
            prepare_layers(layers);
            begin_layer(0);
        }



        // Zustand <-> (Schicht, Knoten)

        uint32_t n() const { return n_; }
        uint32_t layers() const { return layers_; }
        uint32_t state(uint32_t layer, uint32_t v) const { return layer * n_ + v; }
        uint32_t target_state() const { return layers_ * n_; }
        uint32_t node_of(uint32_t s) const { return s % n_; }
        uint32_t layer_of(uint32_t s) const { return s / n_; }



        // Zustände der laufenden Schicht und Ziel

        uint32_t dist(uint32_t s) const { return slot_[s].stamp == cur_ ? slot_[s].dist : kInf; }
        uint32_t parent(uint32_t s) const { return slot_[s].stamp == cur_ ? slot_[s].parent : kNoParent; }
        bool reached(uint32_t s) const { return slot_[s].stamp == cur_; }
        void set(uint32_t s, uint32_t d, uint32_t parent) {
            Slot& x = slot_[s];
            x.stamp = cur_;
            x.dist = d;
            x.parent = parent;
        }
        // CH: über Abwärtskante erreicht
        void set_down(uint32_t s, bool down) { slot_[s].down = down; }
        bool down(uint32_t s) const { return slot_[s].down; }

        // Beliebige Schicht (nur Rekonstruktion)
        uint32_t dist_any(uint32_t s) const { return valid_any(s) ? slot_[s].dist : kInf; }
        uint32_t parent_any(uint32_t s) const { return valid_any(s) ? slot_[s].parent : kNoParent; }

        IndexedHeap4& heap() { return heap_; }
        SparseStates& sparse() { return sparse_; }



        // Markierungen

        // Bitmaske der Stopps deren Kategorie v enthält
        void mark(uint32_t v, uint32_t stop) {
            if (mark_stamp_[v] != qcur_) { mark_stamp_[v] = qcur_; marks_[v] = 0; }
            marks_[v] |= uint64_t(1) << stop;
        }
        uint64_t marks(uint32_t v) const { return mark_stamp_[v] == qcur_ ? marks_[v] : 0; }
        // CH: v liegt in G↓ des Ziels
        void mark_target(uint32_t v) { tmark_stamp_[v] = qcur_; }
        bool target_marked(uint32_t v) const { return tmark_stamp_[v] == qcur_; }

        uint64_t memory_bytes() const;
        uint64_t queries() const { return queries_; }

    private:
        // Überlaufschutz der Stempel
        static constexpr uint32_t kResetAbove = 0x80000000u;
        static constexpr uint32_t kLastStamp = 0xfffffffeu;

        bool valid_any(uint32_t s) const { return slot_[s].stamp == layer_stamp_[s / n_]; }

        uint64_t max_bytes_;
        uint32_t n_ = 0, layers_ = 0;
        uint32_t cur_ = 0;     // Stempel der zuletzt begonnenen Schicht
        uint32_t qcur_ = 0;    // Stempel der Anfrage (Markierungen)
        uint64_t queries_ = 0;
        struct Slot { uint32_t stamp, dist, parent, down; };    // 16 Byte -> eine Cache-Zeile
        std::vector<Slot> slot_;
        std::vector<uint32_t> layer_stamp_;   // gültiger Stempel je Schicht
        std::vector<uint32_t> mark_stamp_;
        std::vector<uint64_t> marks_;
        std::vector<uint32_t> tmark_stamp_;   // CH: je Knoten
        IndexedHeap4 heap_;
        SparseStates sparse_;
    };

}  // namespace sr
