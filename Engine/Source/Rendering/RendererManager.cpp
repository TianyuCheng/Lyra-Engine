#include <fstream>

#include <Lyra/Utilities/Time.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/FileSystem/VFSTypes.h>
#include <Lyra/Runtime/Application.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Rendering/SceneLighting.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/RendererManager.h>

using namespace lyra;

namespace lyra::forward
{
    void prepare();
    void cleanup();
    RendererAPI create();
} // namespace lyra::forward

namespace lyra::deferred
{
    void prepare();
    void cleanup();
    RendererAPI create();
} // namespace lyra::deferred

namespace lyra::gpudriven
{
    void prepare();
    void cleanup();
    RendererAPI create();
} // namespace lyra::gpudriven

namespace lyra::pathtracer
{
    void prepare();
    void cleanup();
    RendererAPI create();
} // namespace lyra::pathtracer

static const bool g_builtin_renderers_registered = []() {
    RendererPlugin::register_builtin("lyra-forward", lyra::forward::create, lyra::forward::prepare, lyra::forward::cleanup);
    RendererPlugin::register_builtin("lyra-deferred", lyra::deferred::create, lyra::deferred::prepare, lyra::deferred::cleanup);
    RendererPlugin::register_builtin("lyra-gpudriven", lyra::gpudriven::create, lyra::gpudriven::prepare, lyra::gpudriven::cleanup);
    RendererPlugin::register_builtin("lyra-pathtracer", lyra::pathtracer::create, lyra::pathtracer::prepare, lyra::pathtracer::cleanup);
    return true;
}();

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
    descriptor = desc;
}

void RendererManager::shutdown(AppContext& context)
{
    if (auto dev = context.services.try_get<GPUDevice*>()) {
        dev->wait();
    }

    if (auto retire = context.services.try_get<ResourceRetire*>()) {
        retire->drain();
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

    if (api->get_requirements) {
        if (auto res = check_renderer_requirements(api->get_requirements(), descriptor.device); !res) {
            spdlog::error("renderer plugin '{}' requirements not satisfied: {}", name_str, res.error());
            current_plugin.unload();
            return make_unexpected("renderer plugin '" + name_str + "' requirements not satisfied: " + res.error());
        }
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
    if (has_active_renderer() && active_name == plugin_name) {
        return {};
    }

    const bool                      had_previous     = has_active_renderer();
    const String                    previous_plugin  = active_name;
    const Optional<RendererBackend> previous_backend = active_backend;

    // synchronize gpu device before dismantling active pipelines
    if (auto dev = context.services.try_get<GPUDevice*>()) {
        dev->wait();
    }

    // flush pending deferred retirements
    if (auto retire = context.services.try_get<ResourceRetire*>()) {
        retire->drain();
    }

    allocator.clear();
    auto res = load_renderer(context, plugin_name);
    if (!res && had_previous && !previous_plugin.empty() && previous_plugin != plugin_name) {
        spdlog::warn("switch_renderer('{}') failed; attempting rollback to '{}'", plugin_name, previous_plugin);
        auto rollback = load_renderer(context, previous_plugin);
        if (rollback) {
            active_backend = previous_backend;
            spdlog::info("rollback to renderer '{}' succeeded", previous_plugin);
        } else {
            spdlog::error("rollback to renderer '{}' also failed: {}", previous_plugin, rollback.error());
        }
    }
    return res;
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
}

RenderFrameOutputs RendererManager::render(const RenderFrameContext& ctx)
{
    if (!has_active_renderer()) {
        return {.color = ctx.color_target, .depth = ctx.depth_target};
    }

    auto api = current_plugin.get_api();
    if (api && api->build_frame) {
        auto outputs = api->build_frame(active_handle, ctx);
        if (api->get_statistics) {
            api->get_statistics(active_handle, stats);
        }
        return outputs;
    }
    return {.color = ctx.color_target, .depth = ctx.depth_target};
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

    FrameTimeContext frame_time = scene.time;
    if (frame_time.frame_index == 0 && frame_time.delta_time == 0.0f && frame_time.total_time == 0.0f) {
        if (auto time = context.try_service<FrameTimeContext>()) {
            frame_time = *time;
        }
    }

    RenderFrameContext ctx{
        .builder        = builder,
        .view           = view,
        .scene          = scene,
        .view_uniforms  = &view_uniforms,
        .scene_lighting = &scene_lighting,
        .color_target   = target_handle,
        .depth_target   = {},
        .color_format   = target.format,
        .depth_format   = descriptor.depth_format,
        .render_extent  = target.extent,
        .display_extent = target.extent,
        .time           = frame_time,
        .services       = &context.services,
        .render_world   = context.services.try_get<RenderWorld*>(),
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
    return api->serialize(active_handle);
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
    if (fs::exists(path, ec)) {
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
