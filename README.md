# Routenplaner für Sequenced Route Queries

Kürzeste Routen von A nach B über Zwischenstopps aus Kategorien (z. B. Geldautomat →
Tankstelle → Supermarkt) auf OpenStreetMap-Daten. Vorlage: Eisner & Funke 2012,
*Sequenced Route Queries*. Beschreibung und Ergebnisse: siehe Bachelorarbeit. Rohdaten der Messungen
liegen neben dem Projektordner in `../messungen/` (dorthin schreibt `scripts/run_benchmarks.py`).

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

Der mitgelieferte Ordner `build_rel/` enthält diesen Windows-Build (`*.exe`), die Programme
laufen ohne erneutes Bauen. Unter Linux `build_rel/` vorher löschen (`rm -rf build_rel`), da
CMake den Windows-Cache nicht wiederverwendet, und dann wie oben bauen.

## Daten

`data/` enthält die verwendeten OSM-Extrakte von Geofabrik (Stand 08.06.2026):
`germany-latest.osm.pbf` (Deutschland, Evaluation) und `baden-wuerttemberg-260608.osm.pbf`
(kleineres Beispiel). Die Datensätze (`*.srd`) und Contraction Hierarchies (`*.ch`) sind nicht
enthalten und werden mit `preprocess` und `build_ch` daraus erzeugt (Abschnitte unten). Die
`*.protocol.txt` sind die Protokolle der Läufe für die Evaluation (Knoten-, Kantenzahlen, Build)
zum Abgleich.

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

## Datensätze der Evaluation

Die Messungen (Kapitel 8 der Arbeit, `scripts/run_benchmarks.py`) laufen auf zwei Varianten des
Deutschland-Graphen, beide nur mit den POI-Klassen aus `config/poi_classes.txt` (Klassen der
Vorlage, nötig für die Klassenbits der CH):

- `de_full_classes`: unkomprimiert (`--no-compress`, jeder OSM-Wegpunkt ein Knoten, Graphmodell
  der Vorlage), 34 305 521 Knoten. Haupttabellen, Vergleich mit Eisner & Funke.
- `de_classes`: komprimiert (Standard), 8 523 352 Knoten. Freie Reihenfolge, Regeln, Erzeugung
  der Anfragesätze in `queries/`.

```
# komprimiert (~3 + 2 min, bis ~4,5 GB RAM)
build_rel/apps/preprocess/preprocess --osm data/germany-latest.osm.pbf --out data/de_classes --classes config/poi_classes.txt
build_rel/apps/build_ch/build_ch --data data/de_classes.srd --out data/de_classes.ch --classes config/poi_classes.txt

# unkomprimiert (~4 + 4 min, bis ~12 GB RAM)
build_rel/apps/preprocess/preprocess --osm data/germany-latest.osm.pbf --out data/de_full_classes --classes config/poi_classes.txt --no-compress
build_rel/apps/build_ch/build_ch --data data/de_full_classes.srd --out data/de_full_classes.ch --classes config/poi_classes.txt

# Messplan ausführen (Ergebnisse nach ../messungen/<Zeitstempel>_<plan>/)
python scripts/run_benchmarks.py --plan full
python scripts/run_benchmarks.py --plan rules
python scripts/run_benchmarks.py --plan extra
```

Knoten- und Kantenzahlen müssen mit `data/de_classes.protocol.txt` und
`data/de_full_classes.protocol.txt` übereinstimmen. Zeiten und RAM gemessen auf Ryzen 7 3800X,
16 GB.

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
