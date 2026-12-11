// Laden des Datensatzes und Dataset-Funktionen

#include "sr/dataset.hpp"

#include "sr/binary_io.hpp"

#include <algorithm>
#include <stdexcept>

namespace sr {

    // Liest alle Abschnitte per Name (Reihenfolge in der Datei egal)
    Dataset Dataset::load(const std::string& path) {
        bin::Reader r(path);
        Dataset d;
        // Fehlt ein Abschnitt (ältere preprocess-Version) bricht read mit dessen Namen ab
        d.protocol = r.read_text("protocol");

        d.node_coord = r.read<Coord>("node_coord");
        d.head = r.read<uint32_t>("csr_head");

        // Je Metrik: Abschnitte mit Präfix "time_" bzw. "dist_". kMetricCount = 2, Index m = Wert von sr::Metric (0 = Zeit, 1 = Strecke) wie in preprocess
        for (size_t m = 0; m < kMetricCount; ++m) {
            const std::string prefix = m == size_t(Metric::kTime) ? "time_" : "dist_";
            const auto target = r.read<uint32_t>(prefix + "edge_target");
            const auto weight = r.read<uint32_t>(prefix + "edge_weight");
            if (target.size() != weight.size()) throw std::runtime_error("dataset: edge arrays differ in size");
            MetricGraph& g = d.graphs[m];
            g.edges.resize(target.size());
            // In der Datei Ziel und Gewicht als getrennte Arrays (einfacher für preprocess), beim Laden zu einem Array<Edge> zusammenfügen für MetricGraph
            for (size_t e = 0; e < target.size(); ++e) g.edges[e] = Edge{target[e], weight[e]};
            g.edge_geom = r.read<uint32_t>(prefix + "edge_geom");
        }
        d.seg_length = r.read<uint32_t>("seg_length");
        d.seg_time = r.read<uint32_t>("seg_time");

        d.geom_head = r.read<uint32_t>("geom_head");
        d.geom_coord = r.read<Coord>("geom_coord");
        d.geom_frac = r.read<float>("geom_frac");
        d.geom_frac_ba = r.read<float>("geom_frac_ba");
        d.geom_frac_len = r.read<float>("geom_frac_len");
        d.geom_ends = r.read<SegEnds>("geom_ends");

        d.poi_osm_id = r.read<int64_t>("poi_osm_id");
        d.poi_osm_type = r.read<uint8_t>("poi_osm_type");
        d.poi_coord = r.read<Coord>("poi_coord");
        d.poi_anchor = r.read<uint32_t>("poi_anchor");
        d.poi_snap_m = r.read<float>("poi_snap_m");
        d.poi_tag_head = r.read<uint32_t>("poi_tag_head");
        d.poi_tag = r.read<TagPair>("poi_tag");

        d.dict_head = r.read<uint32_t>("dict_head");
        d.dict_chars = r.read<char>("dict_chars");
        d.dict_sorted = r.read<uint32_t>("dict_sorted");

        // Kategorie-Index: in der Datei idx_*, im Speicher ohne Präfix
        d.kv_pair = r.read<TagPair>("idx_kv_pair");
        d.kv_head = r.read<uint32_t>("idx_kv_head");
        d.kv_node = r.read<uint32_t>("idx_kv_node");
        d.key = r.read<uint32_t>("idx_key");
        d.key_head = r.read<uint32_t>("idx_key_head");
        d.key_node = r.read<uint32_t>("idx_key_node");

        // Größe prüfen: Für CSR-Struktur muss immer gelten:
        // 1. head hat einen Eintrag mehr als Listen 
        // 2. letzter head-Eintrag = Länge des Datenarrays
        // (parallele Arrays müssen gleich lang sein)
        const size_t N = d.node_coord.size(), M = d.graphs[0].edges.size(), S = d.geom_ends.size(), P = d.poi_anchor.size();
        // Bei Verletzung Ausnahme mit Namen der Struktur
        auto require = [&](bool ok, const char* what) {
            if (!ok) throw std::runtime_error(std::string("dataset: inconsistent sizes (") + what + ")");
        };
        require(d.head.size() == N + 1 && d.head.back() == M, "csr_head");
        for (const auto& g : d.graphs) require(g.edges.size() == M && g.edge_geom.size() == M, "edge arrays");  // Beide Metriken verwenden gleichen head, müssen also gleich viele Kanten haben
        require(d.seg_length.size() == S && d.seg_time.size() == 2 * S, "segment arrays");
        require(d.geom_head.size() == S + 1 && d.geom_head.back() == d.geom_coord.size(), "geom_head");
        require(d.geom_frac.size() == d.geom_coord.size() && d.geom_frac_ba.size() == d.geom_coord.size() &&
                d.geom_frac_len.size() == d.geom_coord.size(), "geom_frac");
        require(d.poi_osm_id.size() == P && d.poi_osm_type.size() == P && d.poi_coord.size() == P && d.poi_snap_m.size() == P, "poi arrays");
        require(d.poi_tag_head.size() == P + 1 && d.poi_tag_head.back() == d.poi_tag.size(), "poi_tag_head");
        require(d.dict_sorted.size() + 1 == d.dict_head.size(), "dict");
        require(d.kv_head.size() == d.kv_pair.size() + 1 && d.key_head.size() == d.key.size() + 1, "index");

        d.build_derived();      // node_poi (siehe unten)
        return d;               // Rückgabe per Move bzw. Copy Elision (nicht Kopieren)
    }

    // Abgeleitete Arrays (nicht in der Datei, da billig aus anderen berechenbar), auch von Tests aufgerufen
    void Dataset::build_derived() {
        
        const uint32_t N = node_count(), P = poi_count();
        
        // node_poi: CSR "Knoten -> POIs" per Zählsortierung
        node_poi_head.assign(size_t(N) + 1, 0);
        for (uint32_t p = 0; p < P; ++p)
            if (poi_anchor[p] != kNoNode) ++node_poi_head[poi_anchor[p] + 1];

        for (uint32_t v = 0; v < N; ++v) node_poi_head[v + 1] += node_poi_head[v];
        node_poi.resize(node_poi_head[N]);

        std::vector<uint32_t> fill(node_poi_head.begin(), node_poi_head.end() - 1);
        for (uint32_t p = 0; p < P; ++p)
            if (poi_anchor[p] != kNoNode) node_poi[fill[poi_anchor[p]]++] = p;
    }

    // ID zu String finden per Binärsuche
    std::optional<uint32_t> Dataset::find_string(std::string_view s) const {
        const auto it = std::lower_bound(dict_sorted.begin(), dict_sorted.end(), s,
                                         [&](uint32_t id, std::string_view x) { return str(id) < x; });

        // lower_bound gibt auch bei fehlendem String eine Position aus, daher auf Gleichheit prüfen
        if (it != dict_sorted.end() && str(*it) == s) return *it;
        return std::nullopt;
    }

    // Gibt Knotenliste zu Key-Value Pair per Binärsuche aus ( [begin, end), unbekanntes Paar gibt leeren Bereich aus)
    Dataset::NodeList Dataset::nodelist_kv(uint32_t k, uint32_t v) const {
        const auto it = std::lower_bound(kv_pair.begin(), kv_pair.end(), TagPair{k, v});
        if (it == kv_pair.end() || !(*it == TagPair{k, v})) return {};
        // Index i im Paar-Array = Nummer im CSR kv_head/kv_node
        const size_t i = size_t(it - kv_pair.begin());
        return {kv_node.data() + kv_head[i], kv_node.data() + kv_head[i + 1]};
    }

    // Gleiche Funktion für Key
    Dataset::NodeList Dataset::nodelist_key(uint32_t k) const {
        const auto it = std::lower_bound(key.begin(), key.end(), k);
        if (it == key.end() || *it != k) return {};
        const size_t i = size_t(it - key.begin());
        return {key_node.data() + key_head[i], key_node.data() + key_head[i + 1]};
    }

    // Speicherbilanz je Array (Gruppe, Name, Elemente, Bytes)
    std::vector<Dataset::MemoryItem> Dataset::memory_report() const {
        std::vector<MemoryItem> r;
        // Hilfsfunktion für vector<T>: Elementtyp per decltype ermitteln, Bytes = Anzahl * sizeof(T), gemessen wird size() (Nutzungsdaten)
        auto add = [&](const char* group, const char* name, const auto& v) {
            using T = typename std::decay_t<decltype(v)>::value_type;
            r.push_back({group, name, uint64_t(v.size()), uint64_t(v.size() * sizeof(T))});
        };
        // Gruppen nach Zugriff: "hot path" liest Dijkstra bei jeder Kante, "result" nur Ergebnisaufbereitung, der Rest Filter/Anzeige.
        add("graph (query hot path)", "head", head);
        add("graph (query hot path)", "time: edges {target, weight}", graphs[0].edges);
        add("graph (query hot path)", "dist: edges {target, weight}", graphs[1].edges);
        add("graph (result)", "node_coord", node_coord);
        add("graph (result)", "time: edge_geom", graphs[0].edge_geom);
        add("graph (result)", "dist: edge_geom", graphs[1].edge_geom);
        add("graph (result)", "seg_length", seg_length);
        add("graph (result)", "seg_time", seg_time);
        add("geometry", "geom_head", geom_head);
        add("geometry", "geom_coord", geom_coord);
        add("geometry", "geom_frac", geom_frac);
        add("geometry", "geom_frac_ba", geom_frac_ba);
        add("geometry", "geom_frac_len", geom_frac_len);
        add("geometry", "geom_ends", geom_ends);
        add("category index", "kv_pair", kv_pair);
        add("category index", "kv_head", kv_head);
        add("category index", "kv_node", kv_node);
        add("category index", "key", key);
        add("category index", "key_head", key_head);
        add("category index", "key_node", key_node);
        add("category index", "node_poi_head (built)", node_poi_head);
        add("category index", "node_poi (built)", node_poi);
        add("poi details", "poi_osm_id", poi_osm_id);
        add("poi details", "poi_osm_type", poi_osm_type);
        add("poi details", "poi_coord", poi_coord);
        add("poi details", "poi_anchor", poi_anchor);
        add("poi details", "poi_snap_m", poi_snap_m);
        add("poi details", "poi_tag_head", poi_tag_head);
        add("poi details", "poi_tag", poi_tag);
        add("dictionary", "dict_head", dict_head);
        add("dictionary", "dict_chars", dict_chars);
        add("dictionary", "dict_sorted", dict_sorted);
        return r;
    }

}  // namespace sr
