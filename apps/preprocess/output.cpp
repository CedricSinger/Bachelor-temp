#include "output.hpp"

#include "sr/binary_io.hpp"
#include "sr/system_info.hpp"

#include <algorithm>

namespace sr::prep {

    // Kategorie-Index: Tripel sammeln, sortieren, Duplikate entfernen, CSR
    CategoryIndex build_category_index(const PoiSet& pois, const std::vector<uint32_t>& anchor_final,
                                       Protocol& proto) {
        sr::sys::Timer t;
        CategoryIndex idx;


        struct KV { uint32_t key, value, node; };
        std::vector<KV> kv;
        kv.reserve(pois.tags.size());
        for (uint32_t p = 0; p < pois.size(); ++p) {
            if (anchor_final[p] == kNoNode) continue;
            for (uint32_t k = pois.tag_head[p]; k < pois.tag_head[p + 1]; ++k)
                kv.push_back({pois.tags[k].key, pois.tags[k].value, anchor_final[p]});
        }
        std::sort(kv.begin(), kv.end(), [](const KV& a, const KV& b) {
            if (a.key != b.key) return a.key < b.key;
            return a.value != b.value ? a.value < b.value : a.node < b.node;
        });
        kv.erase(std::unique(kv.begin(), kv.end(), [](const KV& a, const KV& b) {
                     return a.key == b.key && a.value == b.value && a.node == b.node;
                 }), kv.end());
        for (size_t i = 0; i < kv.size(); ++i) {
            if (i == 0 || kv[i].key != kv[i - 1].key || kv[i].value != kv[i - 1].value) {
                idx.kv_pair.push_back({kv[i].key, kv[i].value});
                idx.kv_head.push_back(uint32_t(idx.kv_node.size()));
            }
            idx.kv_node.push_back(kv[i].node);
        }
        idx.kv_head.push_back(uint32_t(idx.kv_node.size()));


        // Nur Keys (eigene Listen statt Vereinigung zur Laufzeit)
        struct KN { uint32_t key, node; };
        std::vector<KN> kn;
        kn.reserve(kv.size());
        for (const KV& e : kv) kn.push_back({e.key, e.node});
        std::vector<KV>().swap(kv);
        std::sort(kn.begin(), kn.end(), [](const KN& a, const KN& b) {
            return a.key != b.key ? a.key < b.key : a.node < b.node;
        });
        kn.erase(std::unique(kn.begin(), kn.end(), [](const KN& a, const KN& b) {
                     return a.key == b.key && a.node == b.node;
                 }), kn.end());
        for (size_t i = 0; i < kn.size(); ++i) {
            if (i == 0 || kn[i].key != kn[i - 1].key) {
                idx.key.push_back(kn[i].key);
                idx.key_head.push_back(uint32_t(idx.key_node.size()));
            }
            idx.key_node.push_back(kn[i].node);
        }
        idx.key_head.push_back(uint32_t(idx.key_node.size()));

        proto.stage("K3 category index", t.seconds(), {});
        return idx;
    }

    void write_dataset(const std::string& path, const FinalGraph& f, const PoiSet& pois,
                       const std::vector<uint32_t>& anchor_final, const std::vector<float>& snap_dist,
                       const CategoryIndex& idx, Protocol& proto) {
        sr::sys::Timer t;

        // Dictionary
        std::vector<uint32_t> dict_head;
        std::vector<char> dict_chars;
        pois.dict.export_to(dict_head, dict_chars);
        // IDs nach Text sortiert (Binärsuche in core)
        std::vector<uint32_t> dict_sorted(dict_head.size() - 1);
        for (uint32_t i = 0; i < dict_sorted.size(); ++i) dict_sorted[i] = i;
        std::sort(dict_sorted.begin(), dict_sorted.end(), [&](uint32_t x, uint32_t y) {
            return pois.dict.at(x) < pois.dict.at(y);
        });

        // Abschnitte anmelden und schreiben
        sr::bin::Writer w;
        w.add("node_coord", f.coord);
        w.add("csr_head", f.head);
        w.add("time_edge_target", f.target);
        w.add("time_edge_weight", f.weight[0]);
        w.add("time_edge_geom", f.geom_ref[0]);
        w.add("dist_edge_target", f.target);
        w.add("dist_edge_weight", f.weight[1]);
        w.add("dist_edge_geom", f.geom_ref[1]);
        w.add("seg_length", f.seg_length);
        w.add("seg_time", f.seg_time);
        w.add("geom_head", f.geom_head);
        w.add("geom_coord", f.geom_coord);
        w.add("geom_frac", f.geom_frac);
        w.add("geom_frac_ba", f.geom_frac_ba);
        w.add("geom_frac_len", f.geom_frac_len);
        w.add("geom_ends", f.geom_ends);
        w.add("poi_osm_id", pois.osm_id);
        w.add("poi_osm_type", pois.osm_type);
        w.add("poi_coord", pois.coord);
        w.add("poi_anchor", anchor_final);
        w.add("poi_snap_m", snap_dist);
        w.add("poi_tag_head", pois.tag_head);
        w.add("poi_tag", pois.tags);
        w.add("dict_head", dict_head);
        w.add("dict_chars", dict_chars);
        w.add("dict_sorted", dict_sorted);
        w.add("idx_kv_pair", idx.kv_pair);
        w.add("idx_kv_head", idx.kv_head);
        w.add("idx_kv_node", idx.kv_node);
        w.add("idx_key", idx.key);
        w.add("idx_key_head", idx.key_head);
        w.add("idx_key_node", idx.key_node);
        const std::string proto_text = proto.text();       // Kopie, add speichert nur Zeiger
        w.add_text("protocol", proto_text);
        w.write(path);
        proto.stage("V1 dataset file", t.seconds(), {});
    }

}  // namespace sr::prep
