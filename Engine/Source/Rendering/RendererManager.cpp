#include <algorithm>
#include <fstream>
#include <sstream>
#include <filesystem>

#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Runtime/Application.h>
#include <Lyra/Rendering/RendererManager.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/SceneLighting.h>
#include <Lyra/FileSystem/VFSTypes.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/UISystem/Widgets/UIIcons.h>

using namespace lyra;

namespace
{
    void invoke_event_trampoline(void* user_data, RenderEvent event, const RenderFrameContext& ctx)
    {
        if (auto* manager = static_cast<const RendererManager*>(user_data)) {
            manager->invoke(event, ctx);
        }
    }
} // namespace

RendererManager::RendererManager() = default;

RendererManager::~RendererManager()
{
    if (has_active_renderer()) {
        current_plugin.get_api()->delete_renderer(active_handle);
        active_handle = {};
        current_plugin.unload();
    }
}

void RendererManager::init(AppContext& context, const RendererDescriptor& desc)
{
    descriptor  = desc;
    initialized = true;

    for (auto& feature : features) {
        if (feature) {
            feature->init(descriptor.device, descriptor.compiler);
        }
    }
}

void RendererManager::shutdown(AppContext& context)
{
    if (auto dev = context.services.try_get<GPUDevice*>()) {
        dev->wait();
    }

    if (auto retire = context.services.try_get<ResourceRetire*>()) {
        retire->drain();
    }

    for (auto& feature : features) {
        if (feature) {
            feature->shutdown();
        }
    }
    features.clear();
    for (auto& hook_list : event_hooks) {
        hook_list.clear();
    }

    if (has_active_renderer()) {
        current_plugin.get_api()->delete_renderer(active_handle);
        active_handle = {};
        current_plugin.unload();
        active_name.clear();
        active_backend.reset();
    }

    allocator.clear();
    arena.destroy();
    frame_cpu_arena.destroy();
    initialized = false;
}

Result<void> RendererManager::load_renderer(AppContext& context, StringView plugin_name)
{
    if (has_active_renderer()) {
        current_plugin.get_api()->delete_renderer(active_handle);
        active_handle = {};
        current_plugin.unload();
        active_name.clear();
        active_backend.reset();
    }

    String name_str(plugin_name);
    auto   loaded = current_plugin.load(name_str.c_str());
    if (!loaded) {
        spdlog::error("failed to load renderer plugin '{}': {}", name_str, loaded.error());
        return make_unexpected("failed to load renderer plugin '" + name_str + "': " + loaded.error());
    }

    auto api = current_plugin.get_api();
    if (!api || !api->create_renderer) {
        spdlog::error("renderer plugin '{}' missing create_renderer entry point", name_str);
        current_plugin.unload();
        return make_unexpected("renderer plugin '" + name_str + "' missing create_renderer entry point");
    }

    if (!api->create_renderer(active_handle, descriptor)) {
        spdlog::error("failed to create renderer instance from plugin '{}'", name_str);
        current_plugin.unload();
        return make_unexpected("failed to create renderer instance from plugin '" + name_str + "'");
    }

    active_name    = name_str;
    active_backend = to_renderer_backend(plugin_name);

    if (api->resize) {
        api->resize(active_handle, descriptor.initial_extent.width, descriptor.initial_extent.height);
    }

    spdlog::info("successfully loaded renderer '{}' ({})", api->get_name ? api->get_name() : name_str.c_str(), name_str.c_str());
    return {};
}

Result<void> RendererManager::load_renderer(AppContext& context, RendererBackend backend)
{
    auto plugin = get_renderer_plugin_name(backend);
    auto res    = load_renderer(context, plugin);
    if (res) {
        active_backend = backend;
    }
    return res;
}

Result<void> RendererManager::switch_renderer(AppContext& context, StringView plugin_name)
{
    // synchronize gpu device before dismantling active pipelines
    if (auto dev = context.services.try_get<GPUDevice*>()) {
        dev->wait();
    }

    // flush pending deferred retirements
    if (auto retire = context.services.try_get<ResourceRetire*>()) {
        retire->drain();
    }

    allocator.clear();
    return load_renderer(context, plugin_name);
}

Result<void> RendererManager::switch_renderer(AppContext& context, RendererBackend backend)
{
    auto plugin_name = get_renderer_plugin_name(backend);
    return switch_renderer(context, plugin_name);
}

void RendererManager::resize(uint width, uint height)
{
    descriptor.initial_extent = {width, height};

    if (has_active_renderer() && current_plugin.get_api()->resize) {
        current_plugin.get_api()->resize(active_handle, width, height);
    }

    for (auto& feature : features) {
        if (feature) {
            feature->resize(width, height);
        }
    }
}

FrameGraph::TextureHandle RendererManager::render(const RenderFrameContext& ctx)
{
    if (!has_active_renderer()) {
        return ctx.color_target;
    }

    auto api = current_plugin.get_api();
    if (api && api->render) {
        auto out_target = api->render(active_handle, ctx);
        if (api->get_statistics) {
            api->get_statistics(active_handle, stats);
        }
        return out_target;
    }
    return ctx.color_target;
}

void RendererManager::render(
    AppContext&             context,
    const RenderView&       view,
    const RenderScene&      scene,
    const Backbuffer&       target,
    GPUCommandEncoderHandle command_encoder)
{
    if (!has_active_renderer() || !command_encoder.valid() || target.extent.width == 0 || target.extent.height == 0) {
        return;
    }

    FrameGraphBuilder builder;

    // import target render target
    FrameGraphTexture imported_target{};
    imported_target.texture = target.texture;
    imported_target.view    = target.texview;
    imported_target.format  = target.format;
    auto target_handle      = builder.import(imported_target);

    ViewUniforms view_uniforms{};
    view_uniforms.init(view, arena);

    SceneLighting scene_lighting{};
    scene_lighting.init(scene, arena, context.services.get<GPUDevice>());

    frame_cpu_arena.reset();
    Services frame_data{};
    if (auto* targets = frame_cpu_arena.allocate<SceneTargets>(SceneTargets{target_handle, {}})) {
        frame_data.set(*targets);
    }

    RenderFrameContext ctx{
        .builder         = builder,
        .view            = view,
        .scene           = scene,
        .view_uniforms   = &view_uniforms,
        .scene_lighting  = &scene_lighting,
        .color_target    = target_handle,
        .depth_target    = {},
        .color_format    = target.format,
        .depth_format    = descriptor.depth_format,
        .render_extent   = target.extent,
        .display_extent  = target.extent,
        .services        = &context.services,
        .frame_data      = &frame_data,
        .frame_arena     = &frame_cpu_arena,
        .invoke_event    = &invoke_event_trampoline,
        .event_user_data = this,
    };

    render(ctx);

    auto graph = builder.build();
    if (graph) {
        FrameGraphContext fg_context{};
        fg_context.device         = context.services.get<GPUDevice>();
        fg_context.cmdlist        = GPUCommandBuffer(command_encoder);
        fg_context.arena          = &arena;
        fg_context.view_uniforms  = ctx.view_uniforms;
        fg_context.scene_lighting = ctx.scene_lighting;
        graph->execute(&fg_context, &allocator);
    }

    allocator.tick();
    arena.tick();
}

void RendererManager::inspect()
{
    if (has_active_renderer()) {
        auto api = current_plugin.get_api();
        if (api && api->inspect) {
            api->inspect(active_handle);
        }
    }

    if (!features.empty()) {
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
                    feature->inspect();
                }
            }
        });
    }
}

Result<void> RendererManager::configure(const TOML& config)
{
    if (!has_active_renderer()) {
        return make_unexpected("no active renderer loaded");
    }
    auto api = current_plugin.get_api();
    if (!api || !api->configure) {
        return make_unexpected("active renderer does not support TOML configuration");
    }
    if (!api->configure(active_handle, config)) {
        return make_unexpected("failed to apply TOML configuration");
    }

    if (const auto* features_tbl = config["features"].as_table()) {
        for (auto& feature : features) {
            if (!feature) {
                continue;
            }
            if (const auto* ftbl = (*features_tbl)[feature->get_name()].as_table()) {
                feature->configure(*ftbl);
            }
        }
    }
    return {};
}

Result<TOML> RendererManager::serialize() const
{
    if (!has_active_renderer()) {
        return make_unexpected("no active renderer loaded");
    }
    auto api = current_plugin.get_api();
    if (!api || !api->serialize) {
        return make_unexpected("active renderer does not support TOML serialization");
    }

    TOML out = api->serialize(active_handle);
    if (!features.empty()) {
        TOML features_tbl;
        for (const auto& feature : features) {
            if (!feature) {
                continue;
            }
            features_tbl.insert_or_assign(String(feature->get_name()), feature->serialize());
        }
        out.insert_or_assign("features", std::move(features_tbl));
    }
    return out;
}

Result<void> RendererManager::load_config_toml(StringView toml_str)
{
    if (!has_active_renderer()) {
        return make_unexpected("no active renderer loaded");
    }
    try {
        auto parsed = toml::parse(toml_str);
        return configure(parsed);
    } catch (const std::exception& e) {
        return make_unexpected(String("failed to parse TOML configuration: ") + e.what());
    } catch (...) {
        return make_unexpected("failed to parse TOML configuration");
    }
}

Result<String> RendererManager::save_config_toml() const
{
    auto res = serialize();
    if (!res) {
        return make_unexpected(res.error());
    }
    std::stringstream ss;
    ss << *res << "\n";
    return ss.str();
}

Result<void> RendererManager::load_config_file(AppContext& context, FSPath vpath)
{
    if (!vpath) {
        return make_unexpected("null virtual path provided");
    }
    auto loader = context.services.try_get<FileLoader*>();
    if (loader && loader->exists(vpath)) {
        auto read_res = loader->read<char>(vpath);
        if (!read_res) {
            return make_unexpected(read_res.error());
        }
        String toml_str(read_res->data(), read_res->size());
        return load_config_toml(toml_str);
    }
    return make_unexpected("virtual config file not found: " + String(vpath));
}

Result<void> RendererManager::load_config_file(const Path& path)
{
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) {
        std::ifstream file(path);
        if (!file.is_open()) {
            return make_unexpected("failed to open config file: " + path.string());
        }
        std::stringstream ss;
        ss << file.rdbuf();
        return load_config_toml(ss.str());
    }
    return make_unexpected("config file not found: " + path.string());
}

Result<void> RendererManager::save_config_file(const Path& path) const
{
    auto toml_res = save_config_toml();
    if (!toml_res) {
        return make_unexpected(toml_res.error());
    }
    std::ofstream file(path);
    if (!file.is_open()) {
        return make_unexpected("failed to open config file for writing: " + path.string());
    }
    file << *toml_res;
    return {};
}

RenderFeature* RendererManager::register_feature(Own<RenderFeature> feature)
{
    if (!feature) {
        return nullptr;
    }

    RenderFeature* ptr = feature.get();
    if (initialized) {
        ptr->init(descriptor.device, descriptor.compiler);
    }
    ptr->bind(*this);
    features.push_back(std::move(feature));
    return ptr;
}

RenderFeature* RendererManager::find_feature(StringView name)
{
    for (auto& feature : features) {
        if (feature && feature->get_name() == name) {
            return feature.get();
        }
    }
    return nullptr;
}

const RenderFeature* RendererManager::find_feature(StringView name) const
{
    for (const auto& feature : features) {
        if (feature && feature->get_name() == name) {
            return feature.get();
        }
    }
    return nullptr;
}

void RendererManager::add_hook(RenderEvent event, RenderEventCallback callback, int priority, const bool* enabled)
{
    const auto idx = static_cast<usize>(event);
    if (idx >= EVENT_COUNT) {
        return;
    }

    auto& list = event_hooks[idx];
    list.push_back(RenderEventHook{
        .callback = std::move(callback),
        .priority = priority,
        .order    = next_hook_order++,
        .enabled  = enabled,
    });

    std::stable_sort(list.begin(), list.end(), [](const RenderEventHook& a, const RenderEventHook& b) {
        if (a.priority != b.priority) {
            return a.priority < b.priority;
        }
        return a.order < b.order;
    });
}

void RendererManager::invoke(RenderEvent event, const RenderFrameContext& ctx) const
{
    const auto idx = static_cast<usize>(event);
    if (idx >= EVENT_COUNT) {
        return;
    }

    for (const auto& hook : event_hooks[idx]) {
        if (hook.enabled && !*hook.enabled) {
            continue;
        }
        hook.callback(ctx);
    }
}
