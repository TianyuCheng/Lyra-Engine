#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/UISystem/Widgets/UIIcons.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>

using namespace lyra;

static void invoke_feature_set_event(void* user_data, RenderEvent event, const RenderFrameContext& ctx)
{
    if (auto set = static_cast<const RenderFeatureSet*>(user_data)) {
        set->invoke(event, ctx);
    }
}

void RenderFeatureSet::init(GPUDevice in_device, Compiler in_compiler, ShaderCache* in_shader_cache, FileLoader* in_file_loader, const SystemResources& in_sys_resources)
{
    device           = in_device;
    compiler         = in_compiler;
    shader_cache     = in_shader_cache;
    file_loader      = in_file_loader;
    system_resources = in_sys_resources;
    initialized      = true;

    for (auto& feature : features) {
        if (feature) {
            feature->set_system_resources(system_resources);
            if (feature->enabled && !feature->initialized) {
                feature->initialized = feature->init(device, compiler, shader_cache, file_loader);
            }
        }
    }
}

void RenderFeatureSet::shutdown()
{
    for (auto& feature : features) {
        if (feature) {
            if (feature->initialized) {
                feature->shutdown();
                feature->initialized = false;
            }
        }
    }
    features.clear();
    for (auto& hook_list : event_hooks) {
        hook_list.clear();
    }
    next_hook_order = 0;
    frame_cpu_arena.destroy();
    initialized = false;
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

    RenderFeature* ptr = feature.get();
    ptr->set_system_resources(system_resources);
    if (initialized && ptr->enabled) {
        ptr->initialized = ptr->init(device, compiler, shader_cache, file_loader);
    }
    ptr->bind(*this);
    features.push_back(std::move(feature));
    return ptr;
}

RenderFeature* RenderFeatureSet::find_feature(StringView name)
{
    for (auto& feature : features) {
        if (feature && feature->get_name() == name) {
            return feature.get();
        }
    }
    return nullptr;
}

const RenderFeature* RenderFeatureSet::find_feature(StringView name) const
{
    for (const auto& feature : features) {
        if (feature && feature->get_name() == name) {
            return feature.get();
        }
    }
    return nullptr;
}

void RenderFeatureSet::add_hook(RenderEvent event, RenderEventCallback callback, int priority, const bool* enabled, const bool* initialized_flag)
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
            ui::properties([&]() {
                ui::toggle(label.c_str(), feature->enabled);
            });
            if (feature->enabled) {
                if (initialized && !feature->initialized) {
                    feature->initialized = feature->init(device, compiler, shader_cache, file_loader);
                }
                if (feature->initialized) {
                    feature->inspect();
                }
            }
        }
    });
}

Result<void> RenderFeatureSet::configure(const TOML& config)
{
    if (auto features_tbl = config["features"].as_table()) {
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
            if (initialized && feature->enabled && !feature->initialized) {
                feature->initialized = feature->init(device, compiler, shader_cache, file_loader);
                if (!feature->initialized) {
                    return make_unexpected("failed to initialize feature '{}' after configuration", key.str());
                }
            }
        }
    }
    return {};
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
