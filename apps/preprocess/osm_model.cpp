#include "osm_model.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>

namespace sr::prep {

    namespace {

        using Entry = std::pair<std::string_view, double>;

        // Default Speed (OSRM-Werte, car.lua speeds.highway), gleichzeitig Liste aller befahrbaren Klassen
        constexpr std::array<Entry, 14> kDefaultSpeed = {{
            {"motorway", 90.0},      {"motorway_link", 45.0},
            {"trunk", 85.0},         {"trunk_link", 40.0},
            {"primary", 65.0},       {"primary_link", 30.0},
            {"secondary", 55.0},     {"secondary_link", 25.0},
            {"tertiary", 40.0},      {"tertiary_link", 20.0},
            {"unclassified", 25.0},
            {"residential", 25.0},
            {"living_street", 10.0},
            {"service", 15.0},
        }};

        // Faktor auf jedes Tempolimit (car.lua speed_reduction)
        constexpr double kSpeedReduction = 0.8;
        // mph -> km/h wie measure.lua (miles_to_kilometers)
        constexpr double kMilesToKm = 1.609;

        // Implizite Tempolimits (auf Deutschland begrenzt)
        constexpr std::array<Entry, 5> kMaxspeedImplicit = {{
            {"none", 140}, {"de:urban", 50}, {"de:rural", 100},
            {"de:motorway", 0}, {"de:living_street", 7},
        }};

        // Bodenbeschaffenheit: car.lua surface_speeds / tracktype_speeds / smoothness_speeds (smoothness=impassable = 0 -> surface_blocks)
        constexpr std::array<Entry, 26> kSurfaceSpeed = {{
            {"cement", 80}, {"compacted", 80}, {"fine_gravel", 80},
            {"paving_stones", 60}, {"metal", 60}, {"bricks", 60},
            {"grass", 40}, {"wood", 40}, {"sett", 40}, {"grass_paver", 40}, {"gravel", 40},
            {"unpaved", 40}, {"ground", 40}, {"dirt", 40}, {"pebblestone", 40}, {"tartan", 40},
            {"cobblestone", 30}, {"clay", 30},
            {"earth", 20}, {"stone", 20}, {"rocky", 20}, {"sand", 20},
            {"laterite", 15}, {"mud", 10}, {"ice", 20}, {"snow", 30},
        }};
        constexpr std::array<Entry, 5> kTracktypeSpeed = {{
            {"grade1", 60}, {"grade2", 40}, {"grade3", 30}, {"grade4", 25}, {"grade5", 20},
        }};
        constexpr std::array<Entry, 6> kSmoothnessSpeed = {{
            {"intermediate", 80}, {"bad", 40}, {"very_bad", 20}, {"horrible", 10},
            {"very_horrible", 5}, {"impassable", 0},
        }};

        // Zugangslisten aus car.lua
        constexpr std::array<std::string_view, 7> kAccessWhitelist = {
            "yes", "motorcar", "motor_vehicle", "vehicle", "permissive", "designated", "hov"};
        constexpr std::array<std::string_view, 7> kAccessRestricted = {
            "private", "delivery", "destination", "customers", "permit", "residents", "unknown"};
        constexpr std::array<std::string_view, 20> kAccessBlacklist = {
            "no", "agricultural", "forestry", "emergency", "psv", "taxi", "share_taxi", "minibus",
            "bus", "foot", "emergency_vehicle", "restricted", "military", "official", "customers",
            "private", "delivery", "destination", "permit", "residents"};

        // Gilt als offen, private und permit gilt als gesperrt
        constexpr std::array<std::string_view, 4> kAccessKeptOpen = {
            "destination", "delivery", "customers", "residents"};

        // Werte von construction=*, die nicht sperren (car.lua construction_whitelist)
        constexpr std::array<std::string_view, 3> kConstructionWhitelist = {"no", "widening", "minor"};

        // Kommt x in der Liste vor?
        template <size_t N>
        bool in(const std::array<std::string_view, N>& set, std::string_view x) {
            for (auto e : set) if (e == x) return true;
            return false;
        }
        // Wert zum Key in einer Tabelle; found = ob es den Key gibt (Wert kann 0 sein)
        template <size_t N>
        double lookup(const std::array<Entry, N>& t, std::string_view key, bool& found) {
            for (const auto& [k, v] : t)
                if (k == key) { found = true; return v; }
            found = false;
            return 0.0;
        }

        bool eq(const char* v, std::string_view s) { return v && std::string_view(v) == s; }
        bool is_digit(char c) { return c >= '0' && c <= '9'; }

        // Länge der führenden Ziffernfolge (Lua: source:match("%d*") am Anfang)
        size_t leading_digits(std::string_view s) {
            size_t i = 0;
            while (i < s.size() && is_digit(s[i])) ++i;
            return i;
        }

        // Klasse eines Zugangswerts für resolve_access (access.lua classify_access)
        int access_class(std::string_view v) {
            if (in(kAccessWhitelist, v)) return 3;
            if (in(kAccessRestricted, v)) return 2;
            if (in(kAccessBlacklist, v)) return 1;
            return 0;
        }

    }  // namespace


    // Default Speed je nach Klasse ermitteln, sonst 0
    double default_speed_kmh(std::string_view highway) {
        for (const auto& [name, speed] : kDefaultSpeed)
            if (name == highway) return speed;
        return 0.0;
    }

    bool is_routable_highway(std::string_view highway) {
        return default_speed_kmh(highway) > 0.0;
    }


    // Tempolimit-Berechnung
    double parse_maxspeed(const char* value) {
        if (!value) return 0.0;
        const std::string_view s(value);
        // Wenn Wert mit Ziffern beginnt auf Ganzzahl reduzieren (wie OSRM)
        if (const size_t d = leading_digits(s); d > 0) {
            double n = std::strtod(std::string(s.substr(0, d)).c_str(), nullptr);
            // Meilen in km umrechnen falls nötig
            if (s.find("mph") != std::string_view::npos || s.find("mp/h") != std::string_view::npos) n *= kMilesToKm;
            return n;
        }
        // Sonst in Kleinschreibung überführen und nach impliziten Limits prüfen
        std::string lower(s);
        for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        bool found;
        const double v = lookup(kMaxspeedImplicit, lower, found);
        return found ? v : 0.0;
    }


    // Geschwindigkeit für Kante berechnen
    double edge_speed_kmh(const char* highway, const char* maxspeed) {
        // Wenn vorhanden maxspeed mit Reduction verwenden (0.8 wie OSRM)
        const double v = parse_maxspeed(maxspeed);
        if (v > 0.0) return v * kSpeedReduction;
        // Sonst Highway-Klasse verwenden
        if (highway) {
            const double d = default_speed_kmh(highway);
            if (d > 0.0) return d;
        }
        // Falls nichts gefunden auf 0 setzen
        return 0.0;
    }


    // Geschwindigkeit anhand Oberfläche begrenzen
    double surface_cap_kmh(const char* surface, const char* tracktype, const char* smoothness) {
        double cap = 0.0;
        auto apply = [&cap](double v) { if (v > 0.0 && (cap == 0.0 || v < cap)) cap = v; };
        bool found;
        if (surface) { const double v = lookup(kSurfaceSpeed, surface, found); if (found) apply(v); }
        if (tracktype) { const double v = lookup(kTracktypeSpeed, tracktype, found); if (found) apply(v); }
        if (smoothness) { const double v = lookup(kSmoothnessSpeed, smoothness, found); if (found) apply(v); }
        return cap;
    }

    bool surface_blocks(const char* smoothness) { return eq(smoothness, "impassable"); }


    // Fahrtrichtungen ermitteln
    uint8_t way_direction(const char* oneway, const char* junction, const char* highway) {
        if (eq(oneway, "-1")) return kBwd;
        if (eq(oneway, "yes") || eq(oneway, "1") || eq(oneway, "true")) return kFwd;
        if (eq(highway, "motorway") || eq(junction, "roundabout") || eq(junction, "circular"))
            if (!eq(oneway, "no")) return kFwd;
        return kBoth;
    }

    // Zugang

    // Nach Trennzeichen (";") aufteilen und besten aus vorhandenen Werten zurückgeben (besser = eher befahrbar)
    std::string_view resolve_access(std::string_view value) {
        if (value.find(';') == std::string_view::npos) return value;
        std::string_view best;
        int best_prio = -1;
        bool any = false;
        size_t pos = 0;
        while (pos <= value.size()) {
            const size_t semi = value.find(';', pos);
            std::string_view part = value.substr(pos, semi == std::string_view::npos ? std::string_view::npos : semi - pos);
            pos = semi == std::string_view::npos ? value.size() + 1 : semi + 1;
            if (part.empty()) continue;
            while (!part.empty() && std::isspace(static_cast<unsigned char>(part.front()))) part.remove_prefix(1);
            while (!part.empty() && std::isspace(static_cast<unsigned char>(part.back()))) part.remove_suffix(1);
            const int prio = access_class(part);
            if (prio > best_prio) { best = part; best_prio = prio; any = true; }
        }
        return any ? best : value;
    }

    // Gesperrt, wenn der "beste" Wert als gesperrt gilt, offen wenn er unbekannt oder nicht vorhanden ist
    bool access_value_blocks(const char* value) {
        if (!value) return false;
        const std::string_view r = resolve_access(value);
        return in(kAccessBlacklist, r) && !in(kAccessKeptOpen, r);
    }


    // Für gegebene Keys entscheiden welcher in welche Richtung gilt
    std::pair<const char*, const char*> forward_backward_by_set(const TagGetter& tag,
                                                                std::initializer_list<const char*> keys) {
        const char* fwd = nullptr;
        const char* bwd = nullptr;
        char buf[64];
        auto suffixed = [&buf](const char* key, const char* suffix) {
            std::snprintf(buf, sizeof buf, "%s%s", key, suffix);
            return buf;
        };
        for (const char* key : keys) {
            if (!fwd) fwd = tag(suffixed(key, ":forward"));
            if (!bwd) bwd = tag(suffixed(key, ":backward"));
            if (!fwd || !bwd) {
                const char* common = tag(key);
                if (!fwd) fwd = common;
                if (!bwd) bwd = common;
            }
            if (fwd && bwd) break;
        }
        return {fwd, bwd};
    }

    // Way vollständig zusammenführen
    WayModel evaluate_way(const TagGetter& tag) {
        WayModel m;

        //Prüfen ob Highway-Tag (-> befahrbar)
        const char* hw = tag("highway");
        if (!hw) { m.drop = WayDrop::kNoHighway; return m; }
        if (!is_routable_highway(hw)) { m.drop = WayDrop::kNotRoutable; return m; }

        // Sperren für den ganzen Way (way_handlers.lua blocked_ways, service)
        if (eq(tag("area"), "yes")) { m.drop = WayDrop::kArea; return m; }
        if (eq(tag("railway"), "construction")) { m.drop = WayDrop::kConstruction; return m; }
        if (const char* c = tag("construction"); c && !in(kConstructionWhitelist, c)) {
            m.drop = WayDrop::kConstruction;
            return m;
        }
        if (eq(tag("oneway"), "reversible")) { m.drop = WayDrop::kReversible; return m; }
        if (eq(tag("impassable"), "yes") || eq(tag("status"), "impassable")) { m.drop = WayDrop::kImpassable; return m; }
        if (eq(tag("service"), "emergency_access")) { m.drop = WayDrop::kEmergencyAccess; return m; }

        // Zugang für alle Richtungen prüfen (motorcar > motor_vehicle > vehicle > access, je mit :forward/:backward)
        const auto [af, ab] = forward_backward_by_set(tag, {"motorcar", "motor_vehicle", "vehicle", "access"});
        if (access_value_blocks(af)) m.access_blocked |= kFwd;
        if (access_value_blocks(ab)) m.access_blocked |= kBwd;

        // Prüfen ob Einbahn (oneway:motorcar > oneway:motor_vehicle > oneway:vehicle > oneway) (car.lua restrictions + way_handlers.lua oneway)
        const char* ow = tag("oneway:motorcar");
        if (!ow) ow = tag("oneway:motor_vehicle");
        if (!ow) ow = tag("oneway:vehicle");
        if (!ow) ow = tag("oneway");
        const uint8_t dir = way_direction(ow, tag("junction"), hw);
        m.implied_oneway = dir == kFwd && !(eq(ow, "yes") || eq(ow, "1") || eq(ow, "true"));

        // Geschwindigkeit in jede Richtung berechnen
        const auto [mf, mb] = forward_backward_by_set(tag, {"maxspeed:advisory", "maxspeed", "source:maxspeed", "maxspeed:type"});
        m.speed_fwd_kmh = edge_speed_kmh(hw, mf);
        m.speed_bwd_kmh = edge_speed_kmh(hw, mb);
        m.maxspeed_used = parse_maxspeed(mf) > 0.0 || parse_maxspeed(mb) > 0.0;
        const char* smooth = tag("smoothness");
        if (const double cap = surface_cap_kmh(tag("surface"), tag("tracktype"), smooth); cap > 0.0) {
            if (m.speed_fwd_kmh > cap) { m.speed_fwd_kmh = cap; m.surface_capped = true; }
            if (m.speed_bwd_kmh > cap) { m.speed_bwd_kmh = cap; m.surface_capped = true; }
        }

        // Befahrbare Richtungen ausgeben
        uint8_t d = dir & static_cast<uint8_t>(~m.access_blocked);
        if (surface_blocks(smooth)) d = kNone;
        if (d == kNone) { m.drop = WayDrop::kNoDirection; return m; }
        m.dir = d;
        return m;
    }

}  // namespace sr::prep
