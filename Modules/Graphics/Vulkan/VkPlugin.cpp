// global module headers
#include <Lyra/Utilities/Plugin.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Graphics/RHIInterop.h>

#include "VkUtils.h"

using namespace lyra;

static void* get_native_buffer(GPUBufferHandle buffer)
{
    return buffer.valid()
               ? reinterpret_cast<void*>(fetch_resource(get_rhi()->buffers, buffer).buffer)
               : nullptr;
}

static void* get_native_texture(GPUTextureHandle texture)
{
    return texture.valid()
               ? reinterpret_cast<void*>(fetch_resource(get_rhi()->textures, texture).image)
               : nullptr;
}

static void* get_native_command_buffer(GPUCommandEncoderHandle cmd)
{
    return cmd.valid()
               ? reinterpret_cast<void*>(fetch_resource(get_rhi()->command_buffers, cmd).command_buffer)
               : nullptr;
}

CString get_api_name()
{
    return "Vulkan";
}

bool get_interop(RHIInterop& out)
{
    auto rhi = get_rhi();
    if (!rhi || rhi->device == VK_NULL_HANDLE)
        return false;

    out.adapter            = reinterpret_cast<void*>(rhi->adapter);
    out.device             = reinterpret_cast<void*>(rhi->device);
    out.get_buffer         = get_native_buffer;
    out.get_texture        = get_native_texture;
    out.get_command_buffer = get_native_command_buffer;
    return true;
}

bool api::get_surface_extent(GPUSurfaceHandle surface, GPUExtent2D& extent)
{
    auto rhi = get_rhi();

    auto& swapchain = fetch_resource(rhi->swapchains, surface);
    extent.width    = swapchain.extent.width;
    extent.height   = swapchain.extent.height;
    return true;
}

bool api::get_surface_format(GPUSurfaceHandle surface, GPUTextureFormat& format)
{
    auto rhi = get_rhi();

    auto& swapchain = fetch_resource(rhi->swapchains, surface);
    switch (swapchain.format) {
        case VK_FORMAT_B8G8R8A8_UNORM:
            format = GPUTextureFormat::BGRA8UNORM;
            return true;
        default:
            throw std::runtime_error("Failed to match the corresponding swapchain format");
            return false;
    }
}

uint api::get_surface_frames(GPUSurfaceHandle surface)
{
    auto rhi = get_rhi();

    auto& swapchain = fetch_resource(rhi->swapchains, surface);
    return static_cast<uint>(swapchain.frames.size());
}

bool api::create_surface(GPUSurfaceHandle& surface, const GPUSurfaceDescriptor& desc)
{
    auto rhi = get_rhi();
    auto vks = create_surface(rhi->instance, desc.window);
    auto obj = VulkanSwapchain(desc, vks);
    auto ind = rhi->swapchains.add(obj);

    surface = GPUSurfaceHandle::create(ind);
    return true;
}

void api::delete_surface(GPUSurfaceHandle surface)
{
    get_rhi()->swapchains.remove(surface.to_slotmap_handle<VulkanSwapchain>());
}

bool api::create_buffer(GPUBufferHandle& buffer, const GPUBufferDescriptor& desc)
{
    auto obj = VulkanBuffer(desc);
    auto rhi = get_rhi();
    auto ind = rhi->buffers.add(obj);

    buffer = GPUBufferHandle::create(ind);
    return true;
}

void api::delete_buffer(GPUBufferHandle buffer)
{
    get_rhi()->buffers.remove(buffer.to_slotmap_handle<VulkanBuffer>());
}

void api::map_buffer(GPUBufferHandle buffer, GPUMapMode, GPUSize64 offset, GPUSize64 size)
{
    auto  rhi = get_rhi();
    auto& buf = fetch_resource(rhi->buffers, buffer);
    buf.map(offset, size);
}

void api::unmap_buffer(GPUBufferHandle buffer)
{
    auto  rhi = get_rhi();
    auto& buf = fetch_resource(rhi->buffers, buffer);
    buf.unmap();
    buf.mapped_size = 0;
}

void api::get_mapped_state(GPUBufferHandle buffer, GPUMapState& state)
{
    auto  rhi = get_rhi();
    auto& buf = fetch_resource(rhi->buffers, buffer);
    state     = buf.mapped() ? GPUMapState::MAPPED : GPUMapState::UNMAPPED;
}

void api::get_mapped_range(GPUBufferHandle buffer, MappedBufferRange& range)
{
    auto  rhi  = get_rhi();
    auto& buf  = fetch_resource(rhi->buffers, buffer);
    range.data = buf.mapped_data;
    range.size = buf.mapped_size;
}

bool api::create_sampler(GPUSamplerHandle& sampler, const GPUSamplerDescriptor& desc)
{
    auto obj = VulkanSampler(desc);
    auto rhi = get_rhi();
    auto ind = rhi->samplers.add(obj);

    sampler = GPUSamplerHandle::create(ind);
    return true;
}

void api::delete_sampler(GPUSamplerHandle sampler)
{
    get_rhi()->samplers.remove(sampler.to_slotmap_handle<VulkanSampler>());
}

bool api::create_texture(GPUTextureHandle& texture, const GPUTextureDescriptor& desc)
{
    auto obj = VulkanTexture(desc);
    auto rhi = get_rhi();
    auto ind = rhi->textures.add(obj);

    texture = GPUTextureHandle::create(ind);
    return true;
}

void api::delete_texture(GPUTextureHandle handle)
{
    get_rhi()->textures.remove(handle.to_slotmap_handle<VulkanTexture>());
}

bool api::create_texture_view(GPUTextureViewHandle& handle, GPUTextureHandle texture, const GPUTextureViewDescriptor& desc)
{
    auto  rhi = get_rhi();
    auto& tex = fetch_resource(rhi->textures, texture);
    auto  obj = VulkanTextureView(tex, desc);
    auto  ind = rhi->views.add(obj);

    handle = GPUTextureViewHandle::create(ind);
    return true;
}

void api::delete_texture_view(GPUTextureViewHandle handle)
{
    get_rhi()->views.remove(handle.to_slotmap_handle<VulkanTextureView>());
}

bool api::create_shader_module(GPUShaderModuleHandle& shader, const GPUShaderModuleDescriptor& desc)
{
    auto obj = VulkanShader(desc);
    auto rhi = get_rhi();
    auto ind = rhi->shaders.add(obj);

    shader = GPUShaderModuleHandle::create(ind);
    return true;
}

void api::delete_shader_module(GPUShaderModuleHandle shader)
{
    get_rhi()->shaders.remove(shader.to_slotmap_handle<VulkanShader>());
}

bool api::create_fence(GPUFenceHandle& fence, VkSemaphoreType type)
{
    auto obj = VulkanSemaphore(type);
    auto rhi = get_rhi();
    auto ind = rhi->fences.add(obj);

    fence = GPUFenceHandle::create(ind);
    return true;
}

bool api::create_fence(GPUFenceHandle& fence)
{
    auto obj = VulkanSemaphore(VK_SEMAPHORE_TYPE_TIMELINE);
    auto rhi = get_rhi();
    auto ind = rhi->fences.add(obj);

    fence = GPUFenceHandle::create(ind);
    return true;
}

void api::delete_fence(GPUFenceHandle fence)
{
    get_rhi()->fences.remove(fence.to_slotmap_handle<VulkanSemaphore>());
}

bool api::create_blas(GPUBlasHandle& blas, const GPUBlasDescriptor& desc, GPUBlasGeometrySizeDescriptors sizes)
{
    auto obj = VulkanBlas(desc, sizes);
    auto rhi = get_rhi();
    auto ind = rhi->blases.add(obj);

    blas = GPUBlasHandle::create(ind);
    return true;
}

void api::delete_blas(GPUBlasHandle blas)
{
    get_rhi()->blases.remove(blas.to_slotmap_handle<VulkanBlas>());
}

bool api::create_tlas(GPUTlasHandle& tlas, const GPUTlasDescriptor& desc)
{
    auto obj = VulkanTlas(desc);
    auto rhi = get_rhi();
    auto ind = rhi->tlases.add(obj);

    tlas = GPUTlasHandle::create(ind);
    return true;
}

void api::delete_tlas(GPUTlasHandle tlas)
{
    get_rhi()->tlases.remove(tlas.to_slotmap_handle<VulkanTlas>());
}

bool api::get_blas_sizes(GPUBlasHandle blas, GPUBVHSizes& sizes)
{
    auto& size_info   = fetch_resource(get_rhi()->blases, blas).sizes;
    sizes.bvh_size    = static_cast<uint>(size_info.accelerationStructureSize);
    sizes.build_size  = static_cast<uint>(size_info.buildScratchSize);
    sizes.update_size = static_cast<uint>(size_info.updateScratchSize);
    return true;
}

bool api::get_tlas_sizes(GPUTlasHandle tlas, GPUBVHSizes& sizes)
{
    auto& size_info   = fetch_resource(get_rhi()->tlases, tlas).sizes;
    sizes.bvh_size    = static_cast<uint>(size_info.accelerationStructureSize);
    sizes.build_size  = static_cast<uint>(size_info.buildScratchSize);
    sizes.update_size = static_cast<uint>(size_info.updateScratchSize);
    return true;
}

bool api::create_query_set(GPUQuerySetHandle& query_set, const GPUQuerySetDescriptor& desc)
{
    auto obj = VulkanQuerySet(desc);
    auto rhi = get_rhi();
    auto ind = rhi->query_sets.add(obj);

    query_set = GPUQuerySetHandle::create(ind);
    return true;
}

void api::delete_query_set(GPUQuerySetHandle query_set)
{
    get_rhi()->query_sets.remove(query_set.to_slotmap_handle<VulkanQuerySet>());
}

bool api::create_bind_group_heap(GPUBindGroupHeapHandle& heap, const GPUBindGroupHeapDescriptor& desc)
{
    auto obj = VulkanDescriptorPool(desc);
    auto rhi = get_rhi();
    auto ind = rhi->descriptor_pools.add(obj);

    heap = GPUBindGroupHeapHandle::create(ind);
    return true;
}

void api::delete_bind_group_heap(GPUBindGroupHeapHandle heap)
{
    get_rhi()->descriptor_pools.remove(heap.to_slotmap_handle<VulkanDescriptorPool>());
}

void api::reset_bind_group_heap(GPUBindGroupHeapHandle heap)
{
    get_rhi()->descriptor_pools.at(heap.to_slotmap_handle<VulkanDescriptorPool>()).reset();
}

bool api::create_resource_table(GPUResourceTableHandle& table, const GPUResourceTableDescriptor& desc)
{
    auto obj = VulkanResourceTable(desc);
    auto rhi = get_rhi();
    auto ind = rhi->resource_tables.add(obj);

    table = GPUResourceTableHandle::create(ind);
    return true;
}

void api::delete_resource_table(GPUResourceTableHandle table)
{
    auto  rhi = get_rhi();
    auto& tbl = fetch_resource(rhi->resource_tables, table);
    tbl.destroy();
    rhi->resource_tables.remove(table.to_slotmap_handle<VulkanResourceTable>());
}

void api::update_resource_table(GPUResourceTableHandle table, uint count, const GPUResourceTableEntry* entries)
{
    auto  rhi = get_rhi();
    auto& tbl = fetch_resource(rhi->resource_tables, table);
    tbl.update(count, entries);
}

bool api::create_bind_group_layout(GPUBindGroupLayoutHandle& layout, const GPUBindGroupLayoutDescriptor& desc)
{
    auto obj = VulkanBindGroupLayout(desc);
    auto rhi = get_rhi();
    auto ind = rhi->bind_group_layouts.add(obj);

    layout = GPUBindGroupLayoutHandle::create(ind);
    return true;
}

void api::delete_bind_group_layout(GPUBindGroupLayoutHandle layout)
{
    get_rhi()->bind_group_layouts.remove(layout.to_slotmap_handle<VulkanBindGroupLayout>());
}

bool api::create_pipeline_layout(GPUPipelineLayoutHandle& layout, const GPUPipelineLayoutDescriptor& desc)
{
    auto obj = VulkanPipelineLayout(desc);
    auto rhi = get_rhi();
    auto ind = rhi->pipeline_layouts.add(obj);

    layout = GPUPipelineLayoutHandle::create(ind);
    return true;
}

void api::delete_pipeline_layout(GPUPipelineLayoutHandle layout)
{
    get_rhi()->pipeline_layouts.remove(layout.to_slotmap_handle<VulkanPipelineLayout>());
}

bool api::create_render_pipeline(GPURenderPipelineHandle& pipeline, const GPURenderPipelineDescriptor& desc)
{
    auto obj = VulkanPipeline(desc);
    auto rhi = get_rhi();
    auto ind = rhi->pipelines.add(obj);

    pipeline = GPURenderPipelineHandle::create(ind);
    return true;
}

void api::delete_render_pipeline(GPURenderPipelineHandle pipeline)
{
    get_rhi()->pipelines.remove(pipeline.to_slotmap_handle<VulkanPipeline>());
}

bool api::create_mesh_pipeline(GPURenderPipelineHandle& handle, const GPUMeshPipelineDescriptor& desc)
{
    auto obj = VulkanPipeline(desc);
    auto rhi = get_rhi();
    auto ind = rhi->pipelines.add(obj);

    handle = GPURenderPipelineHandle::create(ind);
    return true;
}

bool api::create_compute_pipeline(GPUComputePipelineHandle& pipeline, const GPUComputePipelineDescriptor& desc)
{
    auto obj = VulkanPipeline(desc);
    auto rhi = get_rhi();
    auto ind = rhi->pipelines.add(obj);

    pipeline = GPUComputePipelineHandle::create(ind);
    return true;
}

void api::delete_compute_pipeline(GPUComputePipelineHandle pipeline)
{
    get_rhi()->pipelines.remove(pipeline.to_slotmap_handle<VulkanPipeline>());
}

bool api::create_raytracing_pipeline(GPURayTracingPipelineHandle& handle, const GPURayTracingPipelineDescriptor& desc)
{
    auto obj = VulkanPipeline(desc);
    auto rhi = get_rhi();
    auto ind = rhi->pipelines.add(obj);

    handle = GPURayTracingPipelineHandle::create(ind);
    return true;
}

void api::delete_raytracing_pipeline(GPURayTracingPipelineHandle pipeline)
{
    get_rhi()->pipelines.remove(pipeline.to_slotmap_handle<VulkanPipeline>());
}

bool api::get_raytracing_shader_group_handles(GPURayTracingPipelineHandle pipeline, uint first_group, uint group_count, GPUSize64 data_size, void* data)
{
    auto  rhi = get_rhi();
    auto& pip = fetch_resource(rhi->pipelines, pipeline);
    if (pip.pipeline == VK_NULL_HANDLE || !rhi->vtable.vkGetRayTracingShaderGroupHandlesKHR) {
        return false;
    }
    vk_check(rhi->vtable.vkGetRayTracingShaderGroupHandlesKHR(
        rhi->device,
        pip.pipeline,
        first_group,
        group_count,
        static_cast<size_t>(data_size),
        data));
    return true;
}

bool api::create_bind_group(GPUBindGroupHandle& bind_group, const GPUBindGroupDescriptor& desc)
{
    bind_group = ::create_bind_group(desc);
    return true;
}

bool api::create_command_buffer(GPUCommandEncoderHandle& cmdbuffer, const GPUCommandBufferDescriptor& descriptor)
{
    auto  rhi      = get_rhi();
    auto& pool_mgr = rhi->get_pool_mgr(descriptor.queue);

    VulkanCommandPool* pool   = pool_mgr.acquire_pool();
    VkCommandBuffer    vk_cmd = pool->allocate(true);

    VulkanCommandBuffer buffer;
    buffer.command_buffer = vk_cmd;
    buffer.pool           = pool;
    buffer.queue_type     = descriptor.queue;

    switch (descriptor.queue) {
        case GPUQueueType::DEFAULT:
            buffer.command_queue = rhi->graphics_queue;
            break;
        case GPUQueueType::COMPUTE:
            buffer.command_queue = rhi->compute_queue;
            break;
        case GPUQueueType::TRANSFER:
            buffer.command_queue = rhi->transfer_queue;
            break;
    }

    {
        LockGuard lock(rhi->command_buffers_mutex);
        auto      ind = rhi->command_buffers.add(std::move(buffer));
        cmdbuffer     = GPUCommandEncoderHandle::create(ind);
    }

    rhi->command(cmdbuffer).begin();
    return true;
}

bool api::create_command_bundle(GPUCommandEncoderHandle& cmdbuffer, const GPUCommandBundleDescriptor& descriptor)
{
    auto  rhi      = get_rhi();
    auto& pool_mgr = rhi->get_pool_mgr(descriptor.queue);

    VulkanCommandPool* pool   = pool_mgr.acquire_pool();
    VkCommandBuffer    vk_cmd = pool->allocate(false);

    VulkanCommandBuffer buffer;
    buffer.command_buffer = vk_cmd;
    buffer.pool           = pool;
    buffer.queue_type     = descriptor.queue;

    switch (descriptor.queue) {
        case GPUQueueType::DEFAULT:
            buffer.command_queue = rhi->graphics_queue;
            break;
        case GPUQueueType::COMPUTE:
            buffer.command_queue = rhi->compute_queue;
            break;
        case GPUQueueType::TRANSFER:
            buffer.command_queue = rhi->transfer_queue;
            break;
    }

    {
        LockGuard lock(rhi->command_buffers_mutex);
        auto      ind = rhi->command_buffers.add(std::move(buffer));
        cmdbuffer     = GPUCommandEncoderHandle::create(ind);
    }

    rhi->command(cmdbuffer).begin();
    return true;
}

bool api::submit_command_buffer(GPUCommandEncoderHandle cmdbuffer)
{
    auto  rhi = get_rhi();
    auto& cmd = rhi->command(cmdbuffer);
    cmd.end();
    cmd.submit();

    VkFence fence_to_wait = cmd.fence.fence != VK_NULL_HANDLE ? cmd.fence.fence : (cmd.pool ? cmd.pool->fence : VK_NULL_HANDLE);
    auto&   pool_mgr      = rhi->get_pool_mgr(cmd.queue_type);
    pool_mgr.release_pool(cmd.pool, cmdbuffer, fence_to_wait);
    return true;
}

void api::wait_idle()
{
    auto rhi = get_rhi();
    if (!rhi || !rhi->device || !rhi->vtable.vkDeviceWaitIdle) return;
    vk_check(rhi->vtable.vkDeviceWaitIdle(rhi->device));

    // clean up all in-flight pools and recycle them
    rhi->graphics_pool_mgr.wait_idle();
    rhi->compute_pool_mgr.wait_idle();
    rhi->transfer_pool_mgr.wait_idle();

    // reset all fences
    for (auto& frame : rhi->frames) {
        if (!frame.existing_fences.empty()) {
            uint cnt = static_cast<uint>(frame.existing_fences.size());
            rhi->vtable.vkResetFences(rhi->device, cnt, frame.existing_fences.data());
            frame.existing_fences.clear();
        }
    }
}

void api::wait_fence(GPUFenceHandle handle)
{
    auto rhi = get_rhi();
    fetch_resource(rhi->fences, handle).wait();
}

bool api::poll_fence(GPUFenceHandle handle)
{
    auto rhi = get_rhi();
    return fetch_resource(rhi->fences, handle).ready();
}

LYRA_EXPORT void prepare()
{
    get_logger()->set_level(parse_log_level_from_env("LYRA_VULKAN_VERBOSITY"));

    try {
        vk_check(volkInitialize());
    } catch (...) {
        get_logger()->error("Failed to initialize Vulkan!");
    }
}

LYRA_EXPORT void cleanup()
{
    // do nothing
}

LYRA_EXPORT RenderAPI create()
{
    auto api                                = RenderAPI{};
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
    api.new_frame                           = api::new_frame;
    api.end_frame                           = api::end_frame;
    api.map_buffer                          = api::map_buffer;
    api.unmap_buffer                        = api::unmap_buffer;
    api.get_mapped_state                    = api::get_mapped_state;
    api.get_mapped_range                    = api::get_mapped_range;
    api.create_command_buffer               = api::create_command_buffer;
    api.create_command_bundle               = api::create_command_bundle;
    api.submit_command_buffer               = api::submit_command_buffer;
    api.get_blas_sizes                      = api::get_blas_sizes;
    api.get_tlas_sizes                      = api::get_tlas_sizes;
    api.acquire_next_frame                  = api::acquire_next_frame;
    api.present_curr_frame                  = api::present_curr_frame;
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
    api.cmd_build_blases                    = cmd::build_blases;
    api.cmd_build_tlases                    = cmd::build_tlases;
    return api;
}
