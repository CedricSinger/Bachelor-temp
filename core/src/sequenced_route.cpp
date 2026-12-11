// Einstieg für alle Verfahren: Anfrage prüfen, Graph wählen, Strategie aufrufen

#include "sr/sequenced_route.hpp"

#include "search_setup.hpp"

#include "sr/ch.hpp"

#include <stdexcept>
#include <string>

namespace sr {

    Route sequenced_route(const Dataset& d, Workspace& ws, const PreparedQuery& q, const SequencedOptions& opt) {
        if (!q.ok()) throw std::invalid_argument("sequenced_route: query has errors");
        if (opt.factor < 2) throw std::invalid_argument("sequenced_route: factor must be at least 2");
        // CH: jeder Stopp braucht Klasse
        if (opt.ch) {
            const ContractionHierarchy& ch = *opt.ch;
            if (ch.metric != q.metric || ch.node_count() != d.node_count())
                throw std::invalid_argument("sequenced_route: ch does not match dataset or metric");
            if (opt.stop_class.size() != q.stop_count())
                throw std::invalid_argument("sequenced_route: ch needs a class for every stop");
            for (uint32_t k = 0; k < q.stop_count(); ++k) {
                if (opt.stop_class[k] >= ch.class_name.size()) throw std::invalid_argument("sequenced_route: unknown class");
                const uint64_t bit = uint64_t(1) << opt.stop_class[k];
                for (uint32_t v : q.stop_nodes[k])
                    if (!(ch.node_class[ch.rank[v]] & bit))
                        throw std::invalid_argument("sequenced_route: stop " + std::to_string(k) + " has nodes outside class " +
                                                    ch.class_name[opt.stop_class[k]]);
            }
        }
        Route best;
        best.metric = q.metric;
        RouteStats st;
        auto run = [&](const auto& g) {
            const detail::SearchSetup setup(d, g, ws, q, opt);
            if (opt.order == OrderStrategy::kSubset) detail::run_subset(setup, best, st);
            else detail::run_layered(setup, best, st);
        };
        if (opt.ch) run(detail::ChGraph(d, *opt.ch));
        else run(detail::PlainGraph(d, q.metric));
        best.stats = std::move(st);
        return best;
    }

    const char* order_strategy_name(OrderStrategy o) {
        switch (o) {
            case OrderStrategy::kEnumerate: return "enum";
            case OrderStrategy::kBound: return "bound";
            case OrderStrategy::kPrefix: return "prefix";
            case OrderStrategy::kSubset: return "subset";
        }
        return "?";
    }

    std::optional<MethodSpec> parse_method_spec(std::string_view text) {
        MethodSpec m;
        if (text.substr(0, 3) == "ch-") {
            m.ch = true;
            text.remove_prefix(3);
        }
        std::string_view base = text, strategy;
        if (const size_t plus = text.find('+'); plus != std::string_view::npos) {
            base = text.substr(0, plus);
            strategy = text.substr(plus + 1);
        }
        if (base == "naive") m.method = Method::kNaive;
        else if (base == "iterative") m.method = Method::kIterative;
        else return std::nullopt;
        if (strategy.empty()) return m;
        for (OrderStrategy o : {OrderStrategy::kEnumerate, OrderStrategy::kBound, OrderStrategy::kPrefix, OrderStrategy::kSubset})
            if (strategy == order_strategy_name(o)) { m.order = o; return m; }
        return std::nullopt;
    }

    std::string method_spec_name(const MethodSpec& m) {
        std::string s = m.ch ? "ch-" : "";
        s += m.method == Method::kNaive ? "naive" : "iterative";
        if (m.order != OrderStrategy::kEnumerate) s += std::string("+") + order_strategy_name(m.order);
        return s;
    }

}  // namespace sr
