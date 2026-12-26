#include "Renderer.h"

#include <Lyra/Scene.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Components.hpp>

using namespace lyra;

void PlayerRenderer::bind(Application& app)
{
    app.get_services().add<PlayerRenderer*>(this);
    app.bind<AppEvent::INIT, &PlayerRenderer::init>(*this);
    app.bind<AppEvent::UPDATE, &PlayerRenderer::update>(*this);
    app.bind<AppEvent::RENDER, &PlayerRenderer::render>(*this);
    app.bind<AppEvent::DESTROY, &PlayerRenderer::destroy>(*this);
}

void PlayerRenderer::init(AppContext& context)
{
    if (auto rm = context.services.try_get<RendererManager*>()) {
        if (!rm->has_active_renderer()) {
            if (auto res = rm->load_renderer(context, backend); !res) {
                spdlog::error("[Player] Failed to load renderer '{}': {}", to_string(backend), res.error());
            }
        }
    }

    if (auto rw = context.services.try_get<RenderWorld*>()) {
        if (!view_id.valid()) {
            view_id = rw->create_view();
        }
    }

    if (auto scene_mgr = context.services.try_get<SceneManager*>()) {
        if (!startup_scene.empty()) {
            spdlog::info("[Player] Loading scene: {}", startup_scene.string());
            if (auto res = scene_mgr->load(startup_scene, LoadMode::SINGLE); !res) {
                spdlog::error("[Player] Failed to load scene '{}': {}", startup_scene.string(), res.error());
            }
        } else {
            spdlog::warn("[Player] No scene specified or found under Assets/; creating default empty scene");
            scene_mgr->create("Default");
        }
    }
}

void PlayerRenderer::update(AppContext& context)
{
    auto world     = context.services.try_get<World>();
    auto hierarchy = context.services.try_get<SceneTree>();
    auto surface   = context.services.try_get<GPUSurface*>();
    if (!world || !hierarchy || !surface) return;

    hierarchy->update();

    if (camera_node.entity == entt::null || !world->registry.valid(camera_node.entity) || !world->registry.any_of<Camera>(camera_node.entity)) {
        auto view = world->registry.view<Camera, TransformWorld>();
        if (view.begin() != view.end()) {
            camera_node = SceneNode(*view.begin());
        } else {
            camera_node = SceneNode{};
        }
    }

    if (camera_node.entity == entt::null) {
        return;
    }

    auto extent = surface->get_current_extent();
    if (extent.width == 0 || extent.height == 0) {
        return;
    }

    ensure_depth_buffer(context, extent);

    auto& cam  = world->get_component<Camera>(camera_node);
    cam.aspect = static_cast<float>(extent.width) / static_cast<float>(extent.height);
}

void PlayerRenderer::render(AppContext& context)
{
    auto device         = context.services.get<GPUDevice*>();
    auto surface        = context.services.get<GPUSurface*>();
    auto gui            = context.services.try_get<GUIRenderer*>();
    auto world          = context.services.try_get<World>();
    auto render_world   = context.services.try_get<RenderWorld*>();
    auto render_manager = context.services.try_get<RendererManager*>();

    auto command = lyra::execute([&]() {
        auto desc  = GPUCommandBufferDescriptor{};
        desc.queue = GPUQueueType::DEFAULT;
        return device->create_command_buffer(desc);
    });

    auto swapchain = surface->get_current_texture();
    if (!swapchain.texture.valid() || !swapchain.view.valid()) {
        command.submit();
        return;
    }

    auto extent           = surface->get_current_extent();
    auto swapchain_format = surface->get_current_format();

    FrameGraphBuilder builder;

    FrameUniforms frame_uniforms{};
    if (auto scheduler = context.services.try_get<FrameScheduler*>()) {
        FrameTimeContext ft{};
        if (render_world) {
            ft = render_world->get_scene().time;
        } else if (auto t = context.try_service<FrameTimeContext>()) {
            ft = *t;
        }
        frame_uniforms.init(ft, scheduler->get_arena(), *device);
    }

    FrameGraphTexture imported_swapchain{};
    imported_swapchain.texture = swapchain.texture;
    imported_swapchain.view    = swapchain.view;
    imported_swapchain.format  = swapchain_format;
    imported_swapchain.state   = undefined_texture_state();
    auto swapchain_target      = builder.import(imported_swapchain);

    bool can_render = render_manager != nullptr &&
                      render_manager->has_active_renderer() &&
                      render_world != nullptr &&
                      depth_texture.handle.valid() &&
                      extent.width > 0 &&
                      extent.height > 0 &&
                      world != nullptr &&
                      camera_node.entity != entt::null &&
                      world->registry.valid(camera_node.entity) &&
                      world->registry.any_of<Camera>(camera_node.entity) &&
                      world->registry.any_of<TransformWorld>(camera_node.entity);

    FrameGraphHandle<FrameGraphTexture> final_color{};

    if (can_render) {
        if (!view_id.valid()) {
            view_id = render_world->create_view();
        }
        render_world->extract_view(view_id, *world, camera_node.entity, extent);
        const RenderView* extracted_view = render_world->get_view(view_id);
        const RenderView& view           = extracted_view ? *extracted_view : render_world->get_view();
        const auto&       scene          = render_world->get_scene();

        FrameGraphTexture imported_depth{};
        imported_depth.texture = depth_texture;
        imported_depth.view    = depth_view;
        imported_depth.format  = GPUTextureFormat::DEPTH32FLOAT;
        imported_depth.state   = undefined_texture_state();
        auto depth_target      = builder.import(imported_depth);

        render_manager->resize(extent.width, extent.height);

        frame_arena.reset();

        RenderFrameContext ctx{
            .builder        = builder,
            .view           = view,
            .scene          = scene,
            .frame_uniforms = frame_uniforms.valid() ? &frame_uniforms : nullptr,
            .color_target   = swapchain_target,
            .depth_target   = depth_target,
            .color_format   = swapchain_format,
            .depth_format   = GPUTextureFormat::DEPTH32FLOAT,
            .render_extent  = extent,
            .display_extent = extent,
            .time           = scene.time,
            .services       = &context.services,
            .frame_arena    = &frame_arena,
            .render_world   = render_world,
        };

        auto outputs = render_manager->render(ctx);
        final_color  = outputs.color.valid() ? outputs.color : swapchain_target;
    } else {
        auto clear_data = ClearPass::add(
            builder,
            swapchain_target,
            {},
            extent,
            GPUColor{0.05f, 0.05f, 0.07f, 1.0f},
            1.0f);
        final_color = clear_data.color;
    }

    // preserve the scene when compositing the overlay
    if (gui && gui->has_draw_data()) {
        struct OverlayPassData
        {
            FrameGraphHandle<FrameGraphTexture> output;
        };

        auto overlay_data = builder.add_pass<OverlayPassData>(
            "OverlayPass",
            [&](OverlayPassData& data, FrameGraphPassBuilder& pass_builder) {
                data.output = pass_builder.render(final_color);
            },
            [gui](const OverlayPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
                if (!ctx || !ctx->cmdlist.handle.valid()) {
                    return;
                }
                auto out_tex = resources.get<FrameGraphTexture>(data.output);
                if (!out_tex) {
                    return;
                }
                gui->render_main_viewport(ctx->cmdlist, out_tex->view, GPULoadOp::LOAD);
            });
        final_color = overlay_data.output;
    }

    builder.add_pass(
        "PresentPass",
        [&](FrameGraphPassBuilder& pass_builder) {
            (void)pass_builder.present(final_color);
            pass_builder.preserve();
        },
        [](FrameGraphResources&, FrameGraphContext*) {
            // transition to PRESENT_SRC handled automatically by FrameGraph pre_read
        });

    Vector<FrameGraphExternalWait>   waits;
    Vector<FrameGraphExternalSignal> signals;
    waits.push_back({swapchain.available, GPUBarrierSync::PIXEL_SHADING, swapchain_target});
    signals.push_back({swapchain.complete, GPUBarrierSync::RENDER_TARGET, swapchain_target});

    context.services.get<FrameScheduler*>()->execute(
        builder, command, nullptr, nullptr, std::move(waits), std::move(signals),
        frame_uniforms.valid() ? &frame_uniforms : nullptr);

    command.submit();
    swapchain.present();
}

void PlayerRenderer::destroy(AppContext& context)
{
    auto device = context.services.get<GPUDevice*>();
    device->wait();

    if (auto rw = context.services.try_get<RenderWorld*>()) {
        if (view_id.valid()) {
            rw->destroy_view(view_id);
            view_id = {};
        }
    }

    if (depth_texture.handle.valid()) {
        depth_texture.destroy();
    }
    if (depth_view.handle.valid()) {
        depth_view.destroy();
    }
    frame_arena.destroy();
}

void PlayerRenderer::ensure_depth_buffer(AppContext& context, GPUExtent2D extent)
{
    if (depth_texture.handle.valid() &&
        depth_texture.width == extent.width &&
        depth_texture.height == extent.height) {
        return;
    }

    auto device = context.services.get<GPUDevice*>();
    if (depth_texture.handle.valid()) {
        device->wait();
        depth_texture.destroy();
        depth_view.destroy();
    }

    depth_texture = execute([&]() {
        auto desc            = GPUTextureDescriptor{};
        desc.label           = "player_depth_buffer";
        desc.size.width      = extent.width;
        desc.size.height     = extent.height;
        desc.size.depth      = 1;
        desc.dimension       = GPUTextureDimension::x2D;
        desc.format          = GPUTextureFormat::DEPTH32FLOAT;
        desc.usage           = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
        desc.mip_level_count = 1;
        desc.sample_count    = 1;
        return device->create_texture(desc);
    });
    depth_view    = depth_texture.create_view();
}
