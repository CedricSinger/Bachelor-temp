#pragma once
// Kategorie-Index bauen und Datensatzdatei schreiben

#include "compress.hpp"
#include "protocol.hpp"
#include "snap.hpp"
#include "work_graph.hpp"

#include <string>
#include <vector>

namespace sr::prep {

    // Tag -> Knoten mit passendem POI (je Paar und je Key)
    struct CategoryIndex {
        std::vector<TagPair> kv_pair;
        std::vector<uint32_t> kv_head, kv_node;
        std::vector<uint32_t> key, key_head, key_node;
    };

    CategoryIndex build_category_index(const PoiSet& pois, const std::vector<uint32_t>& anchor_final,
                                       Protocol& proto);

    // Alle Arrays als benannte Abschnitte schreiben
    void write_dataset(const std::string& path, const FinalGraph& f, const PoiSet& pois,
                       const std::vector<uint32_t>& anchor_final, const std::vector<float>& snap_dist,
                       const CategoryIndex& idx, Protocol& proto);

}  // namespace sr::prep
