#pragma once
// Dünner Zustandsspeicher für die Teilmengen-Suche: nur erreichte Zustände (S, v) in Hashtabelle statt 2^m * n dicht

#include <cstdint>
#include <utility>
#include <vector>

namespace sr {

    class SparseStates {
    public:
        static constexpr uint32_t kNone = 0xffffffffu;   // "kein Vorgänger" / "unendlich"

        struct Entry {
            uint32_t set;      // S: Bit k = Stopp k erledigt
            uint32_t node;     // Knoten (Suchnummer, bei CH Rang)
            uint32_t dist;     // kNone = noch keine
            uint32_t parent;   // kNone = Startwert
            bool down;         // CH: über Abwärtskante erreicht
        };

        explicit SparseStates(uint64_t max_bytes) : max_bytes_(max_bytes) {}

        // Neue Suche (O(1))
        void reset();

        // Nummer des Zustands, legt ihn an falls neu (kann Referenzen ungültig machen)
        std::pair<uint32_t, bool> find_or_add(uint32_t set, uint32_t node);

        Entry& operator[](uint32_t i) { return entries_[i]; }
        const Entry& operator[](uint32_t i) const { return entries_[i]; }
        uint32_t size() const { return uint32_t(entries_.size()); }
        uint64_t memory_bytes() const { return entries_.capacity() * sizeof(Entry) + table_.capacity() * sizeof(Bucket); }

    private:
        struct Bucket { uint32_t stamp, entry; };

        // Fibonacci-Hashing
        uint32_t slot_of(uint32_t set, uint32_t node) const {
            const uint64_t key = (uint64_t(set) << 32) | node;
            return uint32_t((key * 0x9E3779B97F4A7C15ull) >> shift_);
        }
        // Tabelle verdoppeln
        void grow();

        uint64_t max_bytes_;
        std::vector<Entry> entries_;    // Index = Zustandsnummer
        std::vector<Bucket> table_;     // (S, v) -> Nummer, lineares Sondieren
        uint32_t mask_ = 0;
        uint32_t shift_ = 64;
        uint32_t cur_ = 1;
    };

}  // namespace sr
