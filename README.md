# Routenplaner für Sequenced Route Queries

Kürzeste Routen von A nach B über Zwischenstopps aus Kategorien (z. B. Geldautomat →
Tankstelle → Supermarkt) auf OpenStreetMap-Daten. Vorlage: Eisner & Funke 2012,
*Sequenced Route Queries*. Planung und Messergebnisse: `../docs/03_Basis_Klaerungen_und_Plan.md`.

## Aufbau

| Ordner | Inhalt |
|---|---|
| `core/` | Bibliothek: Datensatz laden, Kategorie-Filter, Snapping, Anfragemodell, Workspace, Heap, Referenzverfahren |
| `apps/preprocess/` | OSM-PBF → Datensatzdatei `*.srd` (einziges Programm mit libosmium) |
| `apps/bench/` | Anfragegenerator und Messungen (CSV/JSON) |
| `apps/build_ch/` | Contraction Hierarchy mit Klassenbits (`*.srd` → `*.ch`) |
| `apps/server/` | HTTP-Server für das Frontend |
| `frontend/` | Leaflet-Oberfläche |
| `tests/` | Unit- und Korrektheitstests (u. a. gegen eine Brute-Force-Referenz) |
| `config/poi_exclude.txt` | POI-Ausschlussliste |

## Build (Ubuntu 26.04)

```
bash scripts/install_dependencies.sh            # g++, cmake, git, Boost-Header, nlohmann-json, zlib
cmake -S . -B build_rel                         # Release ist Standard; holt libosmium/protozero per git
cmake --build build_rel -j"$(nproc)"
ctest --test-dir build_rel
```


## Build (Windows, MSYS2 MinGW64)

```
export PATH=/c/msys64/mingw64/bin:$PATH        # Git Bash
cmake -S . -B build_rel -G Ninja                # Release ist Standard
cmake --build build_rel
ctest --test-dir build_rel
```

Die Programme sind statisch gelinkt und laufen ohne MSYS2 im PATH.

## Verwendung

```
# 1. Datensatz erzeugen (BW ~80 s / 0,7 GB RAM, DE ~7 min / 5,5 GB RAM)
build_rel/apps/preprocess/preprocess --osm data/baden-wuerttemberg-260608.osm.pbf --out data/bw

# 2. Server starten, dann http://127.0.0.1:8080 im Browser öffnen
build_rel/apps/server/server --data data/bw.srd --web frontend --port 8080

# 3. Messen
build_rel/apps/bench/bench --data data/bw.srd --info
build_rel/apps/bench/bench --data data/bw.srd --queries ../messungen/b0/bw_queries.csv --route naive,iterative --json out.json
build_rel/apps/bench/bench --data data/de.srd --generate 250 --min-km 40 --max-km 50 --seed 42 --gen-out queries.csv
```

## Tag-Filter

Ein Stopp ist genau ein Tag: `key=value` oder nur `key` (jeder Wert), z. B. `amenity=fuel`
oder `shop`. Kombinationen mehrerer Tags (`&`, `|`) gibt es nicht, wie in der Vorlage ist
ein Stopp ein POI-Typ.

## API (`apps/server`)

```
POST /api/route   { "start": [lat, lon], "target": [lat, lon],
                    "stops": [ {"id": "a", "filter": "amenity=atm"}, ... ],
                    "rules": "chain",                 // feste Reihenfolge (Basis)
                    "method": "iterative" | "naive", "d_start_s": 600 }
                  -> ok, errors, warnings, found, time_s, length_km,
                     legs (GeoJSON je Abschnitt), visits (POI je Stopp), stats
GET  /api/pois?filter=amenity%3Dfuel&bbox=latMin,lonMin,latMax,lonMax  -> GeoJSON
GET  /api/info    -> Datensatz, Größen, Bounding Box, Build
```

Der Server bearbeitet eine Anfrage nach der anderen mit einem Workspace.
