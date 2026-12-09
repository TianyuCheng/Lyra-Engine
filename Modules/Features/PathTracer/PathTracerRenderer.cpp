#include <Lyra/Compiler.hpp>
#include <Lyra/Graphics.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Utilities.hpp>

#include <Lyra/Rendering/Passes/PathTracerTypes.h>
#include <Lyra/Rendering/Passes/PathTracerRenderer.h>

using namespace lyra;

static Logger get_logger()
{
    static Logger logger = create_logger("PathTracer", LogLevel::info);
    return logger;
}

void PathTracerRenderer::setup_sbt(GPUDevice dev)
{
    if (sbt_buffer.handle.valid()) {
        sbt_buffer.destroy();
    }

    // construct shader binding table buffer for raygen, miss, and hitgroup records
    GPUBufferDescriptor sbt_desc{};
    sbt_desc.label = "path_tracer_sbt";
    sbt_desc.size  = 4096;
    sbt_desc.usage = GPUBufferUsage::STORAGE | GPUBufferUsage::UNIFORM;
    sbt_buffer     = dev.create_buffer(sbt_desc);
}

void PathTracerRenderer::setup_fallback_as(GPUDevice dev)
{
    if (fallback_tlas.handle.valid()) return;

    PathTracerVertex vertices[3] = {
        {Vector3(-1.0f, -1.0f, 0.0f), Vector3(0.0f, 0.0f, 1.0f), Vector3(1.0f), Vector3(0.0f)},
        {Vector3(1.0f, -1.0f, 0.0f), Vector3(0.0f, 0.0f, 1.0f), Vector3(1.0f), Vector3(0.0f)},
        {Vector3(0.0f, 1.0f, 0.0f), Vector3(0.0f, 0.0f, 1.0f), Vector3(1.0f), Vector3(0.0f)}};
    uint             indices[3] = {0, 1, 2};
    EmissiveTriangle dummy_emissive{};
    MaterialParams   default_mat{};
    default_mat.base_color  = Vector4(1.0f);
    default_mat.metallic    = 0.0f;
    default_mat.roughness   = 0.5f;
    default_mat.custom_data = Vector4(0.0f, 1.5f, 0.0f, 0.0f);

    fallback_vbuffer = dev.create_mapped_buffer("path_tracer_fallback_vbuffer", GPUBufferUsage::STORAGE | GPUBufferUsage::BLAS_INPUT, vertices, 3);
    fallback_ibuffer = dev.create_mapped_buffer("path_tracer_fallback_ibuffer", GPUBufferUsage::STORAGE | GPUBufferUsage::BLAS_INPUT, indices, 3);
    fallback_ebuffer = dev.create_mapped_buffer("path_tracer_fallback_ebuffer", GPUBufferUsage::STORAGE, &dummy_emissive, 1);
    fallback_mbuffer = dev.create_mapped_buffer("path_tracer_fallback_mbuffer", GPUBufferUsage::STORAGE, &default_mat, 1);

    GPUBlasDescriptor bdesc{};
    bdesc.label = "path_tracer_fallback_blas";
    bdesc.flags = GPUBVHFlag::PREFER_FAST_TRACE;

    GPUBlasGeometrySizeDescriptor size{};
    size.type                    = GPUBlasType::TRIANGLE;
    size.triangles.flags         = GPUBVHGeometryFlag::BVH_OPAQUE;
    size.triangles.vertex_format = GPUVertexFormat::FLOAT32x3;
    size.triangles.vertex_count  = 3;
    fallback_blas                = dev.create_blas(bdesc, {size});

    GPUTlasDescriptor tdesc{};
    tdesc.label         = "path_tracer_fallback_tlas";
    tdesc.flags         = GPUBVHFlag::PREFER_FAST_TRACE;
    tdesc.max_instances = 1;
    fallback_tlas       = dev.create_tlas(tdesc);

    auto blas_sizes   = dev.get_blas_sizes(fallback_blas);
    auto tlas_sizes   = dev.get_tlas_sizes(fallback_tlas);
    auto scratch_size = std::max(blas_sizes.build_size, tlas_sizes.build_size);

    GPUBufferDescriptor sdesc{};
    sdesc.label           = "path_tracer_fallback_scratch";
    sdesc.size            = scratch_size > 0 ? scratch_size : 4096;
    sdesc.usage           = GPUBufferUsage::STORAGE;
    sdesc.virtual_address = true;
    fallback_scratch      = dev.create_buffer(sdesc);

    GPUCommandBufferDescriptor cdesc{};
    cdesc.queue = GPUQueueType::DEFAULT;
    auto cmd    = dev.create_command_buffer(cdesc);

    GPUBlasTriangleGeometry tri{};
    tri.size.flags         = GPUBVHGeometryFlag::BVH_OPAQUE;
    tri.size.vertex_format = GPUVertexFormat::FLOAT32x3;
    tri.size.vertex_count  = 3;
    tri.vertex_buffer      = fallback_vbuffer;
    tri.vertex_stride      = sizeof(PathTracerVertex);

    GPUBlasBuildEntry b_entry{};
    b_entry.blas                 = fallback_blas;
    b_entry.geometries.type      = GPUBlasType::TRIANGLE;
    b_entry.geometries.triangles = tri;
    cmd.build_blases(fallback_scratch, b_entry);

    GPUTlasInstance inst{};
    std::memset(inst.transform, 0, sizeof(inst.transform));
    inst.transform[0][0] = 1.0f;
    inst.transform[1][1] = 1.0f;
    inst.transform[2][2] = 1.0f;
    inst.mask            = 0xFF;
    inst.blas            = fallback_blas;

    Vector<GPUTlasInstance> insts;
    insts.push_back(inst);

    GPUTlasBuildEntry t_entry{};
    t_entry.tlas      = fallback_tlas;
    t_entry.instances = insts;
    cmd.build_tlases(fallback_scratch, t_entry);
    cmd.submit();
    dev.wait();
}

bool PathTracerRenderer::init_path_tracer_pipelines()
{
    path_trace_pipeline = ComputePipelineBuilder(device, compiler)
                              .with_shader_module("sys://Shaders/PathTracer/PathTracer.slang")
                              .with_compute_entry("csmain")
                              .with_label("path_tracer_compute_pipeline")
                              .build();
    if (!path_trace_pipeline.valid()) {
        get_logger()->error("failed to build PathTracer compute pipeline");
        return false;
    }

    GPURayTracingPipelineDescriptor rt_desc{};
    rt_desc.label               = "path_tracer_rt_pipeline";
    rt_desc.layout              = path_trace_pipeline.layout.layout;
    rt_desc.max_recursion_depth = settings.max_bounces;
    rt_pipeline                 = device.create_raytracing_pipeline(rt_desc);

    setup_sbt(device);
    return true;
}

bool PathTracerRenderer::init_atrous_pipeline()
{
    atrous_pipeline = ComputePipelineBuilder(device, compiler)
                          .with_shader_module("sys://Shaders/PathTracer/AtrousDenoise.slang")
                          .with_compute_entry("cs_atrous")
                          .with_label("atrous_compute_pipeline")
                          .build();
    return atrous_pipeline.valid();
}

bool PathTracerRenderer::init_restir_pipelines()
{
    restir_initial_pipeline  = ComputePipelineBuilder(device, compiler)
                                   .with_shader_module("sys://Shaders/PathTracer/ReSTIRDI.slang")
                                   .with_compute_entry("cs_restir_initial")
                                   .with_label("restir_di_initial_pipeline")
                                   .build();
    restir_temporal_pipeline = ComputePipelineBuilder(device, compiler)
                                   .with_shader_module("sys://Shaders/PathTracer/ReSTIRDI.slang")
                                   .with_compute_entry("cs_restir_temporal")
                                   .with_label("restir_di_temporal_pipeline")
                                   .build();
    restir_spatial_pipeline  = ComputePipelineBuilder(device, compiler)
                                   .with_shader_module("sys://Shaders/PathTracer/ReSTIRDI.slang")
                                   .with_compute_entry("cs_restir_spatial")
                                   .with_label("restir_di_spatial_pipeline")
                                   .build();
    return restir_initial_pipeline.valid() && restir_temporal_pipeline.valid() && restir_spatial_pipeline.valid();
}

bool PathTracerRenderer::init_restir_gi_pipelines()
{
    restir_gi_initial_pipeline  = ComputePipelineBuilder(device, compiler)
                                      .with_shader_module("sys://Shaders/PathTracer/ReSTIRGI.slang")
                                      .with_compute_entry("cs_restir_gi_initial")
                                      .with_label("restir_gi_initial_pipeline")
                                      .build();
    restir_gi_temporal_pipeline = ComputePipelineBuilder(device, compiler)
                                      .with_shader_module("sys://Shaders/PathTracer/ReSTIRGI.slang")
                                      .with_compute_entry("cs_restir_gi_temporal")
                                      .with_label("restir_gi_temporal_pipeline")
                                      .build();
    restir_gi_spatial_pipeline  = ComputePipelineBuilder(device, compiler)
                                      .with_shader_module("sys://Shaders/PathTracer/ReSTIRGI.slang")
                                      .with_compute_entry("cs_restir_gi_spatial")
                                      .with_label("restir_gi_spatial_pipeline")
                                      .build();
    return restir_gi_initial_pipeline.valid() && restir_gi_temporal_pipeline.valid() && restir_gi_spatial_pipeline.valid();
}

bool PathTracerRenderer::init_restir_pt_pipelines()
{
    restir_pt_initial_pipeline  = ComputePipelineBuilder(device, compiler)
                                      .with_shader_module("sys://Shaders/PathTracer/ReSTIRPT.slang")
                                      .with_compute_entry("cs_restir_pt_initial")
                                      .with_label("restir_pt_initial_pipeline")
                                      .build();
    restir_pt_temporal_pipeline = ComputePipelineBuilder(device, compiler)
                                      .with_shader_module("sys://Shaders/PathTracer/ReSTIRPT.slang")
                                      .with_compute_entry("cs_restir_pt_temporal")
                                      .with_label("restir_pt_temporal_pipeline")
                                      .build();
    restir_pt_spatial_pipeline  = ComputePipelineBuilder(device, compiler)
                                      .with_shader_module("sys://Shaders/PathTracer/ReSTIRPT.slang")
                                      .with_compute_entry("cs_restir_pt_spatial")
                                      .with_label("restir_pt_spatial_pipeline")
                                      .build();
    return restir_pt_initial_pipeline.valid() && restir_pt_temporal_pipeline.valid() && restir_pt_spatial_pipeline.valid();
}

bool PathTracerRenderer::init_radiance_cache_pipeline()
{
    radiance_cache_pipeline = ComputePipelineBuilder(device, compiler)
                                  .with_shader_module("sys://Shaders/PathTracer/RadianceCache.slang")
                                  .with_compute_entry("cs_radiance_cache_resolve")
                                  .with_label("radiance_cache_pipeline")
                                  .build();
    return radiance_cache_pipeline.valid();
}

bool PathTracerRenderer::init(GPUDevice dev, Compiler comp)
{
    if (!dev.valid() || !comp.handle.valid()) return false;
    device   = dev;
    compiler = comp;

    if (!init_path_tracer_pipelines()) return false;
    init_atrous_pipeline();
    init_restir_pipelines();
    init_restir_gi_pipelines();
    init_restir_pt_pipelines();
    init_radiance_cache_pipeline();
    skybox_pass.init(device, compiler, GPUTextureFormat::RGBA16FLOAT, GPUTextureFormat::DEPTH32FLOAT);
    tonemap_pass.init(device, compiler, cached_color_format);

    if (!fallback_env_tex.valid()) {
        auto desc            = GPUTextureDescriptor{};
        desc.label           = "path_tracer_fallback_env";
        desc.size            = {1, 1, 1};
        desc.dimension       = GPUTextureDimension::x2D;
        desc.array_layers    = 6;
        desc.format          = GPUTextureFormat::RGBA16FLOAT;
        desc.usage           = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;
        desc.mip_level_count = 1;
        fallback_env_tex     = device.create_texture(desc);
        fallback_env_view    = fallback_env_tex.create_view(GPUTextureViewDescriptor{
            .format            = GPUTextureFormat::RGBA16FLOAT,
            .dimension         = GPUTextureViewDimension::CUBE,
            .aspect            = GPUTextureAspect::COLOR,
            .mip_level_count   = 1,
            .array_layer_count = 6,
        });

        auto smp_desc           = GPUSamplerDescriptor{};
        smp_desc.label          = "path_tracer_env_sampler";
        smp_desc.min_filter     = GPUFilterMode::LINEAR;
        smp_desc.mag_filter     = GPUFilterMode::LINEAR;
        smp_desc.mipmap_filter  = GPUMipmapFilterMode::LINEAR;
        smp_desc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
        smp_desc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
        smp_desc.address_mode_w = GPUAddressMode::CLAMP_TO_EDGE;
        env_sampler             = device.create_sampler(smp_desc);

        auto cmd_desc  = GPUCommandBufferDescriptor{};
        cmd_desc.queue = GPUQueueType::DEFAULT;
        auto cmd       = device.create_command_buffer(cmd_desc);
        cmd.resource_barrier(state_transition(fallback_env_tex, undefined_texture_state(), shader_resource_texture_state(GPUBarrierSync::COMPUTE)));
        cmd.submit();
        device.wait();
    }
    return true;
}

void PathTracerRenderer::destroy_restir_resources()
{
    for (int i = 0; i < 2; ++i) {
        if (restir_surface_buffers[i].valid()) restir_surface_buffers[i].destroy();
        if (restir_reservoir_buffers[i].valid()) restir_reservoir_buffers[i].destroy();
        if (restir_gi_reservoir_buffers[i].valid()) restir_gi_reservoir_buffers[i].destroy();
        if (restir_pt_reservoir_buffers[i].valid()) restir_pt_reservoir_buffers[i].destroy();
    }
    if (restir_temp_reservoir_buffer.valid()) restir_temp_reservoir_buffer.destroy();
    if (restir_gi_temp_reservoir_buffer.valid()) restir_gi_temp_reservoir_buffer.destroy();
    if (restir_pt_temp_reservoir_buffer.valid()) restir_pt_temp_reservoir_buffer.destroy();
    if (restir_direct_view.valid()) restir_direct_view.destroy();
    if (restir_direct_tex.valid()) restir_direct_tex.destroy();
    if (restir_gi_view.valid()) restir_gi_view.destroy();
    if (restir_gi_tex.valid()) restir_gi_tex.destroy();
    if (restir_pt_view.valid()) restir_pt_view.destroy();
    if (restir_pt_tex.valid()) restir_pt_tex.destroy();
    restir_extent        = {0, 0};
    restir_history_valid = false;
    restir_direct_init   = false;
    restir_gi_init       = false;
    restir_pt_init       = false;
}

void PathTracerRenderer::destroy_radiance_cache_resources()
{
    if (radiance_cache_cells.valid()) radiance_cache_cells.destroy();
    if (radiance_cache_accum.valid()) radiance_cache_accum.destroy();
    radiance_cache_alloc_capacity = 0;
    radiance_cache_needs_clear    = false;
}

void PathTracerRenderer::ensure_radiance_cache_resources(bool need_cache)
{
    uint target_capacity = need_cache ? std::max(settings.radiance_cache_capacity, 1024u) : 1u;
    if (radiance_cache_cells.valid() &&
        radiance_cache_accum.valid() &&
        radiance_cache_alloc_capacity == target_capacity) {
        return;
    }

    device.wait();
    destroy_radiance_cache_resources();

    auto make_storage_buf = [&](CString label, GPUSize64 size) {
        GPUBufferDescriptor desc{};
        desc.label = label;
        desc.size  = size;
        desc.usage = GPUBufferUsage::STORAGE;
        return device.create_buffer(desc);
    };

    radiance_cache_cells          = make_storage_buf("radiance_cache_cells", target_capacity * RADIANCE_CACHE_CELL_SIZE);
    radiance_cache_accum          = make_storage_buf("radiance_cache_accum", target_capacity * RADIANCE_CACHE_ACCUM_SIZE);
    radiance_cache_alloc_capacity = target_capacity;
    radiance_cache_needs_clear    = need_cache;
}

void PathTracerRenderer::ensure_restir_resources(GPUExtent2D extent, bool need_di, bool need_gi, bool need_pt)
{
    bool        need_surfaces = need_di || need_gi || need_pt;
    GPUExtent2D target_extent = need_surfaces ? extent : GPUExtent2D{1, 1};
    bool        need_resize   = !restir_direct_tex.valid() ||
                                !restir_gi_tex.valid() ||
                                !restir_pt_tex.valid() ||
                                restir_extent.width != target_extent.width ||
                                restir_extent.height != target_extent.height;

    if (need_surfaces && !restir_surface_buffers[0].valid()) need_resize = true;
    if (need_di && !restir_reservoir_buffers[0].valid()) need_resize = true;
    if (need_gi && !restir_gi_reservoir_buffers[0].valid()) need_resize = true;
    if (need_pt && !restir_pt_reservoir_buffers[0].valid()) need_resize = true;

    if (!need_resize) return;

    destroy_restir_resources();

    auto create_output_tex = [&](CString label, GPUTexture& out_tex, GPUTextureView& out_view) {
        GPUTextureDescriptor ddesc{};
        ddesc.label     = label;
        ddesc.dimension = GPUTextureDimension::x2D;
        ddesc.size      = GPUExtent3D{target_extent.width, target_extent.height, 1};
        ddesc.format    = GPUTextureFormat::RGBA32FLOAT;
        ddesc.usage     = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
        out_tex         = device.create_texture(ddesc);
        out_view        = out_tex.create_view();
    };

    create_output_tex("restir_direct_lighting", restir_direct_tex, restir_direct_view);
    create_output_tex("restir_gi_lighting", restir_gi_tex, restir_gi_view);
    create_output_tex("restir_pt_lighting", restir_pt_tex, restir_pt_view);

    GPUSize64 pixel_count = static_cast<GPUSize64>(target_extent.width) * static_cast<GPUSize64>(target_extent.height);

    if (need_surfaces) {
        for (int i = 0; i < 2; ++i) {
            GPUBufferDescriptor sdesc{};
            sdesc.label               = i == 0 ? "restir_surfaces_0" : "restir_surfaces_1";
            sdesc.size                = pixel_count * RESTIR_SURFACE_SAMPLE_SIZE;
            sdesc.usage               = GPUBufferUsage::STORAGE;
            restir_surface_buffers[i] = device.create_buffer(sdesc);
        }
    }

    if (need_di) {
        for (int i = 0; i < 2; ++i) {
            GPUBufferDescriptor rdesc{};
            rdesc.label                 = i == 0 ? "restir_reservoirs_0" : "restir_reservoirs_1";
            rdesc.size                  = pixel_count * RESTIR_DI_RESERVOIR_SIZE;
            rdesc.usage                 = GPUBufferUsage::STORAGE;
            restir_reservoir_buffers[i] = device.create_buffer(rdesc);
        }

        GPUBufferDescriptor tdesc{};
        tdesc.label                  = "restir_temp_reservoirs";
        tdesc.size                   = pixel_count * RESTIR_DI_RESERVOIR_SIZE;
        tdesc.usage                  = GPUBufferUsage::STORAGE;
        restir_temp_reservoir_buffer = device.create_buffer(tdesc);
    }

    if (need_gi) {
        for (int i = 0; i < 2; ++i) {
            GPUBufferDescriptor rdesc{};
            rdesc.label                    = i == 0 ? "restir_gi_reservoirs_0" : "restir_gi_reservoirs_1";
            rdesc.size                     = pixel_count * RESTIR_GI_RESERVOIR_SIZE;
            rdesc.usage                    = GPUBufferUsage::STORAGE;
            restir_gi_reservoir_buffers[i] = device.create_buffer(rdesc);
        }

        GPUBufferDescriptor tdesc{};
        tdesc.label                     = "restir_gi_temp_reservoirs";
        tdesc.size                      = pixel_count * RESTIR_GI_RESERVOIR_SIZE;
        tdesc.usage                     = GPUBufferUsage::STORAGE;
        restir_gi_temp_reservoir_buffer = device.create_buffer(tdesc);
    }

    if (need_pt) {
        for (int i = 0; i < 2; ++i) {
            GPUBufferDescriptor rdesc{};
            rdesc.label                    = i == 0 ? "restir_pt_reservoirs_0" : "restir_pt_reservoirs_1";
            rdesc.size                     = pixel_count * RESTIR_PT_RESERVOIR_SIZE;
            rdesc.usage                    = GPUBufferUsage::STORAGE;
            restir_pt_reservoir_buffers[i] = device.create_buffer(rdesc);
        }

        GPUBufferDescriptor tdesc{};
        tdesc.label                     = "restir_pt_temp_reservoirs";
        tdesc.size                      = pixel_count * RESTIR_PT_RESERVOIR_SIZE;
        tdesc.usage                     = GPUBufferUsage::STORAGE;
        restir_pt_temp_reservoir_buffer = device.create_buffer(tdesc);
    }

    restir_extent        = target_extent;
    restir_history_valid = false;
    restir_direct_init   = false;
    restir_gi_init       = false;
    restir_pt_init       = false;
}

void PathTracerRenderer::cleanup()
{
    if (!device.valid()) return;

    device.wait();
    destroy_restir_resources();
    destroy_radiance_cache_resources();
    radiance_cache_pipeline.destroy();
    restir_pt_initial_pipeline.destroy();
    restir_pt_temporal_pipeline.destroy();
    restir_pt_spatial_pipeline.destroy();
    restir_gi_initial_pipeline.destroy();
    restir_gi_temporal_pipeline.destroy();
    restir_gi_spatial_pipeline.destroy();
    restir_initial_pipeline.destroy();
    restir_temporal_pipeline.destroy();
    restir_spatial_pipeline.destroy();
    atrous_pipeline.destroy();
    skybox_pass.destroy();
    tonemap_pass.destroy();
    if (env_sampler.valid()) env_sampler.destroy();
    if (fallback_env_view.valid()) fallback_env_view.destroy();
    if (fallback_env_tex.valid()) fallback_env_tex.destroy();
    if (accumulation_view.valid()) accumulation_view.destroy();
    if (accumulation_tex.valid()) accumulation_tex.destroy();
    if (sbt_buffer.valid()) sbt_buffer.destroy();
    if (rt_pipeline.valid()) rt_pipeline.destroy();
    path_trace_pipeline.destroy();
    if (fallback_tlas.valid()) fallback_tlas.destroy();
    if (fallback_blas.valid()) fallback_blas.destroy();
    if (fallback_scratch.valid()) fallback_scratch.destroy();
    if (fallback_vbuffer.valid()) fallback_vbuffer.destroy();
    if (fallback_ibuffer.valid()) fallback_ibuffer.destroy();
    if (fallback_ebuffer.valid()) fallback_ebuffer.destroy();
    if (fallback_mbuffer.valid()) fallback_mbuffer.destroy();
}

void PathTracerRenderer::ensure_accumulation_texture(GPUExtent2D extent)
{
    if (accumulation_tex.valid() &&
        accumulation_extent.width == extent.width &&
        accumulation_extent.height == extent.height) {
        return;
    }

    if (accumulation_view.valid()) accumulation_view.destroy();
    if (accumulation_tex.valid()) accumulation_tex.destroy();

    GPUTextureDescriptor acc_desc{};
    acc_desc.label           = "path_tracer_accumulation";
    acc_desc.dimension       = GPUTextureDimension::x2D;
    acc_desc.size            = GPUExtent3D{extent.width, extent.height, 1};
    acc_desc.format          = GPUTextureFormat::RGBA32FLOAT;
    acc_desc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
    accumulation_tex         = device.create_texture(acc_desc);
    accumulation_view        = accumulation_tex.create_view();
    accumulation_extent      = extent;
    accumulated_frames       = 0;
    accumulation_initialized = false;
}

void PathTracerRenderer::add_restir_di_pass(
    const RenderFrameContext& ctx,
    GPUExtent2D               extent,
    GPUTlasHandle             active_tlas)
{
    struct ReSTIRDIPassData
    {
        GPUExtent2D   extent{};
        GPUTlasHandle active_tlas{};
        uint          frame_index = 0;
        bool          has_history = false;
    };

    ctx.builder.add_pass<ReSTIRDIPassData>(
        "ReSTIRDIPass",
        [&](ReSTIRDIPassData& data, FrameGraphPassBuilder& pass_builder) {
            data.extent      = extent;
            data.active_tlas = active_tlas;
            data.frame_index = accumulated_frames;
            data.has_history = restir_history_valid;
            pass_builder.preserve();
        },
        [this, &view = ctx.view, &scene = ctx.scene](const ReSTIRDIPassData& data, FrameGraphResources& resources, FrameGraphContext* fg_ctx) {
            (void)resources;
            if (!fg_ctx || !fg_ctx->cmdlist.handle.valid()) return;

            setup_fallback_as(device);

            uint cur_idx  = restir_history_index;
            uint prev_idx = 1u - cur_idx;

            ReSTIRDIPushConstants rpush{};
            rpush.width                  = data.extent.width;
            rpush.height                 = data.extent.height;
            rpush.frame_seed             = data.frame_index * 1999u + 1u;
            rpush.num_emissive_triangles = scene.emissive_triangle_count;
            rpush.initial_candidates     = std::max(settings.restir_initial_candidates, 1u);
            rpush.temporal_max_m         = std::max(settings.restir_temporal_max_m, 1u);
            rpush.spatial_neighbors      = settings.restir_spatial_neighbors;
            rpush.spatial_radius         = std::max(settings.restir_spatial_radius, 1.0f);
            rpush.has_history            = data.has_history ? 1u : 0u;

            auto cam_uniforms = CameraUniforms::from_view(view);
            auto cam_slice    = fg_ctx->create_uniform(cam_uniforms, 256);

            BufferSlice vbuf = scene.scene_vbuffer.valid() ? scene.scene_vbuffer : BufferSlice{fallback_vbuffer, 0, sizeof(PathTracerVertex) * 3};
            BufferSlice ibuf = scene.scene_ibuffer.valid() ? scene.scene_ibuffer : BufferSlice{fallback_ibuffer, 0, sizeof(uint) * 3};
            BufferSlice ebuf = scene.emissive_triangles.valid() ? scene.emissive_triangles : BufferSlice{fallback_ebuffer, 0, sizeof(EmissiveTriangle)};
            BufferSlice mbuf = scene.scene_materials.valid() ? scene.scene_materials : BufferSlice{fallback_mbuffer, 0, sizeof(MaterialParams)};

            GPUSize64 surf_size = static_cast<GPUSize64>(data.extent.width) * static_cast<GPUSize64>(data.extent.height) * RESTIR_SURFACE_SAMPLE_SIZE;
            GPUSize64 res_size  = static_cast<GPUSize64>(data.extent.width) * static_cast<GPUSize64>(data.extent.height) * RESTIR_DI_RESERVOIR_SIZE;

            Array<GPUBindGroupEntry, 12> entries{};
            entries[0].type          = GPUResourceType::BUFFER;
            entries[0].binding       = 0;
            entries[0].buffer.buffer = cam_slice.buffer;
            entries[0].buffer.offset = cam_slice.offset;
            entries[0].buffer.size   = sizeof(CameraUniforms);

            entries[1].type    = GPUResourceType::ACCELERATION_STRUCTURE;
            entries[1].binding = 1;
            entries[1].tlas    = data.active_tlas;

            entries[2].type          = GPUResourceType::BUFFER;
            entries[2].binding       = 2;
            entries[2].buffer.buffer = vbuf.buffer;
            entries[2].buffer.offset = vbuf.offset;
            entries[2].buffer.size   = vbuf.size;

            entries[3].type          = GPUResourceType::BUFFER;
            entries[3].binding       = 3;
            entries[3].buffer.buffer = ibuf.buffer;
            entries[3].buffer.offset = ibuf.offset;
            entries[3].buffer.size   = ibuf.size;

            entries[4].type          = GPUResourceType::BUFFER;
            entries[4].binding       = 4;
            entries[4].buffer.buffer = ebuf.buffer;
            entries[4].buffer.offset = ebuf.offset;
            entries[4].buffer.size   = ebuf.size;

            entries[5].type          = GPUResourceType::BUFFER;
            entries[5].binding       = 5;
            entries[5].buffer.buffer = restir_surface_buffers[cur_idx];
            entries[5].buffer.offset = 0;
            entries[5].buffer.size   = surf_size;

            entries[6].type          = GPUResourceType::BUFFER;
            entries[6].binding       = 6;
            entries[6].buffer.buffer = restir_surface_buffers[prev_idx];
            entries[6].buffer.offset = 0;
            entries[6].buffer.size   = surf_size;

            entries[7].type          = GPUResourceType::BUFFER;
            entries[7].binding       = 7;
            entries[7].buffer.buffer = restir_reservoir_buffers[cur_idx];
            entries[7].buffer.offset = 0;
            entries[7].buffer.size   = res_size;

            entries[8].type          = GPUResourceType::BUFFER;
            entries[8].binding       = 8;
            entries[8].buffer.buffer = restir_reservoir_buffers[prev_idx];
            entries[8].buffer.offset = 0;
            entries[8].buffer.size   = res_size;

            entries[9].type          = GPUResourceType::BUFFER;
            entries[9].binding       = 9;
            entries[9].buffer.buffer = restir_temp_reservoir_buffer;
            entries[9].buffer.offset = 0;
            entries[9].buffer.size   = res_size;

            entries[10].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[10].binding = 10;
            entries[10].texture = restir_direct_view;

            entries[11].type          = GPUResourceType::BUFFER;
            entries[11].binding       = 11;
            entries[11].buffer.buffer = mbuf.buffer;
            entries[11].buffer.offset = mbuf.offset;
            entries[11].buffer.size   = mbuf.size;

            auto alloc_bg = [&](const ComputePipelineBundle& pipe) {
                GPUBindGroupDescriptor bg_desc{};
                bg_desc.layout  = pipe.layout.get_bind_group_layout(0);
                bg_desc.entries = entries;
                return fg_ctx->allocate(bg_desc);
            };
            auto bg_initial  = alloc_bg(restir_initial_pipeline);
            auto bg_temporal = alloc_bg(restir_temporal_pipeline);
            auto bg_spatial  = alloc_bg(restir_spatial_pipeline);

            auto command = fg_ctx->cmdlist;
            if (!restir_direct_init) {
                command.resource_barrier(state_transition(restir_direct_tex, undefined_texture_state(), unordered_access_texture_state(GPUBarrierSync::COMPUTE)));
                restir_direct_init = true;
            } else {
                command.resource_barrier(state_transition(restir_direct_tex, shader_resource_texture_state(GPUBarrierSync::COMPUTE), unordered_access_texture_state(GPUBarrierSync::COMPUTE)));
            }

            uint gx = (data.extent.width + 7) / 8;
            uint gy = (data.extent.height + 7) / 8;

            command.set_pipeline(restir_initial_pipeline);
            command.set_bind_group(0, bg_initial);
            command.set_immediates(0, rpush);
            command.dispatch_workgroups(gx, gy, 1);

            command.resource_barrier(state_transition(restir_surface_buffers[cur_idx], unordered_access_buffer_state(GPUBarrierSync::COMPUTE), unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
            command.resource_barrier(state_transition(restir_reservoir_buffers[cur_idx], unordered_access_buffer_state(GPUBarrierSync::COMPUTE), unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

            command.set_pipeline(restir_temporal_pipeline);
            command.set_bind_group(0, bg_temporal);
            command.set_immediates(0, rpush);
            command.dispatch_workgroups(gx, gy, 1);

            command.resource_barrier(state_transition(restir_temp_reservoir_buffer, unordered_access_buffer_state(GPUBarrierSync::COMPUTE), unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

            command.set_pipeline(restir_spatial_pipeline);
            command.set_bind_group(0, bg_spatial);
            command.set_immediates(0, rpush);
            command.dispatch_workgroups(gx, gy, 1);

            command.resource_barrier(state_transition(restir_direct_tex, unordered_access_texture_state(GPUBarrierSync::COMPUTE), shader_resource_texture_state(GPUBarrierSync::COMPUTE)));

            stats.dispatch_calls += 3;
        });
}

void PathTracerRenderer::add_restir_gi_pass(
    const RenderFrameContext& ctx,
    GPUExtent2D               extent,
    GPUTlasHandle             active_tlas,
    bool                      has_surfaces)
{
    struct ReSTIRGIPassData
    {
        GPUExtent2D   extent{};
        GPUTlasHandle active_tlas{};
        uint          frame_index  = 0;
        bool          has_surfaces = false;
        bool          has_history  = false;
    };

    ctx.builder.add_pass<ReSTIRGIPassData>(
        "ReSTIRGIPass",
        [&](ReSTIRGIPassData& data, FrameGraphPassBuilder& pass_builder) {
            data.extent       = extent;
            data.active_tlas  = active_tlas;
            data.frame_index  = accumulated_frames;
            data.has_surfaces = has_surfaces;
            data.has_history  = restir_history_valid;
            pass_builder.preserve();
        },
        [this, &view = ctx.view, &scene = ctx.scene](const ReSTIRGIPassData& data, FrameGraphResources& resources, FrameGraphContext* fg_ctx) {
            (void)resources;
            if (!fg_ctx || !fg_ctx->cmdlist.handle.valid()) return;

            setup_fallback_as(device);

            uint cur_idx  = restir_history_index;
            uint prev_idx = 1u - cur_idx;

            ReSTIRGIPushConstants gpush{};
            gpush.width                  = data.extent.width;
            gpush.height                 = data.extent.height;
            gpush.frame_seed             = data.frame_index * 1999u + 1u;
            gpush.max_bounces            = settings.max_bounces;
            gpush.num_emissive_triangles = scene.emissive_triangle_count;
            gpush.temporal_max_m         = std::max(settings.restir_gi_temporal_max_m, 1u);
            gpush.spatial_neighbors      = settings.restir_gi_spatial_neighbors;
            gpush.spatial_radius         = std::max(settings.restir_gi_spatial_radius, 1.0f);
            gpush.has_history            = data.has_history ? 1u : 0u;
            gpush.has_surfaces           = data.has_surfaces ? 1u : 0u;
            gpush.has_materials          = scene.scene_materials.valid() ? 1u : 0u;

            auto cam_uniforms = CameraUniforms::from_view(view);
            auto cam_slice    = fg_ctx->create_uniform(cam_uniforms, 256);

            BufferSlice vbuf = scene.scene_vbuffer.valid() ? scene.scene_vbuffer : BufferSlice{fallback_vbuffer, 0, sizeof(PathTracerVertex) * 3};
            BufferSlice ibuf = scene.scene_ibuffer.valid() ? scene.scene_ibuffer : BufferSlice{fallback_ibuffer, 0, sizeof(uint) * 3};
            BufferSlice ebuf = scene.emissive_triangles.valid() ? scene.emissive_triangles : BufferSlice{fallback_ebuffer, 0, sizeof(EmissiveTriangle)};
            BufferSlice mbuf = scene.scene_materials.valid() ? scene.scene_materials : BufferSlice{fallback_mbuffer, 0, sizeof(MaterialParams)};

            GPUSize64 surf_size = static_cast<GPUSize64>(data.extent.width) * static_cast<GPUSize64>(data.extent.height) * RESTIR_SURFACE_SAMPLE_SIZE;
            GPUSize64 res_size  = static_cast<GPUSize64>(data.extent.width) * static_cast<GPUSize64>(data.extent.height) * RESTIR_GI_RESERVOIR_SIZE;

            Array<GPUBindGroupEntry, 12> entries{};
            entries[0].type          = GPUResourceType::BUFFER;
            entries[0].binding       = 0;
            entries[0].buffer.buffer = cam_slice.buffer;
            entries[0].buffer.offset = cam_slice.offset;
            entries[0].buffer.size   = sizeof(CameraUniforms);

            entries[1].type    = GPUResourceType::ACCELERATION_STRUCTURE;
            entries[1].binding = 1;
            entries[1].tlas    = data.active_tlas;

            entries[2].type          = GPUResourceType::BUFFER;
            entries[2].binding       = 2;
            entries[2].buffer.buffer = vbuf.buffer;
            entries[2].buffer.offset = vbuf.offset;
            entries[2].buffer.size   = vbuf.size;

            entries[3].type          = GPUResourceType::BUFFER;
            entries[3].binding       = 3;
            entries[3].buffer.buffer = ibuf.buffer;
            entries[3].buffer.offset = ibuf.offset;
            entries[3].buffer.size   = ibuf.size;

            entries[4].type          = GPUResourceType::BUFFER;
            entries[4].binding       = 4;
            entries[4].buffer.buffer = ebuf.buffer;
            entries[4].buffer.offset = ebuf.offset;
            entries[4].buffer.size   = ebuf.size;

            entries[5].type          = GPUResourceType::BUFFER;
            entries[5].binding       = 5;
            entries[5].buffer.buffer = restir_surface_buffers[cur_idx];
            entries[5].buffer.offset = 0;
            entries[5].buffer.size   = surf_size;

            entries[6].type          = GPUResourceType::BUFFER;
            entries[6].binding       = 6;
            entries[6].buffer.buffer = restir_surface_buffers[prev_idx];
            entries[6].buffer.offset = 0;
            entries[6].buffer.size   = surf_size;

            entries[7].type          = GPUResourceType::BUFFER;
            entries[7].binding       = 7;
            entries[7].buffer.buffer = restir_gi_reservoir_buffers[cur_idx];
            entries[7].buffer.offset = 0;
            entries[7].buffer.size   = res_size;

            entries[8].type          = GPUResourceType::BUFFER;
            entries[8].binding       = 8;
            entries[8].buffer.buffer = restir_gi_reservoir_buffers[prev_idx];
            entries[8].buffer.offset = 0;
            entries[8].buffer.size   = res_size;

            entries[9].type          = GPUResourceType::BUFFER;
            entries[9].binding       = 9;
            entries[9].buffer.buffer = restir_gi_temp_reservoir_buffer;
            entries[9].buffer.offset = 0;
            entries[9].buffer.size   = res_size;

            entries[10].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[10].binding = 10;
            entries[10].texture = restir_gi_view;

            entries[11].type          = GPUResourceType::BUFFER;
            entries[11].binding       = 11;
            entries[11].buffer.buffer = mbuf.buffer;
            entries[11].buffer.offset = mbuf.offset;
            entries[11].buffer.size   = mbuf.size;

            auto alloc_bg = [&](const ComputePipelineBundle& pipe) {
                GPUBindGroupDescriptor bg_desc{};
                bg_desc.layout  = pipe.layout.get_bind_group_layout(0);
                bg_desc.entries = entries;
                return fg_ctx->allocate(bg_desc);
            };
            auto bg_initial  = alloc_bg(restir_gi_initial_pipeline);
            auto bg_temporal = alloc_bg(restir_gi_temporal_pipeline);
            auto bg_spatial  = alloc_bg(restir_gi_spatial_pipeline);

            auto command = fg_ctx->cmdlist;
            if (!restir_gi_init) {
                command.resource_barrier(state_transition(restir_gi_tex, undefined_texture_state(), unordered_access_texture_state(GPUBarrierSync::COMPUTE)));
                restir_gi_init = true;
            } else {
                command.resource_barrier(state_transition(restir_gi_tex, shader_resource_texture_state(GPUBarrierSync::COMPUTE), unordered_access_texture_state(GPUBarrierSync::COMPUTE)));
            }

            uint gx = (data.extent.width + 7) / 8;
            uint gy = (data.extent.height + 7) / 8;

            command.set_pipeline(restir_gi_initial_pipeline);
            command.set_bind_group(0, bg_initial);
            command.set_immediates(0, gpush);
            command.dispatch_workgroups(gx, gy, 1);

            if (!data.has_surfaces) {
                command.resource_barrier(state_transition(restir_surface_buffers[cur_idx], unordered_access_buffer_state(GPUBarrierSync::COMPUTE), unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
            }
            command.resource_barrier(state_transition(restir_gi_reservoir_buffers[cur_idx], unordered_access_buffer_state(GPUBarrierSync::COMPUTE), unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

            command.set_pipeline(restir_gi_temporal_pipeline);
            command.set_bind_group(0, bg_temporal);
            command.set_immediates(0, gpush);
            command.dispatch_workgroups(gx, gy, 1);

            command.resource_barrier(state_transition(restir_gi_temp_reservoir_buffer, unordered_access_buffer_state(GPUBarrierSync::COMPUTE), unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

            command.set_pipeline(restir_gi_spatial_pipeline);
            command.set_bind_group(0, bg_spatial);
            command.set_immediates(0, gpush);
            command.dispatch_workgroups(gx, gy, 1);

            command.resource_barrier(state_transition(restir_gi_tex, unordered_access_texture_state(GPUBarrierSync::COMPUTE), shader_resource_texture_state(GPUBarrierSync::COMPUTE)));

            stats.dispatch_calls += 3;
        });
}

void PathTracerRenderer::add_restir_pt_pass(
    const RenderFrameContext& ctx,
    GPUExtent2D               extent,
    GPUTlasHandle             active_tlas,
    bool                      use_radiance_cache)
{
    struct ReSTIRPTPassData
    {
        GPUExtent2D   extent{};
        GPUTlasHandle active_tlas{};
        uint          frame_index        = 0;
        bool          has_history        = false;
        bool          use_radiance_cache = false;
    };

    ctx.builder.add_pass<ReSTIRPTPassData>(
        "ReSTIRPTPass",
        [&](ReSTIRPTPassData& data, FrameGraphPassBuilder& pass_builder) {
            data.extent             = extent;
            data.active_tlas        = active_tlas;
            data.frame_index        = accumulated_frames;
            data.has_history        = restir_history_valid;
            data.use_radiance_cache = use_radiance_cache;
            pass_builder.preserve();
        },
        [this, &view = ctx.view, &scene = ctx.scene](const ReSTIRPTPassData& data, FrameGraphResources& resources, FrameGraphContext* fg_ctx) {
            (void)resources;
            if (!fg_ctx || !fg_ctx->cmdlist.handle.valid()) return;

            setup_fallback_as(device);

            uint cur_idx  = restir_history_index;
            uint prev_idx = 1u - cur_idx;

            ReSTIRPTPushConstants ppush{};
            ppush.width                      = data.extent.width;
            ppush.height                     = data.extent.height;
            ppush.frame_seed                 = data.frame_index * 1999u + 1u;
            ppush.max_bounces                = settings.max_bounces;
            ppush.num_emissive_triangles     = scene.emissive_triangle_count;
            ppush.temporal_max_m             = std::max(settings.restir_pt_temporal_max_m, 1u);
            ppush.spatial_neighbors          = settings.restir_pt_spatial_neighbors;
            ppush.spatial_radius             = std::max(settings.restir_pt_spatial_radius, 1.0f);
            ppush.roughness_threshold        = std::clamp(settings.restir_pt_roughness_threshold, 0.01f, 1.0f);
            ppush.has_history                = data.has_history ? 1u : 0u;
            ppush.has_materials              = scene.scene_materials.valid() ? 1u : 0u;
            ppush.use_radiance_cache         = data.use_radiance_cache ? 1u : 0u;
            ppush.radiance_cache_cell_size   = std::max(settings.radiance_cache_cell_size, 0.01f);
            ppush.radiance_cache_capacity    = data.use_radiance_cache ? radiance_cache_alloc_capacity : 0u;
            ppush.radiance_cache_min_samples = std::max(settings.radiance_cache_min_samples, 1u);

            auto cam_uniforms = CameraUniforms::from_view(view);
            auto cam_slice    = fg_ctx->create_uniform(cam_uniforms, 256);

            BufferSlice vbuf = scene.scene_vbuffer.valid() ? scene.scene_vbuffer : BufferSlice{fallback_vbuffer, 0, sizeof(PathTracerVertex) * 3};
            BufferSlice ibuf = scene.scene_ibuffer.valid() ? scene.scene_ibuffer : BufferSlice{fallback_ibuffer, 0, sizeof(uint) * 3};
            BufferSlice ebuf = scene.emissive_triangles.valid() ? scene.emissive_triangles : BufferSlice{fallback_ebuffer, 0, sizeof(EmissiveTriangle)};
            BufferSlice mbuf = scene.scene_materials.valid() ? scene.scene_materials : BufferSlice{fallback_mbuffer, 0, sizeof(MaterialParams)};

            GPUSize64 surf_size = static_cast<GPUSize64>(data.extent.width) * static_cast<GPUSize64>(data.extent.height) * RESTIR_SURFACE_SAMPLE_SIZE;
            GPUSize64 res_size  = static_cast<GPUSize64>(data.extent.width) * static_cast<GPUSize64>(data.extent.height) * RESTIR_PT_RESERVOIR_SIZE;

            Array<GPUBindGroupEntry, 13> entries{};
            entries[0].type          = GPUResourceType::BUFFER;
            entries[0].binding       = 0;
            entries[0].buffer.buffer = cam_slice.buffer;
            entries[0].buffer.offset = cam_slice.offset;
            entries[0].buffer.size   = sizeof(CameraUniforms);

            entries[1].type    = GPUResourceType::ACCELERATION_STRUCTURE;
            entries[1].binding = 1;
            entries[1].tlas    = data.active_tlas;

            entries[2].type          = GPUResourceType::BUFFER;
            entries[2].binding       = 2;
            entries[2].buffer.buffer = vbuf.buffer;
            entries[2].buffer.offset = vbuf.offset;
            entries[2].buffer.size   = vbuf.size;

            entries[3].type          = GPUResourceType::BUFFER;
            entries[3].binding       = 3;
            entries[3].buffer.buffer = ibuf.buffer;
            entries[3].buffer.offset = ibuf.offset;
            entries[3].buffer.size   = ibuf.size;

            entries[4].type          = GPUResourceType::BUFFER;
            entries[4].binding       = 4;
            entries[4].buffer.buffer = ebuf.buffer;
            entries[4].buffer.offset = ebuf.offset;
            entries[4].buffer.size   = ebuf.size;

            entries[5].type          = GPUResourceType::BUFFER;
            entries[5].binding       = 5;
            entries[5].buffer.buffer = restir_surface_buffers[cur_idx];
            entries[5].buffer.offset = 0;
            entries[5].buffer.size   = surf_size;

            entries[6].type          = GPUResourceType::BUFFER;
            entries[6].binding       = 6;
            entries[6].buffer.buffer = restir_surface_buffers[prev_idx];
            entries[6].buffer.offset = 0;
            entries[6].buffer.size   = surf_size;

            entries[7].type          = GPUResourceType::BUFFER;
            entries[7].binding       = 7;
            entries[7].buffer.buffer = restir_pt_reservoir_buffers[cur_idx];
            entries[7].buffer.offset = 0;
            entries[7].buffer.size   = res_size;

            entries[8].type          = GPUResourceType::BUFFER;
            entries[8].binding       = 8;
            entries[8].buffer.buffer = restir_pt_reservoir_buffers[prev_idx];
            entries[8].buffer.offset = 0;
            entries[8].buffer.size   = res_size;

            entries[9].type          = GPUResourceType::BUFFER;
            entries[9].binding       = 9;
            entries[9].buffer.buffer = restir_pt_temp_reservoir_buffer;
            entries[9].buffer.offset = 0;
            entries[9].buffer.size   = res_size;

            entries[10].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[10].binding = 10;
            entries[10].texture = restir_pt_view;

            entries[11].type          = GPUResourceType::BUFFER;
            entries[11].binding       = 11;
            entries[11].buffer.buffer = mbuf.buffer;
            entries[11].buffer.offset = mbuf.offset;
            entries[11].buffer.size   = mbuf.size;

            entries[12].type          = GPUResourceType::BUFFER;
            entries[12].binding       = 12;
            entries[12].buffer.buffer = radiance_cache_cells;
            entries[12].buffer.offset = 0;
            entries[12].buffer.size   = radiance_cache_alloc_capacity * RADIANCE_CACHE_CELL_SIZE;

            auto alloc_bg = [&](const ComputePipelineBundle& pipe) {
                GPUBindGroupDescriptor bg_desc{};
                bg_desc.layout  = pipe.layout.get_bind_group_layout(0);
                bg_desc.entries = entries;
                return fg_ctx->allocate(bg_desc);
            };
            auto bg_initial  = alloc_bg(restir_pt_initial_pipeline);
            auto bg_temporal = alloc_bg(restir_pt_temporal_pipeline);
            auto bg_spatial  = alloc_bg(restir_pt_spatial_pipeline);

            auto command = fg_ctx->cmdlist;
            if (!restir_pt_init) {
                command.resource_barrier(state_transition(restir_pt_tex, undefined_texture_state(), unordered_access_texture_state(GPUBarrierSync::COMPUTE)));
                restir_pt_init = true;
            } else {
                command.resource_barrier(state_transition(restir_pt_tex, shader_resource_texture_state(GPUBarrierSync::COMPUTE), unordered_access_texture_state(GPUBarrierSync::COMPUTE)));
            }

            uint gx = (data.extent.width + 7) / 8;
            uint gy = (data.extent.height + 7) / 8;

            command.set_pipeline(restir_pt_initial_pipeline);
            command.set_bind_group(0, bg_initial);
            command.set_immediates(0, ppush);
            command.dispatch_workgroups(gx, gy, 1);

            command.resource_barrier(state_transition(restir_surface_buffers[cur_idx], unordered_access_buffer_state(GPUBarrierSync::COMPUTE), unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
            command.resource_barrier(state_transition(restir_pt_reservoir_buffers[cur_idx], unordered_access_buffer_state(GPUBarrierSync::COMPUTE), unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

            command.set_pipeline(restir_pt_temporal_pipeline);
            command.set_bind_group(0, bg_temporal);
            command.set_immediates(0, ppush);
            command.dispatch_workgroups(gx, gy, 1);

            command.resource_barrier(state_transition(restir_pt_temp_reservoir_buffer, unordered_access_buffer_state(GPUBarrierSync::COMPUTE), unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

            command.set_pipeline(restir_pt_spatial_pipeline);
            command.set_bind_group(0, bg_spatial);
            command.set_immediates(0, ppush);
            command.dispatch_workgroups(gx, gy, 1);

            command.resource_barrier(state_transition(restir_pt_tex, unordered_access_texture_state(GPUBarrierSync::COMPUTE), shader_resource_texture_state(GPUBarrierSync::COMPUTE)));

            stats.dispatch_calls += 3;
        });
}

FrameGraphHandle<FrameGraphTexture> PathTracerRenderer::add_path_tracer_pass(
    const RenderFrameContext&           ctx,
    GPUExtent2D                         extent,
    GPUTlasHandle                       active_tlas,
    bool                                use_denoiser,
    bool                                use_restir_di,
    bool                                use_restir_gi,
    bool                                use_restir_pt,
    bool                                use_radiance_cache,
    const GPUTextureDescriptor&         raw_desc,
    FrameGraphHandle<FrameGraphTexture> background_tex)
{
    struct PathTracerPassData
    {
        FrameGraphHandle<FrameGraphTexture> output;
        FrameGraphHandle<FrameGraphTexture> background;
        GPUExtent2D                         extent{};
        GPUTlasHandle                       active_tlas{};
        uint                                sample_index       = 0;
        bool                                use_restir_di      = false;
        bool                                use_restir_gi      = false;
        bool                                use_restir_pt      = false;
        bool                                use_radiance_cache = false;
    };

    auto pt_pass = ctx.builder.add_pass<PathTracerPassData>(
        "PathTracerPass",
        [&](PathTracerPassData& data, FrameGraphPassBuilder& pass_builder) {
            data.extent             = extent;
            data.active_tlas        = active_tlas;
            data.sample_index       = accumulated_frames;
            data.use_restir_di      = use_restir_di;
            data.use_restir_gi      = use_restir_gi;
            data.use_restir_pt      = use_restir_pt;
            data.use_radiance_cache = use_radiance_cache;
            data.background         = pass_builder.sample(background_tex);
            data.output             = pass_builder.create<FrameGraphTexture>(raw_desc);
            data.output             = pass_builder.write(data.output);
        },
        [this, &view = ctx.view, &scene = ctx.scene](const PathTracerPassData& data, FrameGraphResources& resources, FrameGraphContext* fg_ctx) {
            if (!fg_ctx || !fg_ctx->cmdlist.handle.valid()) return;
            if (!path_trace_pipeline.valid()) return;

            auto out_tex = resources.get<FrameGraphTexture>(data.output);
            auto bg_tex  = resources.get<FrameGraphTexture>(data.background);
            if (!out_tex || !bg_tex) return;

            setup_fallback_as(device);

            uint flags = 0u;
            if (settings.enable_vndf_sampling) flags |= 1u;
            if (settings.enable_mis) flags |= 2u;
            if (data.use_restir_di) flags |= 4u;
            if (scene.scene_materials.valid()) flags |= 8u;
            if (data.use_restir_gi) flags |= 16u;
            if (data.use_radiance_cache) flags |= 32u;
            if (scene.environment_map.valid()) flags |= 64u;
            if (data.use_restir_pt) flags |= 128u;

            SceneVolumes sv{};
            sv.init(scene.volumes, *fg_ctx->arena, device);

            PathTracerPushConstants push{};
            push.width                      = data.extent.width;
            push.height                     = data.extent.height;
            push.sample_index               = data.sample_index;
            push.max_bounces                = settings.max_bounces;
            push.frame_seed                 = data.sample_index * 1999u + 1u;
            push.exposure                   = settings.tonemapping.exposure > 0.0f ? settings.tonemapping.exposure : 1.0f;
            push.debug_mode                 = settings.debug_mode;
            push.num_emissive_triangles     = scene.emissive_triangle_count;
            push.samples_per_pixel          = std::max(settings.samples_per_pixel, 1u);
            push.rr_min_depth               = settings.rr_min_depth;
            push.rr_threshold               = settings.rr_threshold;
            push.flags                      = flags;
            push.radiance_cache_cell_size   = std::max(settings.radiance_cache_cell_size, 0.01f);
            push.radiance_cache_capacity    = data.use_radiance_cache ? radiance_cache_alloc_capacity : 0u;
            push.radiance_cache_min_samples = std::max(settings.radiance_cache_min_samples, 1u);
            push.background_mode            = static_cast<uint>(settings.background.mode);
            push.clear_color                = settings.background.clear_color;
            push.volume_count               = sv.volume_count;

            auto cam_uniforms = CameraUniforms::from_view(view);
            auto cam_slice    = fg_ctx->create_uniform(cam_uniforms, 256);

            BufferSlice vbuf = scene.scene_vbuffer.valid() ? scene.scene_vbuffer : BufferSlice{fallback_vbuffer, 0, sizeof(PathTracerVertex) * 3};
            BufferSlice ibuf = scene.scene_ibuffer.valid() ? scene.scene_ibuffer : BufferSlice{fallback_ibuffer, 0, sizeof(uint) * 3};
            BufferSlice ebuf = scene.emissive_triangles.valid() ? scene.emissive_triangles : BufferSlice{fallback_ebuffer, 0, sizeof(EmissiveTriangle)};
            BufferSlice mbuf = scene.scene_materials.valid() ? scene.scene_materials : BufferSlice{fallback_mbuffer, 0, sizeof(MaterialParams)};

            Array<GPUBindGroupEntry, 17> entries{};
            entries[0].type          = GPUResourceType::BUFFER;
            entries[0].binding       = 0;
            entries[0].buffer.buffer = cam_slice.buffer;
            entries[0].buffer.offset = cam_slice.offset;
            entries[0].buffer.size   = sizeof(CameraUniforms);

            entries[1].type    = GPUResourceType::ACCELERATION_STRUCTURE;
            entries[1].binding = 1;
            entries[1].tlas    = data.active_tlas;

            entries[2].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[2].binding = 2;
            entries[2].texture = accumulation_view;

            entries[3].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[3].binding = 3;
            entries[3].texture = out_tex->view;

            entries[4].type          = GPUResourceType::BUFFER;
            entries[4].binding       = 4;
            entries[4].buffer.buffer = vbuf.buffer;
            entries[4].buffer.offset = vbuf.offset;
            entries[4].buffer.size   = vbuf.size;

            entries[5].type          = GPUResourceType::BUFFER;
            entries[5].binding       = 5;
            entries[5].buffer.buffer = ibuf.buffer;
            entries[5].buffer.offset = ibuf.offset;
            entries[5].buffer.size   = ibuf.size;

            entries[6].type          = GPUResourceType::BUFFER;
            entries[6].binding       = 6;
            entries[6].buffer.buffer = ebuf.buffer;
            entries[6].buffer.offset = ebuf.offset;
            entries[6].buffer.size   = ebuf.size;

            entries[7].type    = GPUResourceType::TEXTURE;
            entries[7].binding = 7;
            entries[7].texture = restir_direct_view;

            entries[8].type          = GPUResourceType::BUFFER;
            entries[8].binding       = 8;
            entries[8].buffer.buffer = mbuf.buffer;
            entries[8].buffer.offset = mbuf.offset;
            entries[8].buffer.size   = mbuf.size;

            entries[9].type    = GPUResourceType::TEXTURE;
            entries[9].binding = 9;
            entries[9].texture = restir_gi_view;

            entries[10].type          = GPUResourceType::BUFFER;
            entries[10].binding       = 10;
            entries[10].buffer.buffer = radiance_cache_cells;
            entries[10].buffer.offset = 0;
            entries[10].buffer.size   = radiance_cache_alloc_capacity * RADIANCE_CACHE_CELL_SIZE;

            entries[11].type          = GPUResourceType::BUFFER;
            entries[11].binding       = 11;
            entries[11].buffer.buffer = radiance_cache_accum;
            entries[11].buffer.offset = 0;
            entries[11].buffer.size   = radiance_cache_alloc_capacity * RADIANCE_CACHE_ACCUM_SIZE;

            entries[12].type    = GPUResourceType::TEXTURE;
            entries[12].binding = 12;
            entries[12].texture = bg_tex->view;

            entries[13].type    = GPUResourceType::TEXTURE;
            entries[13].binding = 13;
            entries[13].texture = scene.environment_map.valid() ? scene.environment_map : fallback_env_view.handle;

            entries[14].type    = GPUResourceType::SAMPLER;
            entries[14].binding = 14;
            entries[14].sampler = env_sampler.handle;

            entries[15].type    = GPUResourceType::BUFFER;
            entries[15].binding = 15;
            entries[15].buffer  = sv.volumes_slice;

            entries[16].type    = GPUResourceType::TEXTURE;
            entries[16].binding = 16;
            entries[16].texture = restir_pt_view;

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.layout  = path_trace_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = fg_ctx->allocate(bg_desc);

            auto command = fg_ctx->cmdlist;
            if (data.use_radiance_cache && radiance_cache_needs_clear && radiance_cache_pipeline.valid()) {
                RadianceCachePushConstants rc_push{};
                rc_push.capacity    = radiance_cache_alloc_capacity;
                rc_push.frame_index = data.sample_index;
                rc_push.max_samples = std::max(settings.radiance_cache_max_samples, 1u);
                rc_push.max_age     = std::max(settings.radiance_cache_max_age, 1u);
                rc_push.cell_size   = std::max(settings.radiance_cache_cell_size, 0.01f);
                rc_push.clear_only  = 1u;

                Array<GPUBindGroupEntry, 2> rc_entries{};
                rc_entries[0].type          = GPUResourceType::BUFFER;
                rc_entries[0].binding       = 0;
                rc_entries[0].buffer.buffer = radiance_cache_cells;
                rc_entries[0].buffer.offset = 0;
                rc_entries[0].buffer.size   = radiance_cache_alloc_capacity * RADIANCE_CACHE_CELL_SIZE;

                rc_entries[1].type          = GPUResourceType::BUFFER;
                rc_entries[1].binding       = 1;
                rc_entries[1].buffer.buffer = radiance_cache_accum;
                rc_entries[1].buffer.offset = 0;
                rc_entries[1].buffer.size   = radiance_cache_alloc_capacity * RADIANCE_CACHE_ACCUM_SIZE;

                GPUBindGroupDescriptor rc_bg_desc{};
                rc_bg_desc.layout  = radiance_cache_pipeline.layout.get_bind_group_layout(0);
                rc_bg_desc.entries = rc_entries;
                auto rc_bg         = fg_ctx->allocate(rc_bg_desc);

                command.set_pipeline(radiance_cache_pipeline);
                command.set_bind_group(0, rc_bg);
                command.set_immediates(0, rc_push);
                command.dispatch_workgroups((radiance_cache_alloc_capacity + 63u) / 64u, 1, 1);
                command.resource_barrier(state_transition(radiance_cache_cells, unordered_access_buffer_state(GPUBarrierSync::COMPUTE), shader_resource_buffer_state(GPUBarrierSync::COMPUTE)));
                command.resource_barrier(state_transition(radiance_cache_accum, unordered_access_buffer_state(GPUBarrierSync::COMPUTE), unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
                radiance_cache_needs_clear = false;
            }
            if (!accumulation_initialized) {
                command.resource_barrier(state_transition(accumulation_tex, undefined_texture_state(), unordered_access_texture_state(GPUBarrierSync::COMPUTE)));
                accumulation_initialized = true;
            }
            if (!data.use_restir_di && !restir_direct_init) {
                command.resource_barrier(state_transition(restir_direct_tex, undefined_texture_state(), shader_resource_texture_state(GPUBarrierSync::COMPUTE)));
                restir_direct_init = true;
            }
            if (!data.use_restir_gi && !restir_gi_init) {
                command.resource_barrier(state_transition(restir_gi_tex, undefined_texture_state(), shader_resource_texture_state(GPUBarrierSync::COMPUTE)));
                restir_gi_init = true;
            }
            if (!data.use_restir_pt && !restir_pt_init) {
                command.resource_barrier(state_transition(restir_pt_tex, undefined_texture_state(), shader_resource_texture_state(GPUBarrierSync::COMPUTE)));
                restir_pt_init = true;
            }
            command.set_pipeline(path_trace_pipeline);
            command.set_bind_group(0, bg);
            command.set_immediates(0, push);
            command.dispatch_workgroups((data.extent.width + 7) / 8, (data.extent.height + 7) / 8, 1);
        });

    return pt_pass.output;
}

void PathTracerRenderer::add_radiance_cache_pass(
    const RenderFrameContext&           ctx,
    FrameGraphHandle<FrameGraphTexture> after_pass)
{
    struct RadianceCachePassData
    {
        FrameGraphHandle<FrameGraphTexture> dep;
        uint                                frame_index = 0;
    };

    ctx.builder.add_pass<RadianceCachePassData>(
        "RadianceCacheResolvePass",
        [&](RadianceCachePassData& data, FrameGraphPassBuilder& pass_builder) {
            data.frame_index = accumulated_frames;
            if (after_pass.valid()) {
                data.dep = pass_builder.read(after_pass, FrameGraphReadOp::NOP);
            }
            pass_builder.preserve();
        },
        [this](const RadianceCachePassData& data, FrameGraphResources&, FrameGraphContext* fg_ctx) {
            if (!fg_ctx || !fg_ctx->cmdlist.handle.valid()) return;
            if (!radiance_cache_pipeline.valid()) return;

            RadianceCachePushConstants push{};
            push.capacity    = radiance_cache_alloc_capacity;
            push.frame_index = data.frame_index;
            push.max_samples = std::max(settings.radiance_cache_max_samples, 1u);
            push.max_age     = std::max(settings.radiance_cache_max_age, 1u);
            push.cell_size   = std::max(settings.radiance_cache_cell_size, 0.01f);
            push.clear_only  = 0u;

            Array<GPUBindGroupEntry, 2> entries{};
            entries[0].type          = GPUResourceType::BUFFER;
            entries[0].binding       = 0;
            entries[0].buffer.buffer = radiance_cache_cells;
            entries[0].buffer.offset = 0;
            entries[0].buffer.size   = radiance_cache_alloc_capacity * RADIANCE_CACHE_CELL_SIZE;

            entries[1].type          = GPUResourceType::BUFFER;
            entries[1].binding       = 1;
            entries[1].buffer.buffer = radiance_cache_accum;
            entries[1].buffer.offset = 0;
            entries[1].buffer.size   = radiance_cache_alloc_capacity * RADIANCE_CACHE_ACCUM_SIZE;

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.layout  = radiance_cache_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = fg_ctx->allocate(bg_desc);

            auto command = fg_ctx->cmdlist;
            command.resource_barrier(state_transition(radiance_cache_cells, shader_resource_buffer_state(GPUBarrierSync::COMPUTE), unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
            command.resource_barrier(state_transition(radiance_cache_accum, unordered_access_buffer_state(GPUBarrierSync::COMPUTE), unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
            command.set_pipeline(radiance_cache_pipeline);
            command.set_bind_group(0, bg);
            command.set_immediates(0, push);
            command.dispatch_workgroups((radiance_cache_alloc_capacity + 63u) / 64u, 1, 1);
            command.resource_barrier(state_transition(radiance_cache_cells, unordered_access_buffer_state(GPUBarrierSync::COMPUTE), shader_resource_buffer_state(GPUBarrierSync::COMPUTE)));
        });
}

FrameGraphHandle<FrameGraphTexture> PathTracerRenderer::add_atrous_denoise_passes(
    const RenderFrameContext&           ctx,
    GPUExtent2D                         extent,
    const GPUTextureDescriptor&         raw_desc,
    FrameGraphHandle<FrameGraphTexture> input)
{
    struct AtrousPassData
    {
        FrameGraphHandle<FrameGraphTexture> input;
        FrameGraphHandle<FrameGraphTexture> output;
    };

    uint                                total_iters  = std::clamp(settings.denoiser_iterations, 1u, 5u);
    FrameGraphHandle<FrameGraphTexture> current_src  = input;
    FrameGraphHandle<FrameGraphTexture> final_output = input;

    for (uint i = 0; i < total_iters; ++i) {
        bool   is_last   = (i == total_iters - 1);
        int    step      = 1 << i;
        String pass_name = "AtrousDenoise_" + std::to_string(i);

        auto atrous_pass = ctx.builder.add_pass<AtrousPassData>(
            pass_name,
            [&, current_src, is_last, i](AtrousPassData& data, FrameGraphPassBuilder& pass_builder) {
                data.input  = pass_builder.sample(current_src);
                auto desc   = raw_desc;
                desc.label  = "atrous_step";
                data.output = pass_builder.create<FrameGraphTexture>(desc);
                data.output = pass_builder.write(data.output);
            },
            [this, extent, i, step](const AtrousPassData& data, FrameGraphResources& resources, FrameGraphContext* fg_ctx) {
                if (!fg_ctx || !fg_ctx->cmdlist.handle.valid()) return;

                auto in_tex  = resources.get<FrameGraphTexture>(data.input);
                auto out_tex = resources.get<FrameGraphTexture>(data.output);
                if (!in_tex || !out_tex) return;

                AtrousPushConstants push{};
                push.width     = extent.width;
                push.height    = extent.height;
                push.step_size = step;
                push.sigma_l   = settings.denoiser_sigma_luma;
                push.sigma_n   = settings.denoiser_sigma_normal;
                push.sigma_z   = settings.denoiser_sigma_depth;
                push.iteration = i;

                Array<GPUBindGroupEntry, 2> entries{};
                entries[0].type    = GPUResourceType::TEXTURE;
                entries[0].binding = 0;
                entries[0].texture = in_tex->view;

                entries[1].type    = GPUResourceType::STORAGE_TEXTURE;
                entries[1].binding = 1;
                entries[1].texture = out_tex->view;

                GPUBindGroupDescriptor bg_desc{};
                bg_desc.layout  = atrous_pipeline.layout.get_bind_group_layout(0);
                bg_desc.entries = entries;
                auto bg         = fg_ctx->allocate(bg_desc);

                auto command = fg_ctx->cmdlist;
                command.set_pipeline(atrous_pipeline);
                command.set_bind_group(0, bg);
                command.set_immediates(0, push);
                command.dispatch_workgroups((extent.width + 7) / 8, (extent.height + 7) / 8, 1);
                stats.dispatch_calls++;
            });

        current_src  = atrous_pass.output;
        final_output = atrous_pass.output;
    }

    return final_output;
}
