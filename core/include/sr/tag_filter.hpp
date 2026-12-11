#pragma once
// Tag-Filter für POIs, Funktionen zum prüfen der Filter beim Preprocessing und zur Laufzeit

#include "sr/dataset.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sr {

    // Filter in Dictionary-IDs übersetzt (vergleich zwischen 4-Byte-IDs statt Strings)
    struct TagFilter {
        uint32_t key = 0;
        uint32_t value = 0;         // ungenutzt wenn any_value
        bool any_value = false;     // "key" bzw. "key=*"
        bool known = false;         // Falls eingegebener Key oder Value im Datensatz nicht vorkommt -> keinen POI matchen
    };

    // Tagfilter + Möglichkeit Meldungen zurückzugeben (falls bspw. key/key=value vom Nutzer falsch geschrieben)
    struct ParsedFilter {
        TagFilter filter;
        std::vector<std::string> unknown;   // Falls unbekannter key/key=value
        std::string error;                  // Syntaxfehler (leer = ok)
        bool ok() const { return error.empty(); }
    };

    // Unbekannte Strings sind kein Fehler: filter.known = false, Eintrag in unknown.
    ParsedFilter parse_tag_filter(const Dataset& d, std::string_view text);

    // Filter als Text (für Preprocessing bevor Datensatz mit Dictionary existiert)
    struct TextFilter {
        std::string key, value;     // value ungenutzt wenn any_value
        bool any_value = false;
    };
    TextFilter parse_text_filter(std::string_view text, std::string& error);

    // Filter auf OSm-Objekt prüfen (für Preprocessing)
    template <class Get>
    bool text_filter_matches(const TextFilter& f, Get&& get) {
        const char* v = get(f.key.c_str());
        return v && (f.any_value || f.value == v);
    }

    // POI-Klassen (frei konfigurierbar für CH)
    struct PoiClass {
        std::string name, filter;
    };
    constexpr size_t kMaxPoiClasses = 64;

    // POI-Klassen aus Datei einlesen
    std::vector<PoiClass> load_poi_classes(const std::string& path);

    // Prüfen ob POI das Tag hat
    bool poi_matches_filter(const Dataset& d, uint32_t poi, const TagFilter& f);

    // Sortierte, duplikatfreie Liste der Knoten an denen passender POI hängt (Knotenmenge C_k eines Stopps)
    std::vector<uint32_t> evaluate_filter(const Dataset& d, const TagFilter& f);

}  // namespace sr
