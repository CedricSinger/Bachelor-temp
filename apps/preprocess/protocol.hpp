#pragma once
// Protokoll der Vorverarbeitung: je Stufe eine Zeile

#include <cstdint>
#include <optional>
#include <string>

namespace sr::prep {

    // Zählwerte einer Stufe (nicht gesetzt -> Leerraum)
    struct StageCounts {
        std::optional<uint64_t> nodes = std::nullopt;
        std::optional<uint64_t> edges = std::nullopt;
        std::optional<uint64_t> pois = std::nullopt;
    };

    class Protocol {
    public:
        // Wie printf
        void printf(const char* fmt, ...) __attribute__((format(printf, 2, 3)));

        // Zeile je Stufe
        void stage(const char* name, double seconds, const StageCounts& c);

        // Bisheriger Text
        const std::string& text() const { return text_; }

    private:
        std::string text_;
    };

    // Tausendertrennung
    std::string fmt_count(uint64_t n);

}  // namespace sr::prep
