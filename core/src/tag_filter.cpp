#include "sr/tag_filter.hpp"

#include <fstream>
#include <stdexcept>

namespace sr {

    namespace {

        // Leerzeichen/Tabs an beiden Enden entfernen
        std::string_view trim(std::string_view s) {
            while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
            return s;
        }

    }  // namespace

    // Prüfen ob POI das Filter-Tag hat
    bool poi_matches_filter(const Dataset& d, uint32_t poi, const TagFilter& f) {
        if (!f.known) return false;
        for (uint32_t k = d.poi_tag_head[poi]; k < d.poi_tag_head[poi + 1]; ++k)        //Tags von p durchsuchen
            if (d.poi_tag[k].key == f.key && (f.any_value || d.poi_tag[k].value == f.value)) return true;
        return false;
    }

    // Textfilter aus String erstellen
    TextFilter parse_text_filter(std::string_view text, std::string& error) {
        error.clear();
        text = trim(text);
        if (text.empty()) { error = "empty filter"; return {}; }
        if (text.find_first_of("&|") != std::string_view::npos) {
            error = "only one tag per filter ('&' and '|' are not supported): '" + std::string(text) + "'";
            return {};
        }
        const size_t eq = text.find('=');
        const std::string_view k = trim(text.substr(0, eq));
        const std::string_view v = eq == std::string_view::npos ? std::string_view("*") : trim(text.substr(eq + 1));
        if (k.empty() || v.empty()) { error = "invalid filter '" + std::string(text) + "'"; return {}; }
        return TextFilter{std::string(k), std::string(v), v == "*"};
    }

    // Textfilter erstellen und Strings mit Dictionary zu IDs übersetzen
    ParsedFilter parse_tag_filter(const Dataset& d, std::string_view text) {
        ParsedFilter r;
        const TextFilter tf = parse_text_filter(text, r.error);
        if (!r.ok()) return r;
        // Strings übersetzen per Binärsuche (falls nicht gefunden Hinweis "unknown")
        const auto kid = d.find_string(tf.key);
        if (!kid) { r.unknown.push_back(tf.key); return r; }
        r.filter.key = *kid;
        if (tf.any_value) {
            r.filter.any_value = true;
        } else {
            const auto vid = d.find_string(tf.value);
            if (!vid) { r.unknown.push_back(tf.key + "=" + tf.value); return r; }
            r.filter.value = *vid;
        }
        r.filter.known = true;
        return r;
    }

    // Gibt alle Knoten aus an denen ein POI mit diesem Tag angebunden ist
    std::vector<uint32_t> evaluate_filter(const Dataset& d, const TagFilter& f) {
        if (!f.known) return {};
        const Dataset::NodeList l = f.any_value ? d.nodelist_key(f.key) : d.nodelist_kv(f.key, f.value);
        return std::vector<uint32_t>(l.begin, l.end);
    }

    // Klassenliste parsen: "name: Filter" je Zeile
    // Gibt Fehler aus wenn Datei fehlt, Zeile ohne ':', leerer Name, Syntaxfehler im Filter, doppelter Name oder zu viele Klassen (Limit 64 für CH)
    std::vector<PoiClass> load_poi_classes(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        if (!in) throw std::runtime_error("cannot open class list '" + path + "'");
        std::vector<PoiClass> out;
        std::string line;
        for (int no = 1; std::getline(in, line); ++no) {
            if (const size_t h = line.find('#'); h != std::string::npos) line.erase(h);
            const std::string_view l = trim(std::string_view(line).substr(0, line.find('\r')));
            if (l.empty()) continue;
            auto fail = [&](const std::string& why) {
                return std::runtime_error(path + ":" + std::to_string(no) + ": " + why);
            };
            const size_t colon = l.find(':');
            if (colon == std::string_view::npos) throw fail("expected 'name: filter'");
            PoiClass c{std::string(trim(l.substr(0, colon))), std::string(trim(l.substr(colon + 1)))};
            if (c.name.empty()) throw fail("empty class name");
            std::string err;
            parse_text_filter(c.filter, err);
            if (!err.empty()) throw fail(err);
            for (const auto& o : out)
                if (o.name == c.name) throw fail("duplicate class '" + c.name + "'");
            out.push_back(std::move(c));
        }
        if (out.size() > kMaxPoiClasses)
            throw std::runtime_error(path + ": more than " + std::to_string(kMaxPoiClasses) + " classes");
        return out;
    }

}  // namespace sr
