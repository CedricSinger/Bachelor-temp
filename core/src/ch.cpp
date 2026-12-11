#include "sr/ch.hpp"

#include "sr/binary_io.hpp"

#include <sstream>
#include <stdexcept>

namespace sr {

    namespace {
        // Zeilen eines Textabschnitts
        std::vector<std::string> split_lines(const std::string& s) {
            std::vector<std::string> out;
            std::istringstream in(s);
            for (std::string line; std::getline(in, line);) out.push_back(line);
            return out;
        }
        std::string join_lines(const std::vector<std::string>& v) {
            std::string s;
            for (const auto& x : v) s += x + "\n";
            return s;
        }
    }  // namespace

    std::optional<uint32_t> ContractionHierarchy::find_class(std::string_view name_or_filter) const {
        for (uint32_t c = 0; c < class_name.size(); ++c)
            if (class_name[c] == name_or_filter || class_filter[c] == name_or_filter) return c;
        return std::nullopt;
    }

    void ContractionHierarchy::write(const std::string& path) const {
        bin::Writer w;
        w.add_text("meta", meta);
        w.add_text("class_name", join_lines(class_name));
        w.add_text("class_filter", join_lines(class_filter));
        w.add("rank", rank);
        w.add("up_head", up_head);
        w.add("up", up);
        w.add("up_mid", up_mid);
        w.add("down_head", down_head);
        w.add("down", down);
        w.add("down_mid", down_mid);
        w.add("down_mask", down_mask);
        w.add("node_class", node_class);
        w.write(path);
    }

    ContractionHierarchy ContractionHierarchy::load(const std::string& path, const Dataset& d) {
        bin::Reader r(path);
        ContractionHierarchy ch;
        ch.meta = r.read_text("meta");
        if (ch.meta.find("format=sr-ch-1\n") == std::string::npos)
            throw std::runtime_error("ch '" + path + "' has an unknown format; run build_ch again");
        ch.metric = ch.meta.find("metric=distance\n") != std::string::npos ? Metric::kDistance : Metric::kTime;
        ch.class_name = split_lines(r.read_text("class_name"));
        ch.class_filter = split_lines(r.read_text("class_filter"));
        ch.rank = r.read<uint32_t>("rank");
        ch.up_head = r.read<uint32_t>("up_head");
        ch.up = r.read<Edge>("up");
        ch.up_mid = r.read<uint32_t>("up_mid");
        ch.down_head = r.read<uint32_t>("down_head");
        ch.down = r.read<Edge>("down");
        ch.down_mid = r.read<uint32_t>("down_mid");
        ch.down_mask = r.read<uint64_t>("down_mask");
        ch.node_class = r.read<uint64_t>("node_class");
        // Passt CH zum Datensatz?
        const std::string edges = "dataset_edges=" + std::to_string(d.edge_count()) + "\n";
        const size_t n = ch.rank.size();
        if (n != d.node_count() || ch.meta.find(edges) == std::string::npos)
            throw std::runtime_error("ch '" + path + "' was built for another dataset");
        if (ch.up_head.size() != n + 1 || ch.up_head.back() != ch.up.size() || ch.up_mid.size() != ch.up.size() ||
            ch.down_head.size() != n + 1 || ch.down_head.back() != ch.down.size() || ch.down_mid.size() != ch.down.size() ||
            ch.down_mask.size() != ch.down.size() || ch.node_class.size() != n || ch.class_name.size() != ch.class_filter.size())
            throw std::runtime_error("ch '" + path + "': inconsistent sizes");
        ch.build_derived();
        // Dateifelder freigeben (Anfrage liest nur arc_*)
        for (auto* v : {&ch.up_head, &ch.up_mid, &ch.down_head, &ch.down_mid}) std::vector<uint32_t>().swap(*v);
        std::vector<Edge>().swap(ch.up);
        std::vector<Edge>().swap(ch.down);
        std::vector<uint64_t>().swap(ch.down_mask);
        return ch;
    }

    void ContractionHierarchy::build_derived() {
        const uint32_t n = node_count();
        node_of.assign(n, kNoNode);
        for (uint32_t v = 0; v < n; ++v) node_of[rank[v]] = v;
        arc_range.resize(n + 1);
        arc.clear();
        arc.reserve(up.size() + down.size());
        arc_mid.clear();
        arc_mid.reserve(up.size() + down.size());
        for (uint32_t r = 0; r < n; ++r) {
            arc_range[r].first = uint32_t(arc.size());
            for (uint32_t e = up_head[r]; e < up_head[r + 1]; ++e) { arc.push_back({up[e].target, up[e].weight, 0}); arc_mid.push_back(up_mid[e]); }
            arc_range[r].split = uint32_t(arc.size());
            for (uint32_t e = down_head[r]; e < down_head[r + 1]; ++e) {
                arc.push_back({down[e].target, down[e].weight, down_mask[e]});
                arc_mid.push_back(down_mid[e]);
            }
        }
        arc_range[n] = {uint32_t(arc.size()), uint32_t(arc.size())};
        down_in_head.assign(n + 1, 0);
        for (const Edge& e : down) ++down_in_head[e.target + 1];
        for (uint32_t r = 0; r < n; ++r) down_in_head[r + 1] += down_in_head[r];
        down_in.resize(down.size());
        std::vector<uint32_t> fill(down_in_head.begin(), down_in_head.end() - 1);
        for (uint32_t u = 0; u < n; ++u)
            for (uint32_t e = down_head[u]; e < down_head[u + 1]; ++e) down_in[fill[down[e].target]++] = Edge{u, down[e].weight};
    }

}  // namespace sr
