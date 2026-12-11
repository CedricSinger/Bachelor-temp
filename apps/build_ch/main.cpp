// build_ch: baut die Contraction Hierarchy eines Datensatzes mit den Klassenbits der POI-Klassen

#include "sr/ch.hpp"
#include "sr/dataset.hpp"
#include "sr/run_header.hpp"
#include "sr/system_info.hpp"
#include "sr/tag_filter.hpp"

#include <cstdio>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>
#include <vector>

int main(int argc, char* argv[]) {
    sr::print_run_header(stdout, "build_ch");
    std::string data, out, classes_path = "config/poi_classes.txt";
    sr::Metric metric = sr::Metric::kTime;
    for (int i = 1; i < argc; ++i) {
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
        const char* a = argv[i];
        const char* v = nullptr;
        if (!std::strcmp(a, "--data") && (v = next())) data = v;
        else if (!std::strcmp(a, "--out") && (v = next())) out = v;
        else if (!std::strcmp(a, "--classes") && (v = next())) classes_path = v;
        else if (!std::strcmp(a, "--metric") && (v = next()) && (!std::strcmp(v, "time") || !std::strcmp(v, "distance")))
            metric = !std::strcmp(v, "time") ? sr::Metric::kTime : sr::Metric::kDistance;
        else { data.clear(); break; }
    }
    if (data.empty() || out.empty()) {
        std::fprintf(stderr, "usage: build_ch --data FILE.srd --out FILE.ch [--classes FILE] [--metric time|distance]\n");
        return 1;
    }
    try {
        sr::sys::Timer total;
        const sr::Dataset d = sr::Dataset::load(data);
        // Klassen laden
        const std::vector<sr::PoiClass> classes = sr::load_poi_classes(classes_path);
        std::vector<std::vector<uint32_t>> class_nodes;
        std::string sizes;
        //Knoten aller Klassen in class_nodes speichern, Index der Klasse ergibt Bit für Klassenmaske
        for (const sr::PoiClass& c : classes) {
            const sr::ParsedFilter pf = sr::parse_tag_filter(d, c.filter);
            if (!pf.ok()) throw std::runtime_error("class " + c.name + ": " + pf.error);
            class_nodes.push_back(sr::evaluate_filter(d, pf.filter));
            sizes += (sizes.empty() ? "" : ", ") + c.name + " " + std::to_string(class_nodes.back().size());
        }
        std::printf("classes (nodes): %s\n", sizes.c_str());

        sr::ChBuildStats st;
        sr::ContractionHierarchy ch = sr::build_ch(d, metric, class_nodes, st);
        for (const sr::PoiClass& c : classes) { ch.class_name.push_back(c.name); ch.class_filter.push_back(c.filter); }
        ch.write(out);

        std::printf("contraction %.1f s: %u nodes, %llu original edges, %llu ch edges (%llu up, %llu down), %llu shortcuts, "
                    "%llu edges removed, %.1f witness nodes settled per node\n",
                    st.order_s, d.node_count(), (unsigned long long)d.edge_count(), (unsigned long long)ch.edge_count(),
                    (unsigned long long)ch.up.size(), (unsigned long long)ch.down.size(), (unsigned long long)st.shortcuts,
                    (unsigned long long)st.removed_edges, double(st.witness_settled) / d.node_count());
        std::printf("total %.1f s; %s; wrote %s\n", total.seconds(), sr::sys::memory_summary().c_str(), out.c_str());
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "build_ch: error: %s\n", e.what());
        return 1;
    }
}
