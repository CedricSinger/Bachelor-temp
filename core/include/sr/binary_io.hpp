#pragma once
// Binärformat: benannte Abschnitte als rohe Array-Dumps (64 Byte ausgerichtet), Laden ohne Parsing
// Nur auf Rechnern mit gleicher Byte-Reihenfolge lesbar

#include <cstdint>
#include <deque>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace sr::bin {

    // Version des Containers
    constexpr uint32_t kFormatVersion = 1;

    // Eintrag der Abschnittstabelle
    struct SectionInfo {
        std::string name;
        uint64_t offset = 0;      // Byte-Position in der Datei
        uint64_t bytes = 0;       // Länge der Daten
        uint32_t elem_size = 0;   // sizeof(T), wird beim Lesen verglichen
    };

    class Writer {
    public:
        // Merkt nur Zeiger (Vektoren müssen bis write() leben, spart Kopie)
        template <class T>
        void add(const std::string& name, const std::vector<T>& v) {
            static_assert(std::is_trivially_copyable_v<T>, "only trivially copyable types");
            add_raw(name, v.data(), v.size() * sizeof(T), sizeof(T));
        }
        // Texte werden kopiert
        void add_text(const std::string& name, const std::string& s) {
            texts_.push_back(s);
            add_raw(name, texts_.back().data(), texts_.back().size(), 1);
        }

        // Datei schreiben
        std::vector<SectionInfo> write(const std::string& path) const;

    private:
        struct Pending {
            std::string name;
            const void* data;
            uint64_t bytes;
            uint32_t elem_size;
        };
        void add_raw(const std::string& name, const void* data, uint64_t bytes, uint32_t elem_size);
        std::vector<Pending> sections_;
        std::deque<std::string> texts_;   // Adressen bleiben stabil
    };

    class Reader {
    public:
        // Öffnen, Magic und Version prüfen, nur Tabelle lesen
        explicit Reader(const std::string& path);

        bool has(const std::string& name) const { return find(name) != nullptr; }
        const std::vector<SectionInfo>& sections() const { return sections_; }
        uint32_t version() const { return version_; }

        // Abschnitt als vector<T> (Elementgröße muss passen)
        template <class T>
        std::vector<T> read(const std::string& name) const {
            static_assert(std::is_trivially_copyable_v<T>, "only trivially copyable types");
            const SectionInfo& s = require(name, sizeof(T));
            std::vector<T> v(s.bytes / sizeof(T));
            read_raw(s, v.data());
            return v;
        }
        // Abschnitt als Text
        std::string read_text(const std::string& name) const;

    private:
        const SectionInfo* find(const std::string& name) const;                             // Eintrag oder nullptr
        const SectionInfo& require(const std::string& name, uint32_t elem_size) const;      // Fehler wenn fehlt oder Größe falsch
        void read_raw(const SectionInfo& s, void* dst) const;

        std::string path_;
        uint32_t version_ = 0;
        std::vector<SectionInfo> sections_;
    };

}  // namespace sr::bin
