#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/UISystem/Widgets/UIIcons.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/Rendering/RenderFeatureGraph.h>

using namespace lyra;

static bool contains_name(const Vector<StringView>& list, StringView target)
{
    return std::find(list.begin(), list.end(), target) != list.end();
}

static bool has_other_enabled_producer(const Vector<Own<RenderFeature>>& features, usize excluded_idx, StringView resource)
{
    for (usize j = 0; j < features.size(); ++j) {
        if (j == excluded_idx || !features[j] || !features[j]->enabled) {
            continue;
        }
        if (contains_name(features[j]->produced_resources(), resource)) {
            return true;
        }
    }
    return false;
}

static void invoke_feature_set_event(void* user_data, RenderEvent event, const RenderFrameContext& ctx)
{
    if (auto set = static_cast<const RenderFeatureSet*>(user_data)) {
        set->invoke(event, ctx);
    }
}

bool RenderFeatureSet::try_init_feature(RenderFeature& feature)
{
    feature.set_system_resources(system_resources);
    if (initialized && feature.enabled && !feature.initialized) {
        feature.initialized = feature.init(init_ctx);
    }
    return feature.initialized;
}

usize RenderFeatureSet::find_feature_index(StringView name) const
{
    for (usize i = 0; i < features.size(); ++i) {
        if (features[i] && features[i]->get_name() == name) {
            return i;
        }
    }
    return features.size();
}

void RenderFeatureSet::init(const RenderInitContext& ctx)
{
    init_ctx = ctx;
    if (ctx.system_resources) {
        system_resources          = *ctx.system_resources;
        init_ctx.system_resources = &system_resources;
    } else {
        system_resources = {};
    }
    initialized = true;

    if (resolve()) {
        for (usize idx : resolved_order) {
            if (features[idx]) {
                try_init_feature(*features[idx]);
            }
        }
    }
}

void RenderFeatureSet::shutdown()
{
    for (auto& feature : features) {
        if (!feature || !feature->initialized) {
            continue;
        }
        feature->shutdown();
        feature->initialized = false;
    }
    features.clear();
    for (auto& hook_list : event_hooks) {
        hook_list.clear();
    }
    next_hook_order = 0;
    frame_cpu_arena.destroy();
    initialized    = false;
    resolved_valid = true;
}

void RenderFeatureSet::resize(uint width, uint height)
{
    for (auto& feature : features) {
        if (feature) {
            feature->resize(width, height);
        }
    }
}

RenderFeature* RenderFeatureSet::register_feature(Own<RenderFeature> feature)
{
    if (!feature) {
        return nullptr;
    }

    RenderFeature* ptr         = feature.get();
    const uint     start_order = next_hook_order;
    try_init_feature(*ptr);
    ptr->bind(*this);

    for (auto& list : event_hooks) {
        for (auto& hook : list) {
            if (hook.order >= start_order && hook.owner == nullptr) {
                hook.owner = ptr;
            }
        }
    }
    features.push_back(std::move(feature));
    return ptr;
}

RenderFeature* RenderFeatureSet::find_feature(StringView name)
{
    const usize idx = find_feature_index(name);
    return idx < features.size() ? features[idx].get() : nullptr;
}

const RenderFeature* RenderFeatureSet::find_feature(StringView name) const
{
    const usize idx = find_feature_index(name);
    return idx < features.size() ? features[idx].get() : nullptr;
}

void RenderFeatureSet::add_hook(RenderEvent event, RenderEventCallback callback, int priority, const bool* enabled, const bool* initialized_flag, const RenderFeature* owner)
{
    const auto idx = static_cast<usize>(event);
    if (idx >= EVENT_COUNT) {
        return;
    }

    auto& list = event_hooks[idx];
    list.push_back(RenderEventHook{
        .callback    = std::move(callback),
        .priority    = priority,
        .order       = next_hook_order++,
        .enabled     = enabled,
        .initialized = initialized_flag,
        .owner       = owner,
    });

    std::stable_sort(list.begin(), list.end(), [](const RenderEventHook& a, const RenderEventHook& b) {
        if (a.priority != b.priority) {
            return a.priority < b.priority;
        }
        return a.order < b.order;
    });
}

RenderFrameContext RenderFeatureSet::prepare_context(const RenderFrameContext& ctx, Services& frame_data)
{
    frame_cpu_arena.reset();
    if (auto targets = frame_cpu_arena.allocate<SceneTargets>(SceneTargets{ctx.color_target, ctx.depth_target})) {
        frame_data.set(*targets);
    }

    RenderFrameContext exec_ctx = ctx;
    exec_ctx.frame_data         = ctx.frame_data ? ctx.frame_data : &frame_data;
    exec_ctx.frame_arena        = ctx.frame_arena ? ctx.frame_arena : &frame_cpu_arena;
    exec_ctx.invoke_event       = &invoke_feature_set_event;
    exec_ctx.event_user_data    = this;
    return exec_ctx;
}

void RenderFeatureSet::invoke(RenderEvent event, const RenderFrameContext& ctx) const
{
    if (!resolved_valid) {
        return;
    }

    const auto idx = static_cast<usize>(event);
    if (idx >= EVENT_COUNT) {
        return;
    }

    for (const auto& hook : event_hooks[idx]) {
        if (hook.enabled && !*hook.enabled) {
            continue;
        }
        if (initialized && hook.initialized && !*hook.initialized) {
            continue;
        }
        hook.callback(ctx);
    }
}

void RenderFeatureSet::inspect()
{
    if (features.empty()) {
        return;
    }

    ui::section("Render Features", LYRA_ICON_SETTINGS, [&]() {
        for (auto& feature : features) {
            if (!feature) {
                continue;
            }
            String label(feature->get_name());
            bool   desired = feature->enabled;
            ui::properties([&]() {
                ui::toggle(label.c_str(), desired);
            });
            if (desired != feature->enabled) {
                (void)set_feature_enabled(feature->get_name(), desired);
            }
            if (!feature->enabled) {
                continue;
            }
            if (try_init_feature(*feature)) {
                feature->inspect();
            }
        }
    });
}

Result<void> RenderFeatureSet::configure(const TOML& config)
{
    auto features_tbl = config["features"].as_table();
    if (!features_tbl) {
        return resolve();
    }

    for (const auto& [key, val] : *features_tbl) {
        auto ftbl = val.as_table();
        if (!ftbl) {
            return make_unexpected("feature '{}' configuration must be a TOML table", key.str());
        }

        RenderFeature* feature = find_feature(key.str());
        if (!feature) {
            continue;
        }

        feature->set_system_resources(system_resources);
        if (!feature->configure(*ftbl)) {
            return make_unexpected("failed to configure feature '{}'", key.str());
        }
        if (initialized && feature->enabled && !try_init_feature(*feature)) {
            return make_unexpected("failed to initialize feature '{}' after configuration", key.str());
        }
    }
    return resolve();
}

void RenderFeatureSet::serialize(TOML& out) const
{
    if (features.empty()) {
        return;
    }

    TOML features_tbl;
    for (const auto& feature : features) {
        if (!feature) {
            continue;
        }
        features_tbl.insert_or_assign(String(feature->get_name()), feature->serialize());
    }
    out.insert_or_assign("features", std::move(features_tbl));
}

void RenderFeatureSet::describe(TOML& out) const
{
    if (features.empty()) {
        return;
    }

    TOML features_tbl;
    for (const auto& feature : features) {
        if (!feature) {
            continue;
        }
        TOML desc = feature->describe();
        if (!desc.empty()) {
            features_tbl.insert_or_assign(String(feature->get_name()), std::move(desc));
        }
    }
    if (!features_tbl.empty()) {
        out.insert_or_assign("features", std::move(features_tbl));
    }
}

Result<void> RenderFeatureSet::resolve(const RendererCapabilities* capabilities)
{
    if (capabilities) {
        last_capabilities = *capabilities;
        has_capabilities  = true;
    }
    const RendererCapabilities* caps = capabilities ? capabilities : (has_capabilities ? &last_capabilities : nullptr);

    const usize count = features.size();
    resolved_order.clear();
    resolved_valid = false;
    if (count == 0) {
        resolved_valid = true;
        return {};
    }

    RenderFeatureGraph graph(count);
    if (auto res = graph.collect_active_features(features, caps); !res) {
        return res;
    }
    if (auto res = graph.build_dependency_edges(features); !res) {
        return res;
    }
    if (auto res = graph.topological_sort(features, resolved_order); !res) {
        return res;
    }

    const auto reach = graph.compute_reachability(resolved_order);
    for (auto& hooks : event_hooks) {
        graph.sort_event_hooks(hooks, reach);
    }

    resolved_valid = true;
    return {};
}

Vector<usize> RenderFeatureSet::find_direct_dependents(usize disabled_idx) const
{
    Vector<usize>    deps;
    const StringView disabled_name     = features[disabled_idx]->get_name();
    const auto       disabled_produced = features[disabled_idx]->produced_resources();

    for (usize i = 0; i < features.size(); ++i) {
        if (i == disabled_idx || !features[i] || !features[i]->enabled) {
            continue;
        }
        if (contains_name(features[i]->required_features(), disabled_name)) {
            deps.push_back(i);
            continue;
        }
        for (StringView req_res : features[i]->required_resources()) {
            if (contains_name(disabled_produced, req_res) && !has_other_enabled_producer(features, disabled_idx, req_res)) {
                deps.push_back(i);
                break;
            }
        }
    }
    return deps;
}

Result<void> RenderFeatureSet::enable_feature(usize target_idx, bool cascade)
{
    if (!cascade) {
        features[target_idx]->enabled = true;
    } else {
        Vector<usize> stack{target_idx};
        Vector<bool>  visited(features.size(), false);
        visited[target_idx] = true;

        while (!stack.empty()) {
            const usize cur = stack.back();
            stack.pop_back();
            features[cur]->enabled = true;

            for (StringView req : features[cur]->required_features()) {
                const usize req_idx = find_feature_index(req);
                if (req_idx >= features.size()) {
                    return make_unexpected("feature '{}' requires feature '{}' which is not registered", features[cur]->get_name(), req);
                }
                if (!visited[req_idx]) {
                    visited[req_idx] = true;
                    stack.push_back(req_idx);
                }
            }
        }
    }

    if (auto res = resolve(); !res) {
        return res;
    }

    if (initialized) {
        for (usize idx : resolved_order) {
            if (features[idx]) {
                try_init_feature(*features[idx]);
            }
        }
    }
    return {};
}

Result<void> RenderFeatureSet::disable_feature(usize target_idx, bool cascade)
{
    if (!cascade) {
        auto deps = find_direct_dependents(target_idx);
        if (!deps.empty()) {
            return make_unexpected("cannot disable feature '{}': required by '{}'", features[target_idx]->get_name(), features[deps[0]]->get_name());
        }
        features[target_idx]->enabled = false;
        return resolve();
    }

    Vector<usize> queue{target_idx};
    while (!queue.empty()) {
        const usize cur = queue.back();
        queue.pop_back();
        if (!features[cur]->enabled) {
            continue;
        }
        features[cur]->enabled = false;
        for (usize dep : find_direct_dependents(cur)) {
            queue.push_back(dep);
        }
    }
    return resolve();
}

bool RenderFeatureSet::is_feature_available(StringView name, const RendererCapabilities* capabilities) const
{
    const usize idx = find_feature_index(name);
    if (idx >= features.size() || !features[idx]) {
        return false;
    }

    const RenderFeature&        feature = *features[idx];
    const RendererCapabilities* caps    = capabilities ? capabilities : (has_capabilities ? &last_capabilities : nullptr);
    if (caps) {
        const auto req_caps = feature.required_capabilities();
        if ((caps->features.value & req_caps.value) != req_caps.value) {
            return false;
        }
        const auto req_prims = feature.required_primitives();
        if ((caps->supported_primitives.value & req_prims.value) != req_prims.value) {
            return false;
        }
    }

    for (StringView req : feature.required_features()) {
        if (find_feature_index(req) >= features.size()) {
            return false;
        }
    }

    for (StringView req_res : feature.required_resources()) {
        if (!has_other_enabled_producer(features, idx, req_res)) {
            // Check if any registered feature (even if currently disabled) can produce it.
            bool any_producer = false;
            for (usize j = 0; j < features.size(); ++j) {
                if (j != idx && features[j] && contains_name(features[j]->produced_resources(), req_res)) {
                    any_producer = true;
                    break;
                }
            }
            if (!any_producer) {
                return false;
            }
        }
    }

    return true;
}

Result<void> RenderFeatureSet::set_feature_enabled(StringView name, bool enabled, bool cascade)
{
    const usize target_idx = find_feature_index(name);
    if (target_idx >= features.size()) {
        return make_unexpected("feature '{}' not found", name);
    }

    if (features[target_idx]->enabled == enabled) {
        return {};
    }

    const bool   prev_resolved_valid = resolved_valid;
    Vector<bool> prev_enabled(features.size(), false);
    for (usize i = 0; i < features.size(); ++i) {
        if (features[i]) {
            prev_enabled[i] = features[i]->enabled;
        }
    }
    auto rollback = [&]() {
        for (usize i = 0; i < features.size(); ++i) {
            if (features[i]) {
                features[i]->enabled = prev_enabled[i];
            }
        }
        resolved_valid = prev_resolved_valid;
    };

    Result<void> res = enabled ? enable_feature(target_idx, cascade) : disable_feature(target_idx, cascade);
    if (!res) {
        rollback();
        return res;
    }
    return {};
}

void RenderFeatureSet::trim_inactive()
{
    for (auto& feature : features) {
        if (feature && !feature->enabled && feature->initialized) {
            feature->shutdown();
            feature->initialized = false;
        }
    }
}
