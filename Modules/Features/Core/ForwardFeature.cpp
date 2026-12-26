#include <Lyra/Rendering.hpp>

using namespace lyra;

void ForwardFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::DEPTH_PREPASS, &ForwardFeature::execute_depth_prepass>(*this);
    features.bind<RenderEvent::OPAQUE, &ForwardFeature::execute_opaque>(*this);
}

bool ForwardFeature::init(const RenderInitContext& ctx)
{
    if (!RHI::api() || !ctx.compiler.handle.valid()) {
        return false;
    }

    if (!geometry_bind_group_cache) {
        geometry_bind_group_cache = make_ref<GeometryBindGroupCache>();
    }

    if (!forward_pass.init(ctx, {.color_format = GPUTextureFormat::RGBA16FLOAT, .depth_format = cached_depth_format, .cache = geometry_bind_group_cache})) {
        return false;
    }

    depth_prepass.init(ctx, {.depth_format = cached_depth_format, .cache = geometry_bind_group_cache});
    return forward_pass.valid();
}

void ForwardFeature::shutdown()
{
    forward_pass.destroy();
    depth_prepass.destroy();
    if (geometry_bind_group_cache) {
        geometry_bind_group_cache->destroy();
        geometry_bind_group_cache.reset();
    }
}

void ForwardFeature::execute_depth_prepass(const RenderFrameContext& ctx)
{
    if (!enabled || !enable_depth_prepass || !depth_prepass.valid()) {
        return;
    }

    auto targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets) {
        return;
    }

    GPUExtent2D extent = (ctx.render_extent.width > 0 && ctx.render_extent.height > 0)
                             ? ctx.render_extent
                             : ctx.display_extent;
    if (extent.width == 0 || extent.height == 0) {
        return;
    }

    RenderView view    = ctx.view;
    view.render_extent = extent;

    const CullResult* vis = ctx.frame_data ? ctx.frame_data->try_get<CullResult>() : nullptr;
    if (!vis && ctx.render_world && ctx.frame_arena) {
        vis = ctx.publish<CullResult>(ctx.cull().frustum(ctx.view).execute(ctx.frame_arena));
    }
    auto dp_data = depth_prepass.add(
        ctx.builder,
        view,
        ctx.scene,
        extent,
        vis ? vis->mesh_indices : View<uint>{},
        vis != nullptr);
    targets->depth = dp_data.depth_texture;
    ctx.publish<BackgroundState>(BackgroundState{
        .needs_color_clear = true,
        .needs_depth_clear = false,
    });
}

void ForwardFeature::execute_opaque(const RenderFrameContext& ctx)
{
    if (!enabled || !forward_pass.valid()) {
        return;
    }

    auto targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets || !targets->color.valid()) {
        return;
    }

    GPUExtent2D extent = (ctx.render_extent.width > 0 && ctx.render_extent.height > 0)
                             ? ctx.render_extent
                             : ctx.display_extent;
    if (extent.width == 0 || extent.height == 0) {
        return;
    }

    auto bg_state          = ctx.frame_data ? ctx.frame_data->try_get<BackgroundState>() : nullptr;
    bool needs_color_clear = bg_state ? bg_state->needs_color_clear : true;
    bool needs_depth_clear = bg_state ? bg_state->needs_depth_clear : true;
    bool prepass_active    = enable_depth_prepass && depth_prepass.valid();

    auto shadows = ctx.frame_data ? ctx.frame_data->try_get<ShadowTargets>() : nullptr;
    auto culling = ctx.frame_data ? ctx.frame_data->try_get<LightCullingTargets>() : nullptr;

    GPUBufferSlice lights_slice{};
    if (culling && culling->lights_slice.valid()) {
        lights_slice = culling->lights_slice;
    } else if (ctx.scene_lighting && ctx.scene_lighting->valid()) {
        lights_slice = ctx.scene_lighting->lights_slice;
    }

    const CullResult* vis = ctx.frame_data ? ctx.frame_data->try_get<CullResult>() : nullptr;
    if (!vis && ctx.render_world && ctx.frame_arena) {
        vis = ctx.publish<CullResult>(ctx.cull().frustum(ctx.view).execute(ctx.frame_arena));
    }

    ForwardPassParams params{
        .color_target         = targets->color,
        .depth_target         = targets->depth,
        .shadow_map           = shadows ? shadows->shadow_map_array : FrameGraphHandle<FrameGraphTexture>{},
        .spot_shadow_maps     = shadows ? shadows->spot_shadow_maps : FrameGraphHandle<FrameGraphTexture>{},
        .point_shadow_cubes   = shadows ? shadows->point_shadow_cubes : FrameGraphHandle<FrameGraphTexture>{},
        .shadow_pass          = shadows ? shadows->shadow_pass : nullptr,
        .cluster_grid_buffer  = culling ? culling->cluster_grid_buffer : FrameGraphHandle<FrameGraphBuffer>{},
        .light_index_list     = culling ? culling->light_index_list : FrameGraphHandle<FrameGraphBuffer>{},
        .lights_slice         = lights_slice,
        .frame_slice          = (ctx.frame_uniforms && ctx.frame_uniforms->valid()) ? ctx.frame_uniforms->slice : GPUBufferSlice{},
        .froxel               = culling ? culling->froxel : FroxelGridDesc{},
        .cluster_grid_x       = culling ? culling->cluster_grid_x : 0,
        .cluster_grid_y       = culling ? culling->cluster_grid_y : 0,
        .cluster_grid_z       = culling ? culling->cluster_grid_z : 24,
        .num_lights           = culling ? culling->num_lights
                                        : (ctx.scene_lighting ? ctx.scene_lighting->total_light_count
                                                              : static_cast<uint>(ctx.scene.directional_lights.size() + ctx.scene.local_lights.size())),
        .light_view_proj      = shadows ? shadows->light_view_proj : Matrix4x4(1.0f),
        .view                 = ctx.view,
        .scene                = ctx.scene,
        .extent               = extent,
        .color_format         = GPUTextureFormat::RGBA16FLOAT,
        .depth_format         = ctx.depth_format,
        .depth_prepass_active = prepass_active,
        .color_load_op        = needs_color_clear ? GPULoadOp::CLEAR : GPULoadOp::LOAD,
        .depth_load_op        = needs_depth_clear ? GPULoadOp::CLEAR : GPULoadOp::LOAD,
        .visible_mesh_indices = vis ? vis->mesh_indices : View<uint>{},
        .has_visibility       = vis != nullptr,
        .time                 = ctx.time,
    };

    auto fp_data   = forward_pass.add(ctx.builder, params);
    targets->color = fp_data.color_target;
    if (fp_data.depth_target.valid()) {
        targets->depth = fp_data.depth_target;
    }

    draw_calls       = fp_data.draw_calls;
    primitives_count = fp_data.triangles_rendered;
}
