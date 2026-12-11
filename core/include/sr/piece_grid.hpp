#pragma once
// Gleichmäßiges Gitter über Strecken (Geometrieabschnitte der Straßensegmente)
// Bietet Funktionen für die Suche nach dem nächsten Lotfußpunkt (Punkt auf Straßensegment, bezieht sich auf Geometrieabschnitte da nur diese sicher gerade sind)
// Wird beim Preprocessing für POI-Anbindung und zur Laufzeit zum Snapping von Start und Ziel an eine Straße verwendet
// Theoretisch für Strecken definiert, mit a=b aber auch für Punkte verwendbar, dann wird nur Entfernung berechnet

#include "sr/geo.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace sr {

    // Meter pro Breitengrad auf der Kugel
    constexpr double kMetersPerDegLat = kEarthRadiusM * std::numbers::pi / 180.0;

    // Rechteck in Grad (umgekehrt initialisiert, sodass erstes extend sicher alles setzt)
    struct BBox {
        double min_lat = 90, max_lat = -90, min_lon = 180, max_lon = -180;
        void extend(Coord c) {
            min_lat = std::min(min_lat, c.lat_deg()); max_lat = std::max(max_lat, c.lat_deg());
            min_lon = std::min(min_lon, c.lon_deg()); max_lon = std::max(max_lon, c.lon_deg());
        }
    };

    // Lokale Plattkarte um einen Punkt (rechnet in Metern für mehr Genauigkeit, da in Grad reale Distanzen je nach Breite variabel sind)
    // Rechnet Koordinaten in ein ebenes Meter-System mit Ursprung im Anfragepunkt p um:
    // x = Längendifferenz * cos(Breite von p) * Meter/Grad, y = Breitendifferenz * Meter/Grad
    // Kosinus-Berechnung nur einmal pro Anfragepunkt (beim Erstellen des Frames), dann für jede Berechnung nur noch Multiplikationen
    struct LocalFrame {
        double kx, plat, plon;   // kx = Meter je Längengrad am Punkt p
        explicit LocalFrame(Coord p)
            : kx(std::cos(p.lat_deg() * std::numbers::pi / 180.0) * kMetersPerDegLat),
              plat(p.lat_deg()), plon(p.lon_deg()) {}

        // Lotfusspunkt berechnen (alpha [0, 1] auf a->b)
        // Standardformel Projektion Punkt -> Strecke (mit clamp für t dass Punkt sicher innerhalb der Strecke liegt, wenn a=b dann t=0)
        void project(Coord a, Coord b, double& alpha, double& dist) const {
            const double ax = (a.lon_deg() - plon) * kx, ay = (a.lat_deg() - plat) * kMetersPerDegLat;
            const double bx = (b.lon_deg() - plon) * kx, by = (b.lat_deg() - plat) * kMetersPerDegLat;
            const double dx = bx - ax, dy = by - ay;
            const double len2 = dx * dx + dy * dy;
            double t = 0.0;
            if (len2 > 0.0) t = std::clamp(-(ax * dx + ay * dy) / len2, 0.0, 1.0);
            const double qx = ax + t * dx, qy = ay + t * dy;
            alpha = t;                                  // Lage auf der Strecke
            dist = std::sqrt(qx * qx + qy * qy);        // Betrag = Abstand
        }
    };

    // Kurzform für einzelne Projektion (baut LocalFrame jedes Mal neu auf)
    inline void project_point(Coord p, Coord a, Coord b, double& alpha, double& dist_m) {
        LocalFrame(p).project(a, b, alpha, dist_m);
    }

    class PieceGrid {
    public:
        //Suchergebnis
        struct Hit {
            uint32_t piece = 0xffffffffu;                               // kein Treffer (Gitter leer)
            double alpha = 0.0;                                         // Lotfußpunkt
            double dist_m = std::numeric_limits<double>::infinity();    // Abstand (Meter)
            bool found() const { return piece != 0xffffffffu; }
        };

        // ends(i) liefert std::pair<Coord, Coord> für Stück i, include(i) ob Stück i aufgenommen wird (Standard: alle)
        // Gitter speichert nur Stück-Nummern, Koordinaten liefert ends (Template-Parameter -> inline statt Funktionszeiger)
        template <class Ends, class Include = bool (*)(uint32_t)>
        void build(uint32_t n, Ends ends, const BBox& box, double cell_deg,
                   Include include = [](uint32_t) { return true; }) {

            cell_ = cell_deg;               //Zellengröße (Grad)
            cos_ref_ = std::cos(std::max(std::abs(box.min_lat), std::abs(box.max_lat)) * std::numbers::pi / 180.0);     // Kleinster Kosinus im Datensatz -> Größte Breite (Faktor für lon dass Zellen sicher mindestens gesetzte Breite haben, dafür im Süden noch etwas mehr)
            x0_ = box.min_lon * cos_ref_;   //Koordinaten der linken unteren Ecke
            y0_ = box.min_lat;
            nx_ = int64_t(std::floor((box.max_lon * cos_ref_ - x0_) / cell_deg)) + 1;   // Anzahl Zellen je Achse (letzte Zelle angeschnitten, daher + 1)
            ny_ = int64_t(std::floor((box.max_lat - box.min_lat) / cell_deg)) + 1;

            if (nx_ <= 0 || ny_ <= 0 || nx_ * ny_ >= int64_t(0xffffffffu)) throw std::runtime_error("piece grid: invalid size");    // head_ mit uint32 indiziert -> Limit 2^32 Zellen
            head_.assign(size_t(nx_ * ny_) + 1, 0);

            // fn(zelle) für jede Zelle die Stück i überdeckt (Bounding Box um i)
            auto for_cells = [&](uint32_t i, auto&& fn) {
                const auto [a, b] = ends(i);
                const int64_t x0 = cx(std::min(a.lon_deg(), b.lon_deg())), x1 = cx(std::max(a.lon_deg(), b.lon_deg()));
                const int64_t y0 = cy(std::min(a.lat_deg(), b.lat_deg())), y1 = cy(std::max(a.lat_deg(), b.lat_deg()));
                for (int64_t y = y0; y <= y1; ++y)
                    for (int64_t x = x0; x <= x1; ++x) fn(size_t(y * nx_ + x));
            };

            // CSR per Zählsortierung
            for (uint32_t i = 0; i < n; ++i) if (include(i)) for_cells(i, [&](size_t c) { ++head_[c + 1]; });   // Stücke pro Zelle hochzählen
            for (size_t c = 0; c + 1 < head_.size(); ++c) head_[c + 1] += head_[c];     // Aufsummieren, dann gilt head_[c] = Startposition von Zelle c
            items_.resize(head_.back());

            // Zellen noch einmal durchlaufen und eintragen (fill zählt je Zelle die nächste freie Position hoch)
            std::vector<uint32_t> fill(head_.begin(), head_.end() - 1);
            for (uint32_t i = 0; i < n; ++i) if (include(i)) for_cells(i, [&](size_t c) { items_[fill[c]++] = i; });
        }

        // Ringsuche nach nächstem Stück
        template <class Ends>
        Hit nearest(Coord p, Ends ends, uint64_t* cells_scanned = nullptr,
                    double max_dist_m = std::numeric_limits<double>::infinity()) const {
            Hit best;
            if (items_.empty()) return best;

            const LocalFrame frame(p);
            const int64_t pcx = cx(p.lon_deg()), pcy = cy(p.lat_deg());     // Zelle des Anfragepunkts (Punkte ausserhalb Gitter landen in Randzellen)
            const double ring_m = cell_ * kMetersPerDegLat;                 //Mindestbreite der Zelle (Meter)
            const int64_t max_r = std::max(nx_, ny_);
            uint64_t scanned = 0;

            // Zelle prüfen (Alle Stücke darin projizieren, nächstes gewinnt)
            // Bei Gleichstand nach Nummer sortieren für deterministisches Ergebnis
            auto scan = [&](int64_t x, int64_t y) {
                if (x < 0 || y < 0 || x >= nx_ || y >= ny_) return;
                ++scanned;
                const size_t c = size_t(y * nx_ + x);
                for (uint32_t k = head_[c]; k < head_[c + 1]; ++k) {
                    const uint32_t i = items_[k];
                    const auto [a, b] = ends(i);
                    double alpha, dist;
                    frame.project(a, b, alpha, dist);
                    if (dist < best.dist_m || (dist == best.dist_m && i < best.piece)) {
                        best.dist_m = dist; best.alpha = alpha; best.piece = i;
                    }
                }
            };
            // Ringsuche (Ring r = alle Zellen mit Tschebyschew-Abstand r zur Startzelle -> (2r+1)x(2r+1)-Quadrat)
            for (int64_t r = 0; r <= max_r; ++r) {
                if (r > 0 && best.dist_m <= double(r - 1) * ring_m) break;      // Abbruch da alles in Ring >= r mindestens (r - 1) Zellenlängen entfernt

                if (r > 0 && double(r - 1) * ring_m > max_dist_m) break;        // Abbruch da nichts mehr innerhalb max_dist_m
                if (r == 0) { scan(pcx, pcy); continue; }
                
                for (int64_t x = pcx - r; x <= pcx + r; ++x) { scan(x, pcy - r); scan(x, pcy + r); }            // Oberer und unterer Rand (volle Breite)
                
                for (int64_t y = pcy - r + 1; y <= pcy + r - 1; ++y) { scan(pcx - r, y); scan(pcx + r, y); }    // Linker und rechter Rand ohne schon besuchte Ecken
            }
            if (cells_scanned) *cells_scanned += scanned;
            if (best.dist_m > max_dist_m) return Hit{};
            return best;
        }

        // Gittergröße (Zellen je Achse) und Speicherbedarf (für Protokoll/Benchmark)
        int64_t nx() const { return nx_; }
        int64_t ny() const { return ny_; }
        uint64_t memory_bytes() const { return head_.capacity() * 4 + items_.capacity() * 4; }

    private:
        // Zellindex einer Länge/Breite, clamp auf Gitter geklemmt dass nichts außerhalb der Bounding Box liegt
        int64_t cx(double lon) const { return std::clamp<int64_t>(int64_t(std::floor((lon * cos_ref_ - x0_) / cell_)), 0, nx_ - 1); }
        int64_t cy(double lat) const { return std::clamp<int64_t>(int64_t(std::floor((lat - y0_) / cell_)), 0, ny_ - 1); }

        double x0_ = 0, y0_ = 0, cell_ = 0, cos_ref_ = 1;
        int64_t nx_ = 0, ny_ = 0;
        
        // CSR Zelle -> Stücke
        std::vector<uint32_t> head_, items_;
    };

}  // namespace sr
