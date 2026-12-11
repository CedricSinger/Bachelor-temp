#include "compress.hpp"
#include "exclusion.hpp"
#include "output.hpp"
#include "protocol.hpp"
#include "read_osm.hpp"
#include "scc.hpp"
#include "snap.hpp"

#include "sr/run_header.hpp"
#include "sr/tag_filter.hpp"

#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <string>


namespace {

    // Kurzhilfe bei unbekannten oder unvollständigen Optionen
    void usage() {
        std::fprintf(stderr,
            "usage: preprocess --osm FILE.osm.pbf --out PREFIX [options]\n"
            "  --out PREFIX      writes PREFIX.srd (dataset) and PREFIX.protocol.txt\n"
            "  --exclude FILE    POI exclusion list (default: config/poi_exclude.txt)\n"
            "  --main-keys FILE  main keys for rule (c) and area POIs (default: config/poi_main_keys.txt)\n"
            "  --max-snap-m X    POIs farther than X m from the nearest way node are dropped (default 500)\n"
            "  --classes FILE    keep only POIs of these classes (e.g. config/poi_classes.txt; default: all)\n"
            "  --no-compress     keep every OSM way node as graph node (graph model of the template)\n");
    }

}  // namespace

int main(int argc, char* argv[]) {

    using namespace sr::prep;

    // Kopfzeilen: Build (Compiler, Flags, Git-Stand) und Rechner (CPU, RAM), Warnung falls ohne Optimierung gebaut
    sr::print_run_header(stdout, "preprocess");

    // Kommandozeile (Voreinstellungen, jede Option überschreibt eine Variable)
    std::string osm, out, exclude = "config/poi_exclude.txt", main_keys_path = "config/poi_main_keys.txt", classes_path;
    SnapParams snap_params;      // max_snap_m, cell_deg (snap.hpp)
    bool compress = true;        // --no-compress: Stufe 4 entfernt keine Knoten
    for (int i = 1; i < argc; ++i) {
        // Wert hinter der Option (nullptr falls Option letztes Argument -> usage())
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
        const char* a = argv[i];
        const char* v = nullptr;
        // strcmp = 0 bei Gleichheit, Option nur übernehmen wenn Wert folgt
        if (!std::strcmp(a, "--osm") && (v = next())) osm = v;
        else if (!std::strcmp(a, "--out") && (v = next())) out = v;
        else if (!std::strcmp(a, "--exclude") && (v = next())) exclude = v;
        else if (!std::strcmp(a, "--main-keys") && (v = next())) main_keys_path = v;
        else if (!std::strcmp(a, "--max-snap-m") && (v = next())) snap_params.max_snap_m = std::stod(v);
        else if (!std::strcmp(a, "--classes") && (v = next())) classes_path = v;
        else if (!std::strcmp(a, "--no-compress")) compress = false;
        else { usage(); return 1; }   // unbekannte Option oder Option ohne Wert
    }
    // Pflichtangaben
    if (osm.empty() || out.empty()) { usage(); return 1; }

    
    try {
        // Protokoll starten (protocol.cpp)
        sr::sys::Timer total;
        Protocol protocol;

        // Nicht relevante POIs ausschließen (konfigurierbar in config)
        // excluded_tags: Tags die ausgeschlossen werden (config/poi_exclude.txt)
        // main_keys: POIs die diese Keys haben bleiben erhalten (bspw. "tree" mit "tourism=attraction") (config/poi_main_keys.txt)
        const ExclusionList excluded_tags = ExclusionList::load(exclude);
        const KeyList main_keys = KeyList::load(main_keys_path);
        ReadOptions read_options;
        read_options.main_keys = &main_keys;       // Zeiger statt Kopie: main_keys existiert bis zum Ende von main

        // Optional nur POIs festgelegter Klassen laden (config/poi_classes.txt);
        // Voraussetzung für Contraction Hierarchy
        std::vector<sr::TextFilter> classes;
        if (!classes_path.empty()) {
            for (const sr::PoiClass& c : sr::load_poi_classes(classes_path)) {
                std::string err;
                classes.push_back(sr::parse_text_filter(c.filter, err));
            }
            read_options.classes = &classes;
        }



        // Vorverarbeitung auf Graph g

        // 1. Einlesen (Koordinaten auslesen und Segmente berechnen, damit g bauen, POIs auslesen und speichern) (read_osm.cpp)
        WorkGraph g;
        PoiSet pois;
        read_osm(osm, excluded_tags, read_options, g, pois, protocol);

        // 2. Größte zusammenhängende Komponente finden (nicht erreichbare Knoten ausschließen) (scc.cpp)
        keep_largest_scc(g, protocol);

        // 3. POIs an Graph anbinden (nächster OSM-Wegknoten innerhalb max_snap_m, kein reiner Autobahnknoten; Anker-Knoten in g.keep festhalten dass sie nicht entfernt werden) (snap.cpp)
        SnapResult snap = snap_pois(g, pois, snap_params, protocol);

        // 4. Graph komprimieren (Zwischenpunkte auf einer Straße zu Segment zusammenfassen), in CSR überführen (compress.cpp)
        //    --no-compress: alle Knoten bleiben (Graphmodell der Vorlage, für Vergleich)
        FinalGraph f = compress_and_build(std::move(g), protocol, compress);

        // POI-Anbindungen umrechnen (nach Komprimieren ändern sich Knoten-Nummern)
        std::vector<uint32_t> anchor_final(pois.size(), sr::kNoNode);
        uint64_t anchor_lost = 0;
        for (uint32_t p = 0; p < pois.size(); ++p) {
            if (snap.anchor[p] == sr::kNoNode) continue;
            anchor_final[p] = f.final_of_work[snap.anchor[p]];      // alte Nummer -> neue Nummer
            if (anchor_final[p] == sr::kNoNode) ++anchor_lost;
        }
        if (anchor_lost) throw std::runtime_error("internal error: " + std::to_string(anchor_lost) +
                                                  " POI anchors were compressed away");

        // POIs ohne Anbindung (innerhalb max_snap_m) entfernen und restliche im Array aufrücken, alle anderen POI arrays entsprechend anpassen, Tags für effiziente Speicherung in CSR überführen
        {
            uint32_t out_p = 0;
            std::vector<sr::TagPair> tags;
            tags.reserve(pois.tags.size());
            std::vector<uint32_t> head{0};
            for (uint32_t p = 0; p < pois.size(); ++p) {
                if (anchor_final[p] == sr::kNoNode) continue;       // entfernen wenn kein Anker-Knoten vorhanden
                pois.osm_id[out_p] = pois.osm_id[p];
                pois.osm_type[out_p] = pois.osm_type[p];
                pois.coord[out_p] = pois.coord[p];
                snap.dist_m[out_p] = snap.dist_m[p];
                anchor_final[out_p] = anchor_final[p];
                tags.insert(tags.end(), pois.tags.begin() + pois.tag_head[p], pois.tags.begin() + pois.tag_head[p + 1]);        //Tags passend verschieben
                head.push_back(uint32_t(tags.size()));
                ++out_p;
            }
            pois.osm_id.resize(out_p);
            pois.osm_type.resize(out_p);
            pois.coord.resize(out_p);
            snap.dist_m.resize(out_p);
            anchor_final.resize(out_p);
            pois.tags.swap(tags);       // Pointer auf neue Arrays setzen
            pois.tag_head.swap(head);
        }

        // Zu jedem Tag Liste mit Knoten bauen an denen dieser Tag hängt (für Zugriff zur Laufzeit)
        const CategoryIndex idx = build_category_index(pois, anchor_final, protocol);

        // Zusammenfassung (Zeile beginnt mit "total", wird von bench aus Protokoll gelesen)
        protocol.printf("\ntotal %.1f s: %s nodes, %s directed edges, %s POIs; %s\n", total.seconds(),
                        fmt_count(f.node_count()).c_str(), fmt_count(f.edge_count()).c_str(),
                        fmt_count(pois.size()).c_str(), sr::sys::memory_summary().c_str());

        // Datensatz speichern
        write_dataset(out + ".srd", f, pois, anchor_final, snap.dist_m, idx, protocol);

        // Protokoll schreiben
        std::ofstream(out + ".protocol.txt", std::ios::binary) << protocol.text();
        return 0;

        //Error Handling
    } catch (const std::exception& e) {
        std::fprintf(stderr, "preprocess: error: %s\n", e.what());
        return 1;
    }
}
