#include "exclusion.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace sr::prep {

    namespace {

        // Leerzeichen/Tabs vorne und hinten abschneiden, '\r' (Windows-Zeilenende, getline entfernt nur '\n'), mit string_view also ohne Kopieren
        std::string_view trim(std::string_view s) {
            while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
            return s;
        }

        // Enthält s Leerzeichen oder Tab? (OSM-Keys enthalten das nie)
        bool has_space(std::string_view s) {
            return s.find_first_of(" \t") != std::string_view::npos;
        }

    }  // namespace

    // Text -> Liste (source_namefür Error Handling)
    ExclusionList ExclusionList::parse(const std::string& text, const std::string& source_name) {
        ExclusionList list;
        list.text_ = text;
        list.source_ = source_name;
        std::istringstream in(text);   // Stream -> getline liest zeilenweise
        std::string raw;               // Zeile im Original (für Fehler)
        int line_no = 0;
        // Error Handling
        auto fail = [&](const std::string& why) {
            throw std::runtime_error(source_name + ":" + std::to_string(line_no) + ": " + why +
                                     " (line: '" + raw + "')");
        };
        // Zeilenweise einlesen
        while (std::getline(in, raw)) {
            ++line_no;
            std::string_view line = raw;
            if (line_no == 1 && line.substr(0, 3) == "\xEF\xBB\xBF") line.remove_prefix(3);                         // UTF-8-BOM entfernen falls vorhanden
            if (const size_t hash = line.find('#'); hash != std::string_view::npos) line = line.substr(0, hash);    // Kommentare nicht lesen (ab #)
            line = trim(line);
            if (line.empty()) continue;

            // Zeile ohne '=' -> Key-Regel, sonst key=value-Regel
            ExclusionRule r;
            r.line = line_no;
            const size_t eq = line.find('=');
            if (eq == std::string_view::npos) {
                r.key = std::string(line);
                r.whole_key = true;
            } else {
                r.key = std::string(line.substr(0, eq));
                r.value = std::string(line.substr(eq + 1));
            }
            // Fehler wenn leer oder Leerzeichen enthalten
            if (r.key.empty()) fail("empty key");
            if (has_space(r.key)) fail("key contains whitespace");
            if (!r.whole_key && r.value.empty()) fail("empty value (use 'key' alone to exclude every value)");

            // Hashtabellen für schnellen Test je Tag (ganze Keys und key=value-Paare)
            // Paare als "key\0value" gespeichert (eindeutig da keine Nullbytes in OSM-Strings)
            // Wert der Tabelle = Index der Regel in rules_ (fürs Zählen).
            // emplace(...).second false wenn Schlüssel schon vorhanden
            const int idx = static_cast<int>(list.rules_.size());
            bool inserted;
            if (r.whole_key) inserted = list.by_key_.emplace(r.key, idx).second;
            else inserted = list.by_pair_.emplace(r.key + '\0' + r.value, idx).second;
            if (!inserted) fail("duplicate rule");
            list.rules_.push_back(std::move(r));
        }
        return list;
    }

    // Datei komplett einlesen und parsen 
    ExclusionList ExclusionList::load(const std::string& path) {
        std::ifstream f(path, std::ios::binary);
        if (!f) throw std::runtime_error("cannot open exclusion list '" + path + "'");
        std::ostringstream ss;
        ss << f.rdbuf();
        return parse(ss.str(), path);
    }

    // Wird für jeden Tag jedes Knotens mit Tags aufgerufen, daher für Effizienz direkt mit string_view (transparente Hashfunktion, keine Kopie)
    // -> lokaler Puffer statt je Aufruf String bauen
    // Erst Key dann Paar prüfen, gibt Index der Regel zurück (-1 = keine Regel -> nicht ausgeschlossen)
    // Transparenter Hash -> find() geht mit string_view
    int ExclusionList::match(std::string_view key, std::string_view value) const {
        if (!by_key_.empty()) {
            if (auto it = by_key_.find(key); it != by_key_.end()) return it->second;
        }
        if (!by_pair_.empty()) {
            thread_local std::string buf;       //ein Puffer je Thread, bleibt bestehen
            buf.assign(key);
            buf.push_back('\0');
            buf.append(value);
            if (auto it = by_pair_.find(std::string_view(buf)); it != by_pair_.end()) return it->second;
        }
        return -1;
    }

    // Key-Liste parsen und sortieren für Binärsuche
    KeyList KeyList::parse(const std::string& text, const std::string& source_name) {
        const ExclusionList l = ExclusionList::parse(text, source_name);
        KeyList k;
        k.text_ = text;
        k.source_ = source_name;
        for (const auto& r : l.rules()) {
            if (!r.whole_key)
                throw std::runtime_error(source_name + ":" + std::to_string(r.line) + ": only keys allowed (no '=') in a key list");
            k.keys_.push_back(r.key);
        }
        std::sort(k.keys_.begin(), k.keys_.end());
        return k;
    }

    // Wie ExclusionList::load, nur mit KeyList::parse
    KeyList KeyList::load(const std::string& path) {
        std::ifstream f(path, std::ios::binary);
        if (!f) throw std::runtime_error("cannot open key list '" + path + "'");
        std::ostringstream ss;
        ss << f.rdbuf();
        return parse(ss.str(), path);
    }

    // Binärsuche auf string_view
    bool KeyList::contains(std::string_view key) const {
        return std::binary_search(keys_.begin(), keys_.end(), key, [](const auto& a, const auto& b) {
            return std::string_view(a) < std::string_view(b);
        });
    }

}  // namespace sr::prep
