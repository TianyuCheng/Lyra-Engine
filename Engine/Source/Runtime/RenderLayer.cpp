#include <Lyra/Scene/World.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Runtime/RenderLayer.h>
#include <Lyra/Compiler/ShaderCache.h>
#include <Lyra/Scene/AnimationSystem.h>
#include <Lyra/Rendering/ProceduralMesh.h>
#include <Lyra/Rendering/ShadingModelRegistry.h>

#include <Lyra/Assets/AMSServer.h>
#include <Lyra/Assets/Format/MeshAsset.h>
#include <Lyra/Assets/Format/ShaderAsset.h>
#include <Lyra/Assets/Format/TextureAsset.h>
#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Assets/Format/PipelineAsset.h>
#include <Lyra/Assets/Format/GaussianSplatAsset.h>
#include <Lyra/Assets/Format/MaterialShaderAsset.h>

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Time.h>
#include <Lyra/Utilities/Logger.h>

using namespace lyra;

static void update_camera_projection(Camera& camera)
{
    if (camera.type == ProjectionType::PERSPECTIVE) {
        camera.projection = glm::perspective(
            glm::radians(camera.fov), camera.aspect, camera.near_plane, camera.far_plane);
    } else {
        float half_size   = camera.size * 0.5f;
        camera.projection = glm::ortho(
            -half_size * camera.aspect, half_size * camera.aspect,
            -half_size, half_size, camera.near_plane, camera.far_plane);
    }
}

RenderLayer::RenderLayer()
    : geometry_cache(scheduler.get_resource_retire()), render_world(geometry_cache)
{
}

void RenderLayer::bind(Application& app)
{
    auto surface = app.get_services().get<GPUSurface*>();
    assert(surface != nullptr && "RenderLayer requires a valid GPUSurface registered on the services");

    // query device and compiler to initialize renderer manager and engine resources
    auto p_assets   = app.get_services().try_get<AssetServer*>();
    auto device     = app.get_services().get<GPUDevice*>();
    auto p_compiler = app.get_services().try_get<Compiler*>();

    if (p_assets) {
        bound_assets = p_assets;
        render_world.set_asset_server(p_assets);
    }

    // Logical flight slots can differ from the number of swapchain images.
    scheduler.init(*device, app.get_graphics_descriptor().frames);
    auto& resource_retire = scheduler.get_resource_retire();

    Compiler compiler  = p_compiler ? *p_compiler : Compiler{};
    auto     desc      = RendererDescriptor{};
    desc.device        = *device;
    desc.compiler      = compiler;
    desc.shader_cache  = app.get_services().try_get<ShaderCache*>();
    desc.file_loader   = app.get_services().try_get<FileLoader*>();
    bound_shader_cache = desc.shader_cache;

    system_textures.init(*device, compiler, p_assets, desc.shader_cache, desc.file_loader);
    system_samplers.init(*device);
    material_texture_table.init(
        *device,
        SystemResources{&system_textures, &system_samplers},
        MaterialTextureTable::DEFAULT_MAX_TEXTURES,
        &resource_retire);
    render_world.set_material_texture_table(&material_texture_table);

    desc.system_textures   = &system_textures;
    desc.system_samplers   = &system_samplers;
    desc.material_textures = &material_texture_table;

    desc.color_format   = surface->get_current_format();
    desc.initial_extent = surface->get_current_extent();

    renderer_manager.init(app.get_context(), desc);
    skinning_pass.init({.device = *device, .compiler = compiler, .shader_cache = desc.shader_cache, .file_loader = desc.file_loader}, {.retire = &resource_retire});
    render_world.set_skinning_pass(&skinning_pass);
    init_procedural_meshes(geometry_cache);

    // subscribe to live asset hot-reload events for GPU resource invalidation
    if (bound_assets) {
        bound_assets->set_on_asset_reloaded([this](AssetID guid, AssetTypeID type_id) {
            on_asset_reloaded(guid, type_id);
        });
    }

    // register on services so passes, renderers, and systems can resolve them
    app.get_services().add<RenderLayer*>(this);
    app.get_services().add<RenderWorld*>(&render_world);
    app.get_services().add<ResourceRetire*>(&resource_retire);
    app.get_services().add<GeometryCache*>(&geometry_cache);
    app.get_services().add<RendererManager*>(&renderer_manager);
    app.get_services().add<SystemTextures*>(&system_textures);
    app.get_services().add<SystemSamplers*>(&system_samplers);
    app.get_services().add<MaterialTextureTable*>(&material_texture_table);
    app.get_services().add<FrameScheduler*>(&scheduler);
    app.get_services().add<FrameGraphAllocator*>(&scheduler.get_allocator());

    // camera projection and animation: run after TimingLayer and gameplay updates
    app.bind<AppEvent::UPDATE_POST, &RenderLayer::update>(*this);

    // One frame per RHI slot, regardless of how many views are rendered.
    app.bind<AppEvent::RENDER_PRE, &RenderLayer::pre_render>(*this);
    app.bind<AppEvent::RENDER_POST, &RenderLayer::post_render>(*this);

    // on shutdown: device idle + flush all remaining retirements
    app.bind<AppEvent::DESTROY, &RenderLayer::destroy>(*this);
}

void RenderLayer::update(AppContext& context)
{
    if (auto world = context.services.try_get<World>()) {
        update_camera_projection(*world);
        auto  ams  = context.services.try_get<AssetServer*>();
        auto  time = context.try_service<FrameTimeContext>();
        float dt   = time ? time->delta_time : 0.0f;
        update_skinned_animations(*world, ams, dt);
    }
}

void RenderLayer::pre_render(AppContext& context)
{
    scheduler.begin_frame();
    material_texture_table.tick();
    geometry_cache.tick();

    if (auto world = context.services.try_get<World>()) {
        auto ams = context.services.try_get<AssetServer*>();
        render_world.set_asset_server(ams);

        RendererCapabilities caps{};
        if (renderer_manager.has_active_renderer()) {
            caps = renderer_manager.get_active_api()->get_capabilities();
        } else {
            caps.supported_primitives = PrimitiveSupport::MESH;
        }

        FrameTimeContext frame_time{};
        if (auto time = context.try_service<FrameTimeContext>()) {
            frame_time = *time;
        }

        render_world.extract(*world, caps, frame_time);

        if (skinning_pass.is_initialized() && !render_world.get_skinning_jobs().empty()) {
            if (auto device = context.services.try_get<GPUDevice*>()) {
                auto cmd_desc  = GPUCommandBufferDescriptor{};
                cmd_desc.label = "compute_skinning_cmd";
                auto cmd       = device->create_command_buffer(cmd_desc);
                skinning_pass.execute(cmd, render_world.get_skinning_jobs(), scheduler.get_arena());
                // Acquisition can fail later, leaving this as the slot's only submission.
                scheduler.submit(cmd);
            }
        }
    }
}

void RenderLayer::post_render(AppContext&)
{
    scheduler.end_frame();
}

void RenderLayer::drain()
{
    get_resource_retire().drain();
}

void RenderLayer::on_asset_reloaded(AssetID guid, AssetTypeID type_id)
{
    ++hot_reload_count;

    if (type_id == MeshAsset::type) {
        // Detach retained geometry pointers before freeing the GeometryCache entry.
        render_world.invalidate_mesh(guid);
        (void)geometry_cache.invalidate(MeshAssetHandle(guid));
        return;
    }

    if (type_id == GaussianSplatAsset::type) {
        render_world.invalidate_cache();
        (void)geometry_cache.invalidate(GaussianSplatAssetHandle(guid));
        return;
    }

    if (type_id == TextureAsset::type) {
        bool reloaded = false;
        if (bound_assets) {
            if (auto tex = bound_assets->get_asset(TextureAssetHandle(guid))) {
                reloaded = material_texture_table.reload_texture(guid, *tex);
            }
        }
        if (!reloaded) {
            (void)material_texture_table.invalidate_texture(guid);
        }
        render_world.invalidate_texture(guid);
        return;
    }

    if (type_id == MaterialAsset::type) {
        if (bound_assets) {
            if (auto mat = bound_assets->get_asset(MaterialAssetHandle(guid))) {
                auto ensure_tex = [&](TextureAssetHandle h) {
                    if (!h.valid() || material_texture_table.lookup(h.guid) != MaterialTextureTable::INVALID_TEXTURE_INDEX) {
                        return;
                    }
                    if (auto tex = bound_assets->get_asset(h)) {
                        (void)material_texture_table.upload_texture(h.guid, *tex);
                    }
                };
                ensure_tex(mat->albedo_map);
                ensure_tex(mat->normal_map);
                ensure_tex(mat->metallic_roughness_map);
                ensure_tex(mat->emissive_map);
                ensure_tex(mat->occlusion_map);
                for (const auto& [_, h] : mat->textures) {
                    ensure_tex(h);
                }
            }
        }
        render_world.invalidate_material(guid);
        return;
    }

    if (type_id == MaterialShaderAsset::type) {
        String         shader_id;
        ShadingModelID model_id = 0;
        if (bound_assets) {
            if (auto ms = bound_assets->get_asset(MaterialShaderAssetHandle(guid))) {
                shader_id = ms->shader_id;
                model_id  = ShadingModelRegistry::id_from_shader_id(shader_id);
                (void)ShadingModelRegistry::register_matshader(model_id, *ms);
            }
        }
        if (bound_shader_cache) {
            (void)bound_shader_cache->clear();
        }
        render_world.invalidate_material_shader(shader_id);
        renderer_manager.invalidate_shaders(
            model_id != 0 ? Optional<GUID>(model_id) : std::nullopt,
            &get_resource_retire());
        return;
    }

    if (type_id == ShaderAsset::type || type_id == PipelineAsset::type) {
        if (bound_shader_cache) {
            (void)bound_shader_cache->clear();
        }
        render_world.invalidate_material_shader("");
        renderer_manager.invalidate_shaders(std::nullopt, &get_resource_retire());
    }
}

void RenderLayer::destroy(AppContext& context)
{
    if (bound_assets) {
        bound_assets->set_on_asset_reloaded({});
        bound_assets = nullptr;
    }
    bound_shader_cache = nullptr;

    renderer_manager.shutdown(context);
    skinning_pass.destroy();
    material_texture_table.destroy();
    system_samplers.shutdown();
    system_textures.shutdown();
    render_world.invalidate_cache();
    geometry_cache.clear();

    scheduler.shutdown();
}

void RenderLayer::update_camera_projection(World& world)
{
    auto view = world.registry.view<Camera>();
    for (auto entity : view) {
        update_camera_projection(view.get<Camera>(entity));
    }
}

void RenderLayer::update_camera_projection(Camera& camera)
{
    if (camera.type == ProjectionType::PERSPECTIVE) {
        camera.projection = glm::perspective(
            glm::radians(camera.fov), camera.aspect, camera.near_plane, camera.far_plane);
    } else {
        float half_size   = camera.size * 0.5f;
        camera.projection = glm::ortho(
            -half_size * camera.aspect, half_size * camera.aspect,
            -half_size, half_size, camera.near_plane, camera.far_plane);
    }
}
