# Anfragesätze

Erzeugt mit `bench --generate` nach der Methodik der Vorlage (Eisner & Funke 2012):
Start gleichverteilt über die Knoten, Ziel gleichverteilt unter den Knoten, deren
zeitoptimaler Weg eine Netzdistanz im Fenster hat. Erzeugt auf `data/de_classes.srd`
(komprimiert). Die Koordinaten sind Knoten, die es auch im unkomprimierten Graphen
`data/de_full_classes.srd` gibt (Kompression entfernt nur Knoten vom Grad 2). So
beantworten beide Graphen dieselben Anfragen (gepaarter Vergleich).

| Datei | Anfragen | Fenster | Seed | Befehl |
|---|---|---|---|---|
| de_local_40-50km_seed42.csv | 100 | 40–50 km | 42 | `bench --data data/de_classes.srd --generate 100 --min-km 40 --max-km 50 --seed 42 --gen-out ...` |
| de_nonlocal_400-500km_seed43.csv | 40 | 400–500 km | 43 | `bench --data data/de_classes.srd --generate 40 --min-km 400 --max-km 500 --seed 43 --gen-out ...` |

Teilmengen (die ersten N Zeilen) schreibt `scripts/run_benchmarks.py` je Lauf in den
Messordner, damit jeder Lauf seine exakten Eingaben enthält.
