#pragma once
// Strassenmodell: welche Ways fahrbar sind, in welche Richtung, mit welcher Geschwindigkeit
// (größtenteils an OSRM-Standard für Geschwindigkeiten etc. und OSRM-Autoprofil orientiert, teilweise vereinfacht)

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <string_view>
#include <utility>

namespace sr::prep {

    // Ermitteln ob befahrbar
    bool is_routable_highway(std::string_view highway);


    // Fahrgeschwindigkeit der Strassenklasse in km/h, sonst 0
    double default_speed_kmh(std::string_view highway);


    // Tempolimit aus dem Tag-Text in km/h (0 = nicht auswertbar)
    double parse_maxspeed(const char* value);


    // Fahrgeschwindigkeit einer Richtung: Tempolimit x 0,8, sonst Klassengeschwindigkeit
    double edge_speed_kmh(const char* highway, const char* maxspeed);


    // Obergrenze nach Belag in km/h (0 = keine), smoothness=impassable sperrt
    double surface_cap_kmh(const char* surface, const char* tracktype, const char* smoothness);
    bool surface_blocks(const char* smoothness);


    // Befahrbare Richtungen
    enum Dir : uint8_t { kNone = 0, kFwd = 1, kBwd = 2, kBoth = 3 };


    // Richtung ermitteln
    uint8_t way_direction(const char* oneway, const char* junction, const char* highway = nullptr);


    // Zugänglichkeit prüfen
    std::string_view resolve_access(std::string_view value);
    bool access_value_blocks(const char* value);


    // Tags eines Ways: Wert zum Key oder nullptr
    using TagGetter = std::function<const char*(const char* key)>;

    // Wert je Richtung nach Rangfolge der Keys (key:forward bzw. key:backward vor key)
    std::pair<const char*, const char*> forward_backward_by_set(const TagGetter& tag,
                                                                std::initializer_list<const char*> keys);


    // Grund, warum ein Way nicht ins Netz kommt
    enum class WayDrop : uint8_t {
        kKept,              // fahrbar (wird behalten)
        kNoHighway,         // kein highway-Tag
        kNotRoutable,       // Klasse nicht fahrbar
        kArea,              // area=yes
        kConstruction,      // railway=construction, construction=* (außer no, widening, minor)
        kReversible,        // oneway=reversible
        kImpassable,        // impassable=yes, status=impassable
        kEmergencyAccess,   // service=emergency_access
        kNoDirection,       // beide Richtungen gesperrt (Zugang, Belag)
    };

    // Ergebnis der Auswertung eines Ways (Zusatzfelder nur fürs Protokoll)
    struct WayModel {
        WayDrop drop = WayDrop::kKept;
        uint8_t dir = kNone;                // befahrbare Richtungen
        double speed_fwd_kmh = 0.0;         // in Way-Richtung
        double speed_bwd_kmh = 0.0;         // gegen die Way-Richtung
        uint8_t access_blocked = kNone;     // vom Zugang gesperrte Richtungen
        bool implied_oneway = false;        // Einbahn nur implizit (motorway, Kreisverkehr)
        bool maxspeed_used = false;         // Tempolimit in mind. einer Richtung genutzt
        bool surface_capped = false;        // Belag hat mind. eine Richtung gebremst
    };

    // Way vollständig auswerten
    WayModel evaluate_way(const TagGetter& tag);


}  // namespace sr::prep
