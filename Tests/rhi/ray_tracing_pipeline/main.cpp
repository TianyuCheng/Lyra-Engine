#include "helper.h"

CString ray_tracing_pipeline_program = R"""(
import lyra;

struct Camera
{
    float4x4 proj;
    float4x4 view;
    float4x4 view_inv;
    float4x4 proj_inv;
};

struct RayPayload
{
    float4 color;
};

[[lyra::binding(0, 0)]]
ConstantBuffer<Camera> camera;

[[lyra::binding(1, 0)]]
RaytracingAccelerationStructure tlas;

[[lyra::binding(2, 0)]]
RWTexture2D<float4> output;

[shader("raygeneration")]
void raygen_main()
{
    uint2 idx = DispatchRaysIndex().xy;
    uint2 dim = DispatchRaysDimensions().xy;

    float2 uv = (float2(idx) + 0.5) / float2(dim);
    float2 ndc = uv * 2.0 - 1.0;
    ndc.y = -ndc.y;

    float4 target = mul(float4(ndc, 1.0, 1.0), camera.proj_inv);
    float3 direction = mul(float4(normalize(target.xyz / target.w), 0.0), camera.view_inv).xyz;
    float3 origin = mul(float4(0.0, 0.0, 0.0, 1.0), camera.view_inv).xyz;

    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = normalize(direction);
    ray.TMin = 0.001;
    ray.TMax = 10000.0;

    RayPayload payload;
    payload.color = float4(0.0, 0.0, 0.0, 0.0);
    TraceRay(tlas, RAY_FLAG_NONE, 0xFF, 0, 1, 0, ray, payload);
    output[idx] = payload.color;
}

[shader("miss")]
void miss_main(inout RayPayload payload)
{
    payload.color = float4(0.0, 0.0, 0.0, 0.0);
}

[shader("closesthit")]
void closesthit_main(inout RayPayload payload, in BuiltInTriangleIntersectionAttributes attr)
{
    float2 bary = attr.barycentrics;
    float3 color = float3(1.0 - bary.x - bary.y, bary.x, bary.y);
    payload.color = float4(color, 1.0);
}
)""";

struct CameraUniform
{
    glm::mat4 proj;
    glm::mat4 view;
    glm::mat4 view_inv;
    glm::mat4 proj_inv;
};

static GPUSize64 align_up(GPUSize64 value, GPUSize64 alignment)
{
    if (alignment <= 1) return value;
    return (value + alignment - 1) & ~(alignment - 1);
}

struct RayTracingPipelineApp : public TestApp
{
    Uniform                    uniform;
    Geometry                   geometry;
    GPUBlas                    blas;
    GPUTlas                    tlas;
    GPUBuffer                  scratch;
    GPUBuffer                  sbt_buffer;
    GPUShaderModule            raygen_shader;
    GPUShaderModule            miss_shader;
    GPUShaderModule            chit_shader;
    Vector<GPUBindGroupLayout> blayouts;
    GPUPipelineLayout          playout;
    GPURayTracingPipeline      rt_pipeline;
    GPUBindGroup               bind_group;

    GPUShaderBindingTableRegion sbt_raygen = {};
    GPUShaderBindingTableRegion sbt_miss   = {};
    GPUShaderBindingTableRegion sbt_hit    = {};

    explicit RayTracingPipelineApp(const TestAppDescriptor& desc) : TestApp(desc)
    {
        if (skipped) return;
        setup_buffers();
        setup_as();
        setup_pipeline();
        setup_sbt();
        setup_output();
        build_as();
    }

    ~RayTracingPipelineApp() override
    {
        if (skipped) return;
        auto& device = RHI::get_current_device();
        device.wait();
        if (rt_pipeline.valid()) rt_pipeline.destroy();
        if (playout.valid()) playout.destroy();
        for (auto& bl : blayouts) {
            if (bl.valid()) bl.destroy();
        }
        if (raygen_shader.valid()) raygen_shader.destroy();
        if (miss_shader.valid()) miss_shader.destroy();
        if (chit_shader.valid()) chit_shader.destroy();
        if (sbt_buffer.valid()) sbt_buffer.destroy();
        if (scratch.valid()) scratch.destroy();
        if (tlas.valid()) tlas.destroy();
        if (blas.valid()) blas.destroy();
        if (geometry.vbuffer.valid()) geometry.vbuffer.destroy();
        if (geometry.ibuffer.valid()) geometry.ibuffer.destroy();
        if (uniform.ubuffer.valid()) uniform.ubuffer.destroy();
    }

    void setup_buffers()
    {
        auto& device = RHI::get_current_device();

        uint  width  = desc.width;
        uint  height = desc.height;
        float fovy   = 1.05f;
        float aspect = float(width) / float(height);

        geometry = Geometry::create_cube();

        uniform.ubuffer = execute([&]() {
            auto desc               = GPUBufferDescriptor{};
            desc.label              = "camera";
            desc.size               = sizeof(CameraUniform);
            desc.usage              = GPUBufferUsage::UNIFORM | GPUBufferUsage::MAP_WRITE;
            desc.mapped_at_creation = true;
            return device.create_buffer(desc);
        });

        glm::mat4 proj = glm::perspective(fovy, aspect, 0.1f, 100.0f);
        glm::mat4 view = glm::lookAt(glm::vec3(3.0, 3.0, 3.0f), glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));

        auto mapped           = uniform.ubuffer.get_mapped_range<CameraUniform>();
        mapped.at(0).proj     = proj;
        mapped.at(0).view     = view;
        mapped.at(0).proj_inv = glm::inverse(proj);
        mapped.at(0).view_inv = glm::inverse(view);
    }

    void setup_as()
    {
        auto& device = RHI::get_current_device();

        // BLAS
        blas = execute([&]() {
            GPUBlasDescriptor desc = {};
            desc.label             = "cube_blas";
            desc.flags             = GPUBVHFlag::PREFER_FAST_TRACE;

            GPUBlasGeometrySizeDescriptor size = {};
            size.type                          = GPUBlasType::TRIANGLE;
            size.triangles.flags               = GPUBVHGeometryFlag::BVH_OPAQUE;
            size.triangles.vertex_format       = GPUVertexFormat::FLOAT32x3;
            size.triangles.vertex_count        = 24;
            size.triangles.index_count         = 36;
            size.triangles.index_format        = GPUIndexFormat::UINT32;

            return device.create_blas(desc, {size});
        });

        // TLAS
        tlas = execute([&]() {
            GPUTlasDescriptor desc = {};
            desc.label             = "scene_tlas";
            desc.flags             = GPUBVHFlag::PREFER_FAST_TRACE;
            desc.max_instances     = 1;
            return device.create_tlas(desc);
        });

        // scratch buffer
        scratch = execute([&]() {
            auto blas_sizes = device.get_blas_sizes(blas);
            auto tlas_sizes = device.get_tlas_sizes(tlas);
            auto size       = std::max(blas_sizes.build_size, tlas_sizes.build_size);

            GPUBufferDescriptor desc = {};
            desc.label               = "as_scratch";
            desc.size                = size;
            desc.usage               = GPUBufferUsage::STORAGE;
            desc.virtual_address     = true;
            return device.create_buffer(desc);
        });
    }

    void setup_pipeline()
    {
        auto& device = RHI::get_current_device();

        auto module = execute([&]() {
            auto desc   = CompileDescriptor{};
            desc.module = "raytracing_pipeline";
            desc.path   = "raytracing_pipeline.slang";
            desc.source = ray_tracing_pipeline_program;
            return compiler->compile(desc);
        });

        auto reflection = compiler->reflect({
            {*module, "raygen_main"},
            {*module, "miss_main"},
            {*module, "closesthit_main"},
        });

        auto make_shader = [&](CString entry) -> GPUShaderModule {
            auto code = (*module)->get_shader_blob(entry);
            REQUIRE(code.has_value());
            GPUShaderModuleDescriptor sdesc{};
            sdesc.label = entry;
            sdesc.size  = code->size;
            sdesc.data  = code->data;
            return device.create_shader_module(sdesc);
        };

        raygen_shader = make_shader("raygen_main");
        miss_shader   = make_shader("miss_main");
        chit_shader   = make_shader("closesthit_main");

        if (auto bg_layouts = (*reflection)->get_bind_group_layouts()) {
            blayouts.reserve(bg_layouts->size());
            for (const auto& bld : *bg_layouts) {
                blayouts.push_back(device.create_bind_group_layout(bld));
            }
        }

        Vector<GPUBindGroupLayoutHandle> layout_handles;
        layout_handles.reserve(blayouts.size());
        for (const auto& bl : blayouts) {
            layout_handles.push_back(bl);
        }

        GPUPipelineLayoutDescriptor pld{};
        pld.label              = "rt_pipeline_layout";
        pld.bind_group_layouts = layout_handles;
        pld.immediate_size     = (*reflection)->get_immediate_size().value_or(0);
        playout                = device.create_pipeline_layout(pld);

        GPUProgrammableStage miss_stages[] = {
            {miss_shader, "miss_main"},
        };
        GPURayTracingHitGroup hit_groups[] = {
            {.name = "HitGroup", .closest_hit = {chit_shader, "closesthit_main"}},
        };

        GPURayTracingPipelineDescriptor rt_desc{};
        rt_desc.label               = "rt_pipeline";
        rt_desc.layout              = playout;
        rt_desc.raygen              = {raygen_shader, "raygen_main"};
        rt_desc.miss                = miss_stages;
        rt_desc.hit_groups          = hit_groups;
        rt_desc.max_recursion_depth = 1;
        rt_desc.max_payload_size    = sizeof(float) * 4;
        rt_desc.max_attribute_size  = sizeof(float) * 2;
        rt_pipeline                 = device.create_raytracing_pipeline(rt_desc);
        REQUIRE(rt_pipeline.valid());
    }

    void setup_sbt()
    {
        auto& device = RHI::get_current_device();
        auto  props  = adapter.properties;

        const GPUSize64 handle_size  = props.shader_group_handle_size;
        const GPUSize64 handle_align = props.shader_group_handle_alignment;
        const GPUSize64 base_align   = props.shader_group_base_alignment;

        const GPUSize64 raygen_stride = align_up(handle_size, base_align);
        const GPUSize64 miss_stride   = align_up(handle_size, handle_align);
        const GPUSize64 hit_stride    = align_up(handle_size, handle_align);

        const GPUSize64 raygen_offset = 0;
        const GPUSize64 miss_offset   = align_up(raygen_offset + raygen_stride, base_align);
        const GPUSize64 hit_offset    = align_up(miss_offset + miss_stride, base_align);
        const GPUSize64 sbt_size      = hit_offset + hit_stride;

        constexpr uint  group_count = 3;
        Vector<uint8_t> handles(static_cast<usize>(group_count * handle_size));
        REQUIRE(rt_pipeline.get_shader_group_handles(0, group_count, handles.size(), handles.data()));

        GPUBufferDescriptor buf_desc{};
        buf_desc.label              = "sbt_buffer";
        buf_desc.size               = sbt_size;
        buf_desc.usage              = GPUBufferUsage::SHADER_BINDING_TABLE | GPUBufferUsage::MAP_WRITE;
        buf_desc.mapped_at_creation = true;
        buf_desc.virtual_address    = true;
        sbt_buffer                  = device.create_buffer(buf_desc);

        auto mapped = sbt_buffer.get_mapped_range();
        auto dst    = reinterpret_cast<uint8_t*>(mapped.data);
        std::memset(dst, 0, static_cast<usize>(sbt_size));
        std::memcpy(dst + raygen_offset, handles.data() + 0 * handle_size, static_cast<usize>(handle_size));
        std::memcpy(dst + miss_offset, handles.data() + 1 * handle_size, static_cast<usize>(handle_size));
        std::memcpy(dst + hit_offset, handles.data() + 2 * handle_size, static_cast<usize>(handle_size));
        sbt_buffer.unmap();

        sbt_raygen = {sbt_buffer, raygen_offset, raygen_stride, raygen_stride};
        sbt_miss   = {sbt_buffer, miss_offset, miss_stride, miss_stride};
        sbt_hit    = {sbt_buffer, hit_offset, hit_stride, hit_stride};
    }

    void setup_output()
    {
        auto& device = RHI::get_current_device();

        Array<GPUBindGroupEntry, 3> entries = {};

        entries[0].type          = GPUResourceType::BUFFER;
        entries[0].binding       = 0;
        entries[0].buffer.buffer = uniform.ubuffer;
        entries[0].buffer.offset = 0;
        entries[0].buffer.size   = sizeof(CameraUniform);

        entries[1].type    = GPUResourceType::ACCELERATION_STRUCTURE;
        entries[1].binding = 1;
        entries[1].tlas    = tlas;

        entries[2].type    = GPUResourceType::STORAGE_TEXTURE;
        entries[2].binding = 2;
        entries[2].texture = render_target.view;

        GPUBindGroupDescriptor bg_desc = {};
        bg_desc.layout                 = blayouts.at(0);
        bg_desc.heap                   = bheap;
        bg_desc.entries                = entries;

        bind_group = device.create_bind_group(bg_desc);
    }

    void build_as()
    {
        auto& device = RHI::get_current_device();

        auto cmd = execute([&]() {
            GPUCommandBufferDescriptor desc = {};
            desc.queue                      = GPUQueueType::DEFAULT;
            return device.create_command_buffer(desc);
        });

        GPUBlasTriangleGeometry tri = {};
        tri.size.flags              = GPUBVHGeometryFlag::BVH_OPAQUE;
        tri.size.vertex_format      = GPUVertexFormat::FLOAT32x3;
        tri.size.vertex_count       = 24;
        tri.size.index_count        = 36;
        tri.size.index_format       = GPUIndexFormat::UINT32;
        tri.vertex_buffer           = geometry.vbuffer;
        tri.vertex_stride           = sizeof(Vertex);
        tri.first_vertex            = 0;
        tri.index_buffer            = geometry.ibuffer;
        tri.first_index             = 0;

        GPUBlasBuildEntry blas_entry    = {};
        blas_entry.blas                 = blas;
        blas_entry.geometries.type      = GPUBlasType::TRIANGLE;
        blas_entry.geometries.triangles = tri;

        cmd.build_blases(scratch, blas_entry);

        auto blas_sizes = device.get_blas_sizes(blas);
        auto tlas_sizes = device.get_tlas_sizes(tlas);
        auto size       = std::max(blas_sizes.build_size, tlas_sizes.build_size);

        GPUBufferBarrier barrier = {};
        barrier.buffer           = scratch;
        barrier.size             = size;
        barrier.src_sync         = GPUBarrierSync::ACCELERATION_STRUCTURE_BUILD;
        barrier.dst_sync         = GPUBarrierSync::ACCELERATION_STRUCTURE_BUILD;
        barrier.src_access       = GPUBarrierAccess::ACCELERATION_STRUCTURE_WRITE;
        barrier.dst_access       = GPUBarrierAccess::ACCELERATION_STRUCTURE_READ;
        cmd.resource_barrier(barrier);

        GPUTlasInstance instance = {};
        std::memset(instance.transform, 0, sizeof(instance.transform));
        instance.transform[0][0] = 1.0f;
        instance.transform[1][1] = 1.0f;
        instance.transform[2][2] = 1.0f;
        instance.custom_data     = 0;
        instance.mask            = 0xFF;
        instance.blas            = blas;

        Vector<GPUTlasInstance> instances;
        instances.push_back(instance);

        GPUTlasBuildEntry tlas_entry = {};
        tlas_entry.tlas              = tlas;
        tlas_entry.instances         = instances;

        cmd.build_tlases(scratch, tlas_entry);
        cmd.submit();
        device.wait();
    }

    void render(const GPUSurfaceTexture& backbuffer) override
    {
        auto& device = RHI::get_current_device();
        auto  cmd    = execute([&]() {
            GPUCommandBufferDescriptor desc{};
            desc.queue = GPUQueueType::DEFAULT;
            return device.create_command_buffer(desc);
        });

        if (desc.window) {
            cmd.wait(backbuffer.available, GPUBarrierSync::RAYTRACING);
            cmd.signal(backbuffer.complete, GPUBarrierSync::COPY);
        }

        cmd.resource_barrier(state_transition(render_target.texture, undefined_texture_state(), unordered_access_texture_state(GPUBarrierSync::RAYTRACING)));

        cmd.set_pipeline(rt_pipeline);
        cmd.set_bind_group(0, bind_group);

        GPUTraceRaysDescriptor trace_desc{};
        trace_desc.raygen = sbt_raygen;
        trace_desc.miss   = sbt_miss;
        trace_desc.hit    = sbt_hit;
        trace_desc.width  = desc.width;
        trace_desc.height = desc.height;
        trace_desc.depth  = 1;
        cmd.trace_rays(trace_desc);

        if (desc.window) {
            GPUTexelCopyTextureInfo src{};
            src.texture = render_target.texture;
            src.aspect  = GPUTextureAspect::COLOR;

            GPUTexelCopyTextureInfo dst{};
            dst.texture = backbuffer.texture;
            dst.aspect  = GPUTextureAspect::COLOR;

            cmd.resource_barrier(state_transition(render_target.texture, unordered_access_texture_state(GPUBarrierSync::RAYTRACING), copy_src_texture_state()));
            cmd.resource_barrier(state_transition(backbuffer.texture, undefined_texture_state(), copy_dst_texture_state()));
            cmd.copy_texture_to_texture(src, dst, render_target.copy_ext());
            cmd.resource_barrier(state_transition(backbuffer.texture, copy_dst_texture_state(), present_src_texture_state()));
        } else {
            cmd.resource_barrier(state_transition(render_target.texture, unordered_access_texture_state(GPUBarrierSync::RAYTRACING), copy_src_texture_state()));
            cmd.copy_texture_to_buffer(render_target.copy_src(), render_target.copy_dst(), render_target.copy_ext());
        }

        cmd.submit();
    }
};

#ifdef LYRA_VULKAN_SUPPORT
TEST_CASE("rhi::vulkan::ray_tracing_pipeline" * doctest::description("Basic ray tracing using ray tracing pipelines."))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    desc.features      = {GPUFeatureName::ACCELERATION_STRUCTURE, GPUFeatureName::RAYTRACING_PIPELINE};
    RayTracingPipelineApp(desc).run();
}
#endif

#ifdef WIN32
TEST_CASE("rhi::d3d12::ray_tracing_pipeline" * doctest::description("Basic ray tracing using ray tracing pipelines."))
{
    TestAppDescriptor desc{};
    desc.name          = "d3d12";
    desc.window        = false;
    desc.backend       = RHIBackend::D3D12;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    desc.features      = {GPUFeatureName::ACCELERATION_STRUCTURE, GPUFeatureName::RAYTRACING_PIPELINE};
    RayTracingPipelineApp(desc).run();
}
#endif

TEST_CASE("rhi::softgpu::ray_tracing_pipeline" * doctest::description("Basic ray tracing using ray tracing pipelines on Software backend."))
{
    TestAppDescriptor desc{};
    desc.name           = "softgpu";
    desc.window         = false;
    desc.backend        = RHIBackend::SOFTGPU;
    desc.compile_target = CompileTarget::HOST;
    desc.width          = 640;
    desc.height         = 480;
    desc.rhi_flags      = RHIFlag::DEBUG;
    desc.compile_flags  = CompileFlag::DEBUG;
    desc.features       = {GPUFeatureName::ACCELERATION_STRUCTURE, GPUFeatureName::RAYTRACING_PIPELINE};
    RayTracingPipelineApp(desc).run();
}
