#pragma once

#ifndef LYRA_PRIVATE_RENDERING_RENDER_FEATURE_GRAPH_H
#define LYRA_PRIVATE_RENDERING_RENDER_FEATURE_GRAPH_H

#include <Lyra/Rendering/RenderFeature.h>

namespace lyra
{
    /**
     * @brief Internal dependency graph helper for resolving RenderFeature execution order
     *        and sorting RenderEvent hooks topologically.
     */
    struct RenderFeatureGraph
    {
        HashMap<const RenderFeature*, usize> ptr_to_idx;
        HashMap<StringView, usize>           all_by_name;
        HashMap<StringView, usize>           active_by_name;
        HashMap<StringView, Vector<usize>>   producers;
        Vector<Vector<usize>>                adj;
        Vector<usize>                        in_degree;
        usize                                active_count = 0;

        explicit RenderFeatureGraph(usize count)
            : adj(count), in_degree(count, 0) {}

        void add_edge(usize u, usize v)
        {
            if (u == v) {
                return;
            }
            auto& edges = adj[u];
            if (std::find(edges.begin(), edges.end(), v) == edges.end()) {
                edges.push_back(v);
                ++in_degree[v];
            }
        }

        Result<void> collect_active_features(const Vector<Own<RenderFeature>>& features, const RendererCapabilities* caps)
        {
            for (usize i = 0; i < features.size(); ++i) {
                const auto& f = features[i];
                if (!f) {
                    continue;
                }
                ptr_to_idx[f.get()] = i;
                if (!all_by_name.emplace(f->get_name(), i).second) {
                    return make_unexpected("duplicate render feature name '{}'", f->get_name());
                }
                if (!f->enabled) {
                    continue;
                }

                ++active_count;
                active_by_name.emplace(f->get_name(), i);

                if (caps) {
                    const auto req_caps = f->required_capabilities();
                    if ((caps->features.value & req_caps.value) != req_caps.value) {
                        return make_unexpected("feature '{}' requires unsupported renderer capabilities", f->get_name());
                    }
                    const auto req_prims = f->required_primitives();
                    if ((caps->supported_primitives.value & req_prims.value) != req_prims.value) {
                        return make_unexpected("feature '{}' requires unsupported primitive support", f->get_name());
                    }
                }

                for (StringView res : f->produced_resources()) {
                    auto& res_producers = producers[res];
                    if (!res_producers.empty()) {
                        return make_unexpected(
                            "resource '{}' has multiple enabled producers ('{}' and '{}')",
                            res,
                            features[res_producers[0]]->get_name(),
                            f->get_name());
                    }
                    res_producers.push_back(i);
                }
            }
            return {};
        }

        Result<void> build_dependency_edges(const Vector<Own<RenderFeature>>& features)
        {
            for (usize i = 0; i < features.size(); ++i) {
                const auto& f = features[i];
                if (!f || !f->enabled) {
                    continue;
                }

                for (StringView req : f->required_features()) {
                    auto active_it = active_by_name.find(req);
                    if (active_it == active_by_name.end()) {
                        if (all_by_name.find(req) != all_by_name.end()) {
                            return make_unexpected("feature '{}' requires feature '{}' which is disabled", f->get_name(), req);
                        }
                        return make_unexpected("feature '{}' requires feature '{}' which is not registered", f->get_name(), req);
                    }
                    add_edge(active_it->second, i);
                }

                for (StringView opt : f->optional_features()) {
                    if (auto it = active_by_name.find(opt); it != active_by_name.end()) {
                        add_edge(it->second, i);
                    }
                }

                for (StringView res : f->required_resources()) {
                    auto prod_it = producers.find(res);
                    if (prod_it == producers.end() || prod_it->second.empty()) {
                        return make_unexpected("feature '{}' requires resource '{}' which has no enabled producer", f->get_name(), res);
                    }
                    for (usize p : prod_it->second) {
                        add_edge(p, i);
                    }
                }

                for (StringView res : f->optional_resources()) {
                    if (auto prod_it = producers.find(res); prod_it != producers.end()) {
                        for (usize p : prod_it->second) {
                            add_edge(p, i);
                        }
                    }
                }
            }
            return {};
        }

        Result<void> topological_sort(const Vector<Own<RenderFeature>>& features, Vector<usize>& resolved_order)
        {
            // kahn's topological sort over active features (registration index breaks ties)
            std::priority_queue<usize, Vector<usize>, std::greater<usize>> ready;
            for (usize i = 0; i < features.size(); ++i) {
                if (features[i] && features[i]->enabled && in_degree[i] == 0) {
                    ready.push(i);
                }
            }

            while (!ready.empty()) {
                const usize u = ready.top();
                ready.pop();
                resolved_order.push_back(u);
                for (usize v : adj[u]) {
                    if (--in_degree[v] == 0) {
                        ready.push(v);
                    }
                }
            }

            if (resolved_order.size() != active_count) {
                resolved_order.clear();
                return make_unexpected("cyclic dependency detected among enabled render features");
            }
            return {};
        }

        Vector<Vector<bool>> compute_reachability(const Vector<usize>& resolved_order) const
        {
            const usize          count = adj.size();
            Vector<Vector<bool>> reach(count, Vector<bool>(count, false));
            for (usize u : resolved_order) {
                for (usize v : adj[u]) {
                    reach[u][v] = true;
                    for (usize anc = 0; anc < count; ++anc) {
                        if (reach[anc][u]) {
                            reach[anc][v] = true;
                        }
                    }
                }
            }
            return reach;
        }

        void sort_event_hooks(Vector<RenderFeatureSet::RenderEventHook>& hooks, const Vector<Vector<bool>>& reach) const
        {
            const usize hcount = hooks.size();
            if (hcount <= 1) {
                return;
            }

            Vector<usize>         h_in_degree(hcount, 0);
            Vector<Vector<usize>> h_adj(hcount);
            for (usize a = 0; a < hcount; ++a) {
                if (!hooks[a].owner) {
                    continue;
                }
                auto it_a = ptr_to_idx.find(hooks[a].owner);
                if (it_a == ptr_to_idx.end()) {
                    continue;
                }
                const usize idx_a = it_a->second;

                for (usize b = 0; b < hcount; ++b) {
                    if (a == b || !hooks[b].owner) {
                        continue;
                    }
                    auto it_b = ptr_to_idx.find(hooks[b].owner);
                    if (it_b == ptr_to_idx.end()) {
                        continue;
                    }
                    if (reach[idx_a][it_b->second]) {
                        h_adj[a].push_back(b);
                        ++h_in_degree[b];
                    }
                }
            }

            auto cmp = [&](usize a, usize b) {
                if (hooks[a].priority != hooks[b].priority) {
                    return hooks[a].priority > hooks[b].priority;
                }
                return hooks[a].order > hooks[b].order;
            };
            std::priority_queue<usize, Vector<usize>, decltype(cmp)> h_ready(cmp);
            for (usize i = 0; i < hcount; ++i) {
                if (h_in_degree[i] == 0) {
                    h_ready.push(i);
                }
            }

            Vector<RenderFeatureSet::RenderEventHook> sorted_hooks;
            sorted_hooks.reserve(hcount);
            while (!h_ready.empty()) {
                const usize u = h_ready.top();
                h_ready.pop();
                sorted_hooks.push_back(std::move(hooks[u]));
                for (usize v : h_adj[u]) {
                    if (--h_in_degree[v] == 0) {
                        h_ready.push(v);
                    }
                }
            }
            hooks = std::move(sorted_hooks);
        }
    };

} // namespace lyra

#endif // LYRA_PRIVATE_RENDERING_RENDER_FEATURE_GRAPH_H
