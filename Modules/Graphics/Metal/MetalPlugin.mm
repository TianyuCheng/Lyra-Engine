#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Plugin.h>
#include <Lyra/Graphics/RHIInterop.h>

#include "MetalUtils.h"

using namespace lyra;

static void* get_native_buffer(GPUBufferHandle buffer)
{
    return buffer.valid()
               ? (__bridge void*)fetch_resource(get_rhi()->buffers, buffer).buffer
               : nullptr;
}

static void* get_native_texture(GPUTextureHandle texture)
{
    return texture.valid()
               ? (__bridge void*)fetch_resource(get_rhi()->textures, texture).texture
               : nullptr;
}

static void* get_native_command_buffer(GPUCommandEncoderHandle cmd)
{
    return cmd.valid()
               ? (__bridge void*)get_rhi()->current_frame().command(cmd).command_buffer
               : nullptr;
}

CString get_api_name()
{
    return "Metal";
}

bool get_interop(RHIInterop& out)
{
    auto rhi = get_rhi();
    if (!rhi || rhi->device == nil)
        return false;

    out.adapter            = (__bridge void*)rhi->device;
    out.device             = (__bridge void*)rhi->device;
    out.get_buffer         = get_native_buffer;
    out.get_texture        = get_native_texture;
    out.get_command_buffer = get_native_command_buffer;
    return true;
}

bool api::create_surface(GPUSurfaceHandle& handle, const GPUSurfaceDescriptor& desc)
{
    auto rhi = get_rhi();

    // create the swapchain (which wraps CAMetalLayer)
    auto obj = MetalSwapchain(desc);
    if (!obj.valid()) {
        get_logger()->error("Failed to create Metal surface/swapchain");
        return false;
    }

    handle = GPUSurfaceHandle::create(rhi->swapchains.add(obj));
    get_logger()->info("Metal surface created: {}x{}", obj.extent.width, obj.extent.height);
    return true;
}

void api::delete_surface(GPUSurfaceHandle handle)
{
    get_rhi()->swapchains.remove(handle.to_slotmap_handle<MetalSwapchain>());
}

bool api::get_surface_extent(GPUSurfaceHandle surface, GPUExtent2D& extent)
{
    auto  rhi     = get_rhi();
    auto& swp     = fetch_resource(rhi->swapchains, surface);
    extent.width  = swp.extent.width;
    extent.height = swp.extent.height;
    return true;
}

bool api::get_surface_format(GPUSurfaceHandle surface, GPUTextureFormat& format)
{
    auto  rhi = get_rhi();
    auto& swp = fetch_resource(rhi->swapchains, surface);
    format    = swp.rhi_format;
    return true;
}

uint api::get_surface_frames(GPUSurfaceHandle surface)
{
    auto  rhi = get_rhi();
    auto& swp = fetch_resource(rhi->swapchains, surface);
    return static_cast<uint>(swp.frames.size());
}

bool api::create_buffer(GPUBufferHandle& handle, const GPUBufferDescriptor& desc)
{
    auto rhi = get_rhi();
    auto obj = MetalBuffer(desc);
    auto ind = rhi->buffers.add(obj);
    handle   = GPUBufferHandle::create(ind);
    return obj.valid();
}

void api::delete_buffer(GPUBufferHandle handle)
{
    get_rhi()->buffers.remove(handle.to_slotmap_handle<MetalBuffer>());
}

void api::map_buffer(GPUBufferHandle buffer, GPUMapMode, GPUSize64 offset, GPUSize64 size)
{
    auto& buf = fetch_resource(get_rhi()->buffers, buffer);
    buf.map(offset, size);
}

void api::unmap_buffer(GPUBufferHandle buffer)
{
    auto& buf = fetch_resource(get_rhi()->buffers, buffer);
    buf.unmap();
}

void api::get_mapped_state(GPUBufferHandle buffer, GPUMapState& state)
{
    auto& buf = fetch_resource(get_rhi()->buffers, buffer);
    state     = buf.mapped() ? GPUMapState::MAPPED : GPUMapState::UNMAPPED;
}

void api::get_mapped_range(GPUBufferHandle buffer, MappedBufferRange& range)
{
    auto& buf  = fetch_resource(get_rhi()->buffers, buffer);
    range.data = buf.mapped_data;
    range.size = buf.mapped_size;
}

bool api::create_sampler(GPUSamplerHandle& handle, const GPUSamplerDescriptor& desc)
{
    auto rhi = get_rhi();
    auto obj = MetalSampler(desc);
    auto ind = rhi->samplers.add(obj);
    handle   = GPUSamplerHandle::create(ind);
    return obj.valid();
}

void api::delete_sampler(GPUSamplerHandle handle)
{
    get_rhi()->samplers.remove(handle.to_slotmap_handle<MetalSampler>());
}

bool api::create_texture(GPUTextureHandle& handle, const GPUTextureDescriptor& desc)
{
    auto rhi = get_rhi();
    auto obj = MetalTexture(desc);
    auto ind = rhi->textures.add(obj);
    handle   = GPUTextureHandle::create(ind);
    return obj.valid();
}

void api::delete_texture(GPUTextureHandle handle)
{
    get_rhi()->textures.remove(handle.to_slotmap_handle<MetalTexture>());
}

bool api::create_texture_view(GPUTextureViewHandle& handle, GPUTextureHandle texture, const GPUTextureViewDescriptor& desc)
{
    auto  rhi = get_rhi();
    auto& tex = fetch_resource(rhi->textures, texture);
    auto  obj = MetalTextureView(tex, desc);
    auto  ind = rhi->views.add(obj);
    handle    = GPUTextureViewHandle::create(ind);
    return obj.valid();
}

void api::delete_texture_view(GPUTextureViewHandle handle)
{
    get_rhi()->views.remove(handle.to_slotmap_handle<MetalTextureView>());
}

bool api::create_shader_module(GPUShaderModuleHandle& handle, const GPUShaderModuleDescriptor& desc)
{
    auto rhi = get_rhi();
    auto obj = MetalShader(desc);
    auto ind = rhi->shaders.add(obj);
    handle   = GPUShaderModuleHandle::create(ind);
    return obj.valid();
}

void api::delete_shader_module(GPUShaderModuleHandle handle)
{
    get_rhi()->shaders.remove(handle.to_slotmap_handle<MetalShader>());
}

bool api::create_fence(GPUFenceHandle& handle)
{
    auto rhi = get_rhi();
    auto obj = MetalFence(false); // Create with signaled=false
    auto ind = rhi->fences.add(obj);
    handle   = GPUFenceHandle::create(ind);
    return obj.valid();
}

void api::delete_fence(GPUFenceHandle handle)
{
    get_rhi()->fences.remove(handle.to_slotmap_handle<MetalFence>());
}

bool api::create_blas(GPUBlasHandle& handle, const GPUBlasDescriptor& desc, GPUBlasGeometrySizeDescriptors sizes)
{
    auto rhi = get_rhi();

    // check device support
    if (![rhi->device supportsRaytracing]) {
        get_logger()->error("Metal ray tracing is not supported on this device");
        return false;
    }

    auto obj = MetalBlas(desc, sizes);
    if (!obj.valid()) {
        return false;
    }

    auto ind = rhi->blases.add(obj);
    handle   = GPUBlasHandle::create(ind);
    return true;
}

void api::delete_blas(GPUBlasHandle handle)
{
    get_rhi()->blases.remove(handle.to_slotmap_handle<MetalBlas>());
}

bool api::create_tlas(GPUTlasHandle& handle, const GPUTlasDescriptor& desc)
{
    auto rhi = get_rhi();

    // check device support
    if (![rhi->device supportsRaytracing]) {
        get_logger()->error("Metal ray tracing is not supported on this device");
        return false;
    }

    auto obj = MetalTlas(desc);
    if (!obj.valid()) {
        return false;
    }

    auto ind = rhi->tlases.add(obj);
    handle   = GPUTlasHandle::create(ind);
    return true;
}

void api::delete_tlas(GPUTlasHandle handle)
{
    get_rhi()->tlases.remove(handle.to_slotmap_handle<MetalTlas>());
}

bool api::get_blas_sizes(GPUBlasHandle handle, GPUBVHSizes& sizes)
{
    auto  rhi  = get_rhi();
    auto& blas = fetch_resource(rhi->blases, handle);

    sizes.bvh_size    = static_cast<uint>(blas.sizes.accelerationStructureSize);
    sizes.build_size  = static_cast<uint>(blas.sizes.buildScratchBufferSize);
    sizes.update_size = static_cast<uint>(blas.sizes.refitScratchBufferSize);
    return true;
}

bool api::get_tlas_sizes(GPUTlasHandle handle, GPUBVHSizes& sizes)
{
    auto  rhi  = get_rhi();
    auto& tlas = fetch_resource(rhi->tlases, handle);

    sizes.bvh_size    = static_cast<uint>(tlas.sizes.accelerationStructureSize);
    sizes.build_size  = static_cast<uint>(tlas.sizes.buildScratchBufferSize);
    sizes.update_size = static_cast<uint>(tlas.sizes.refitScratchBufferSize);
    return true;
}

bool api::create_query_set(GPUQuerySetHandle& handle, const GPUQuerySetDescriptor& desc)
{
    auto rhi = get_rhi();
    auto obj = MetalQuerySet(desc);

    // for timestamp queries, check sample_buffer
    // for occlusion queries, check visibility_buffer
    bool is_valid = false;
    switch (desc.type) {
        case GPUQueryType::TIMESTAMP:
            is_valid = (obj.sample_buffer != nil);
            break;
        case GPUQueryType::OCCLUSION:
        case GPUQueryType::BLAS_PROPERTIES:
            is_valid = (obj.visibility_buffer != nil);
            break;
        case GPUQueryType::PIPELINE_STATISTICS:
            // Pipeline statistics have limited support, allow creation
            is_valid = true;
            break;
    }

    if (!is_valid)
        return false;

    auto ind = rhi->query_sets.add(obj);
    handle   = GPUQuerySetHandle::create(ind);
    return true;
}

void api::delete_query_set(GPUQuerySetHandle handle)
{
    get_rhi()->query_sets.remove(handle.to_slotmap_handle<MetalQuerySet>());
}

bool api::create_bind_group(GPUBindGroupHandle& handle, const GPUBindGroupDescriptor& desc)
{
    auto& heap = fetch_resource(get_rhi()->bind_group_heaps, desc.heap);
    handle     = heap.allocate(desc);
    return handle.valid();
}

bool api::create_bind_group_heap(GPUBindGroupHeapHandle& handle, const GPUBindGroupHeapDescriptor& desc)
{
    auto rhi = get_rhi();
    auto ind = rhi->bind_group_heaps.add(MetalBindGroupHeap(desc));
    handle   = GPUBindGroupHeapHandle::create(ind);
    return true;
}

void api::delete_bind_group_heap(GPUBindGroupHeapHandle handle)
{
    get_rhi()->bind_group_heaps.remove(handle.to_slotmap_handle<MetalBindGroupHeap>());
}

void api::reset_bind_group_heap(GPUBindGroupHeapHandle handle)
{
    auto  rhi  = get_rhi();
    auto& heap = fetch_resource(rhi->bind_group_heaps, handle);
    heap.reset();
}

#pragma region MetalResourceTable
MetalResourceTable::MetalResourceTable(const GPUResourceTableDescriptor& descriptor)
    : desc(descriptor), label(descriptor.label)
{
    auto       rhi         = get_rhi();
    NSUInteger arg_size    = std::max<NSUInteger>(descriptor.size * sizeof(uint64_t), 256);
    argument_buffer        = [rhi->device newBufferWithLength:arg_size options:MTLResourceStorageModeShared];
    if (label && argument_buffer) {
        rhi->set_debug_label(argument_buffer, label);
    }

    if (descriptor.layout.valid() && argument_buffer) {
        auto&    bgl = fetch_resource(rhi->bind_group_layouts, descriptor.layout);
        uint64_t* ptr = static_cast<uint64_t*>([argument_buffer contents]);
        for (const auto& bgl_entry : bgl.entries) {
            if (bgl_entry.type == GPUResourceType::BUFFER) {
                NSUInteger buf_size = std::max<NSUInteger>(descriptor.size * sizeof(uint64_t), 256);
                id<MTLBuffer> buf   = [rhi->device newBufferWithLength:buf_size options:MTLResourceStorageModeShared];
                if (buf) {
                    if (label) {
                        rhi->set_debug_label(buf, label);
                    }
                    binding_buffers[bgl_entry.binding.index] = buf;
                    ptr[bgl_entry.binding.index]             = [buf gpuAddress];
                }
            }
        }
    }
}

void MetalResourceTable::update(uint count, const GPUResourceTableEntry* in_entries)
{
    if (!in_entries) return;
    auto rhi = get_rhi();
    for (uint i = 0; i < count; ++i) {
        const auto& entry = in_entries[i];
        if (entry.index >= desc.size) continue;

        uint64_t key = (static_cast<uint64_t>(entry.binding) << 32) | entry.index;
        entries[key] = entry;

        if (!argument_buffer) continue;

        uint64_t* target_ptr = nullptr;
        uint      target_idx = entry.index;
        if (auto it = binding_buffers.find(entry.binding); it != binding_buffers.end() && it->second) {
            target_ptr = static_cast<uint64_t*>([it->second contents]);
        } else {
            target_ptr = static_cast<uint64_t*>([argument_buffer contents]);
        }

        switch (entry.type) {
            case GPUResourceType::BUFFER:
            {
                if (entry.buffer.buffer.valid()) {
                    auto& buf = fetch_resource(rhi->buffers, entry.buffer.buffer);
                    if (buf.buffer) {
                        target_ptr[target_idx] = [buf.buffer gpuAddress] + entry.buffer.offset;
                    }
                }
                break;
            }
            case GPUResourceType::TEXTURE:
            case GPUResourceType::STORAGE_TEXTURE:
            {
                if (entry.texture.valid()) {
                    auto& view = fetch_resource(rhi->views, entry.texture);
                    if (view.texture) {
                        target_ptr[target_idx] = [view.texture gpuResourceID]._impl;
                    }
                }
                break;
            }
            case GPUResourceType::SAMPLER:
            {
                if (entry.sampler.valid()) {
                    auto& smp = fetch_resource(rhi->samplers, entry.sampler);
                    if (smp.sampler) {
                        target_ptr[target_idx] = [smp.sampler gpuResourceID]._impl;
                    }
                }
                break;
            }
            default:
                target_ptr[target_idx] = entry.index;
                break;
        }
    }
}

void MetalResourceTable::destroy()
{
    @autoreleasepool {
        argument_buffer = nil;
        binding_buffers.clear();
    }
    entries.clear();
}
#pragma endregion MetalResourceTable

bool api::create_resource_table(GPUResourceTableHandle& handle, const GPUResourceTableDescriptor& desc)
{
    auto rhi = get_rhi();
    auto ind = rhi->resource_tables.add(MetalResourceTable(desc));
    handle   = GPUResourceTableHandle::create(ind);
    return true;
}

void api::delete_resource_table(GPUResourceTableHandle handle)
{
    get_rhi()->resource_tables.remove(handle.to_slotmap_handle<MetalResourceTable>());
}

void api::update_resource_table(GPUResourceTableHandle handle, uint count, const GPUResourceTableEntry* entries)
{
    auto  rhi   = get_rhi();
    auto& table = fetch_resource(rhi->resource_tables, handle);
    table.update(count, entries);
}

bool api::create_bind_group_layout(GPUBindGroupLayoutHandle& handle, const GPUBindGroupLayoutDescriptor& desc)
{
    auto rhi = get_rhi();
    auto obj = MetalBindGroupLayout(desc);
    auto ind = rhi->bind_group_layouts.add(obj);
    handle   = GPUBindGroupLayoutHandle::create(ind);
    return obj.valid();
}

void api::delete_bind_group_layout(GPUBindGroupLayoutHandle handle)
{
    get_rhi()->bind_group_layouts.remove(handle.to_slotmap_handle<MetalBindGroupLayout>());
}

bool api::create_pipeline_layout(GPUPipelineLayoutHandle& handle, const GPUPipelineLayoutDescriptor& desc)
{
    auto rhi = get_rhi();
    auto obj = MetalPipelineLayout(desc);
    auto ind = rhi->pipeline_layouts.add(obj);
    handle   = GPUPipelineLayoutHandle::create(ind);
    return obj.valid();
}

void api::delete_pipeline_layout(GPUPipelineLayoutHandle handle)
{
    get_rhi()->pipeline_layouts.remove(handle.to_slotmap_handle<MetalPipelineLayout>());
}

bool api::create_render_pipeline(GPURenderPipelineHandle& handle, const GPURenderPipelineDescriptor& desc)
{
    auto rhi = get_rhi();
    auto obj = MetalPipeline(desc);
    if (!obj.valid()) {
        return false;
    }
    auto ind = rhi->pipelines.add(obj);
    handle   = GPURenderPipelineHandle::create(ind);
    return true;
}

void api::delete_render_pipeline(GPURenderPipelineHandle handle)
{
    get_rhi()->pipelines.remove(handle.to_slotmap_handle<MetalPipeline>());
}

bool api::create_mesh_pipeline(GPURenderPipelineHandle& handle, const GPUMeshPipelineDescriptor& desc)
{
    auto rhi = get_rhi();
    auto obj = MetalPipeline(desc);
    auto ind = rhi->pipelines.add(obj);
    handle   = GPURenderPipelineHandle::create(ind);
    return true;
}

bool api::create_compute_pipeline(GPUComputePipelineHandle& handle, const GPUComputePipelineDescriptor& desc)
{
    auto rhi = get_rhi();
    auto obj = MetalPipeline(desc);
    if (!obj.valid()) {
        return false;
    }
    auto ind = rhi->pipelines.add(obj);
    handle   = GPUComputePipelineHandle::create(ind);
    return true;
}

void api::delete_compute_pipeline(GPUComputePipelineHandle handle)
{
    get_rhi()->pipelines.remove(handle.to_slotmap_handle<MetalPipeline>());
}

bool api::create_raytracing_pipeline(GPURayTracingPipelineHandle& handle, const GPURayTracingPipelineDescriptor& desc)
{
    auto rhi = get_rhi();

    // check device support
    if (![rhi->device supportsRaytracing]) {
        get_logger()->error("Metal ray tracing is not supported on this device");
        return false;
    }

    auto obj = MetalPipeline(desc);
    // Note: valid() check will pass even with just max_recursion_depth set
    // since the current implementation is a placeholder
    auto ind = rhi->pipelines.add(obj);
    handle   = GPURayTracingPipelineHandle::create(ind);
    return true;
}

void api::delete_raytracing_pipeline(GPURayTracingPipelineHandle handle)
{
    get_rhi()->pipelines.remove(handle.to_slotmap_handle<MetalPipeline>());
}

bool api::get_raytracing_shader_group_handles(GPURayTracingPipelineHandle pipeline, uint first_group, uint group_count, GPUSize64 data_size, void* data)
{
    (void)pipeline;
    (void)first_group;
    (void)group_count;
    (void)data_size;
    (void)data;
    get_logger()->error("Metal backend does not yet support get_raytracing_shader_group_handles!");
    assert(false && "Metal backend does not yet support get_raytracing_shader_group_handles!");
    return false;
}

// plugin entry points
LYRA_EXPORT auto prepare() -> void
{
    get_logger()->set_level(parse_log_level_from_env("LYRA_METAL_VERBOSITY"));

    // Metal framework initialization if needed
    // Most initialization happens in create_instance()
}

LYRA_EXPORT auto cleanup() -> void
{
    // cleanup global state if needed
}

LYRA_EXPORT auto create() -> RenderAPI
{
    auto api = RenderAPI{};

    api.get_api_name                        = get_api_name;
    api.get_interop                         = get_interop;
    api.create_instance                     = api::create_instance;
    api.delete_instance                     = api::delete_instance;
    api.create_adapter                      = api::create_adapter;
    api.delete_adapter                      = api::delete_adapter;
    api.create_device                       = api::create_device;
    api.delete_device                       = api::delete_device;
    api.create_surface                      = api::create_surface;
    api.delete_surface                      = api::delete_surface;
    api.get_surface_extent                  = api::get_surface_extent;
    api.get_surface_format                  = api::get_surface_format;
    api.get_surface_frames                  = api::get_surface_frames;
    api.create_buffer                       = api::create_buffer;
    api.delete_buffer                       = api::delete_buffer;
    api.create_texture                      = api::create_texture;
    api.delete_texture                      = api::delete_texture;
    api.create_texture_view                 = api::create_texture_view;
    api.delete_texture_view                 = api::delete_texture_view;
    api.create_sampler                      = api::create_sampler;
    api.delete_sampler                      = api::delete_sampler;
    api.create_fence                        = api::create_fence;
    api.delete_fence                        = api::delete_fence;
    api.create_shader_module                = api::create_shader_module;
    api.delete_shader_module                = api::delete_shader_module;
    api.create_blas                         = api::create_blas;
    api.delete_blas                         = api::delete_blas;
    api.create_tlas                         = api::create_tlas;
    api.delete_tlas                         = api::delete_tlas;
    api.create_pipeline_layout              = api::create_pipeline_layout;
    api.delete_pipeline_layout              = api::delete_pipeline_layout;
    api.create_render_pipeline              = api::create_render_pipeline;
    api.delete_render_pipeline              = api::delete_render_pipeline;
    api.create_mesh_pipeline                = api::create_mesh_pipeline;
    api.create_compute_pipeline             = api::create_compute_pipeline;
    api.delete_compute_pipeline             = api::delete_compute_pipeline;
    api.create_raytracing_pipeline          = api::create_raytracing_pipeline;
    api.delete_raytracing_pipeline          = api::delete_raytracing_pipeline;
    api.get_raytracing_shader_group_handles = api::get_raytracing_shader_group_handles;
    api.create_bind_group                   = api::create_bind_group;
    api.create_bind_group_layout            = api::create_bind_group_layout;
    api.delete_bind_group_layout            = api::delete_bind_group_layout;
    api.create_resource_table               = api::create_resource_table;
    api.delete_resource_table               = api::delete_resource_table;
    api.update_resource_table               = api::update_resource_table;
    api.create_bind_group_heap              = api::create_bind_group_heap;
    api.delete_bind_group_heap              = api::delete_bind_group_heap;
    api.reset_bind_group_heap               = api::reset_bind_group_heap;
    api.wait_idle                           = api::wait_idle;
    api.wait_fence                          = api::wait_fence;
    api.poll_fence                          = api::poll_fence;
    api.map_buffer                          = api::map_buffer;
    api.unmap_buffer                        = api::unmap_buffer;
    api.get_mapped_state                    = api::get_mapped_state;
    api.get_mapped_range                    = api::get_mapped_range;
    api.create_command_buffer               = api::create_command_buffer;
    api.create_command_bundle               = api::create_command_bundle;
    api.submit_command_buffer               = api::submit_command_buffer;
    api.get_blas_sizes                      = api::get_blas_sizes;
    api.get_tlas_sizes                      = api::get_tlas_sizes;
    api.new_frame                           = api::new_frame;
    api.end_frame                           = api::end_frame;
    api.acquire_next_frame                  = api::acquire_next_frame;
    api.present_curr_frame                  = api::present_curr_frame;
    api.create_query_set                    = api::create_query_set;
    api.delete_query_set                    = api::delete_query_set;
    api.cmd_insert_debug_marker             = cmd::insert_debug_marker;
    api.cmd_push_debug_group                = cmd::push_debug_group;
    api.cmd_pop_debug_group                 = cmd::pop_debug_group;
    api.cmd_wait_fence                      = cmd::wait_fence;
    api.cmd_signal_fence                    = cmd::signal_fence;
    api.cmd_begin_render_pass               = cmd::begin_render_pass;
    api.cmd_end_render_pass                 = cmd::end_render_pass;
    api.cmd_set_render_pipeline             = cmd::set_render_pipeline;
    api.cmd_set_compute_pipeline            = cmd::set_compute_pipeline;
    api.cmd_set_raytracing_pipeline         = cmd::set_raytracing_pipeline;
    api.cmd_set_bind_group                  = cmd::set_bind_group;
    api.cmd_set_resource_table              = cmd::set_resource_table;
    api.cmd_set_immediates                  = cmd::set_immediates;
    api.cmd_set_index_buffer                = cmd::set_index_buffer;
    api.cmd_set_vertex_buffer               = cmd::set_vertex_buffer;
    api.cmd_draw                            = cmd::draw;
    api.cmd_draw_indexed                    = cmd::draw_indexed;
    api.cmd_draw_indirect                   = cmd::draw_indirect;
    api.cmd_draw_indexed_indirect           = cmd::draw_indexed_indirect;
    api.cmd_draw_mesh_tasks                 = cmd::draw_mesh_tasks;
    api.cmd_draw_mesh_tasks_indirect        = cmd::draw_mesh_tasks_indirect;
    api.cmd_dispatch_workgroups             = cmd::dispatch_workgroups;
    api.cmd_dispatch_workgroups_indirect    = cmd::dispatch_workgroups_indirect;
    api.cmd_trace_rays                      = cmd::trace_rays;
    api.cmd_copy_buffer_to_buffer           = cmd::copy_buffer_to_buffer;
    api.cmd_copy_buffer_to_texture          = cmd::copy_buffer_to_texture;
    api.cmd_copy_texture_to_buffer          = cmd::copy_texture_to_buffer;
    api.cmd_copy_texture_to_texture         = cmd::copy_texture_to_texture;
    api.cmd_clear_buffer                    = cmd::clear_buffer;
    api.cmd_clear_texture                   = cmd::clear_texture;
    api.cmd_set_viewport                    = cmd::set_viewport;
    api.cmd_set_scissor_rect                = cmd::set_scissor_rect;
    api.cmd_set_blend_constant              = cmd::set_blend_constant;
    api.cmd_set_stencil_reference           = cmd::set_stencil_reference;
    api.cmd_begin_occlusion_query           = cmd::begin_occlusion_query;
    api.cmd_end_occlusion_query             = cmd::end_occlusion_query;
    api.cmd_write_timestamp                 = cmd::write_timestamp;
    api.cmd_write_blas_properties           = cmd::write_blas_properties;
    api.cmd_resolve_query_set               = cmd::resolve_query_set;
    api.cmd_memory_barrier                  = cmd::memory_barrier;
    api.cmd_buffer_barrier                  = cmd::buffer_barrier;
    api.cmd_texture_barrier                 = cmd::texture_barrier;
    api.cmd_build_tlases                    = cmd::build_tlases;
    api.cmd_build_blases                    = cmd::build_blases;
    api.cmd_copy_blas                       = cmd::copy_blas;

    return api;
}
