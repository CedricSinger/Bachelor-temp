#pragma once
// POI-Ausschlussliste
//   key        -> alle Tags mit diesem Key werden entfernt
//   key=value  -> nur genau dieses Paar

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace sr::prep {

    struct ExclusionRule {
        std::string key;
        std::string value;   // leer bei whole_key
        bool whole_key = false;
        int line = 0;        // Zeilennummer in der Datei (für Meldungen)
        std::string text() const { return whole_key ? key : key + "=" + value; }
    };

    class ExclusionList {
    public:
        // parse: Text zeilenweise lesen (source_name für Error Handling);
        // load: Datei lesen und parse aufrufen (Error bei ungültigen Zeilen)
        static ExclusionList parse(const std::string& text, const std::string& source_name);
        static ExclusionList load(const std::string& path);

        // Index der passenden Regel oder -1 (key vor key=value)
        int match(std::string_view key, std::string_view value) const;

        const std::vector<ExclusionRule>& rules() const { return rules_; }
        const std::string& source_text() const { return text_; }
        const std::string& source_name() const { return source_; }

    private:
        // Transparenter Hash (is_transparent + std::equal_to<>): find() mit string_view, ohne extra string anzulegen (je POI-Tag)
        struct Hash {
            using is_transparent = void;
            size_t operator()(std::string_view s) const { return std::hash<std::string_view>{}(s); }
        };
        std::vector<ExclusionRule> rules_;
        std::unordered_map<std::string, int, Hash, std::equal_to<>> by_key_;    // whole_key
        std::unordered_map<std::string, int, Hash, std::equal_to<>> by_pair_;   // key '\0' value
        std::string text_, source_;
    };

    // Haupt-Keys die selbst eine Kategorie bilden (amenity, shop, ...)
    // -> Knoten mit ausgeschlossenem Tag bleiben nur, wenn sie auch Haupt-Key haben;
    // -> Flächen-POIs durch geschlossene Wege definiert, werden nur mit Haupt-Key zu POIs.
    // Format wie Ausschlussliste, aber nur key
    class KeyList {
    public:
        static KeyList parse(const std::string& text, const std::string& source_name);
        static KeyList load(const std::string& path);
        bool contains(std::string_view key) const;          // Binärsuche in keys_
        const std::vector<std::string>& keys() const { return keys_; }
        const std::string& source_text() const { return text_; }
        const std::string& source_name() const { return source_; }

    private:
        std::vector<std::string> keys_;
        std::string text_, source_;
    };

}  // namespace sr::prep
