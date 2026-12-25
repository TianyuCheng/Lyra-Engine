#include <thread>
#include <fstream>

#ifdef _WIN32
#include <windows.h>
#include <process.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

#include <Lyra/Compiler.hpp>
#include <Lyra/Utilities/Hash.h>
#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Sync.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Utilities/Plugin.h>
#include <Lyra/Utilities/AppPaths.h>
#include <Lyra/Compiler/HostShaderFormat.h>

#include "SoftFiber.h"
#include "SoftCommon.h"
#include "SoftDevice.h"
#include "SoftCommandBuffer.h"

using namespace lyra;
using namespace lyra::softgpu;

static ulong softgpu_process_id()
{
#ifdef _WIN32
    return static_cast<ulong>(_getpid());
#else
    return static_cast<ulong>(getpid());
#endif
}

static StringView softgpu_platform_tag()
{
#if defined(_WIN32)
    constexpr StringView os_name = "windows";
#elif defined(__APPLE__)
    constexpr StringView os_name = "macos";
#elif defined(__linux__)
    constexpr StringView os_name = "linux";
#else
    constexpr StringView os_name = "unknown";
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
    constexpr StringView arch_name = "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
    constexpr StringView arch_name = "x64";
#else
    constexpr StringView arch_name = "other";
#endif

    static const String tag = String(os_name) + "-" + String(arch_name);
    return tag;
}

static StringView softgpu_shared_lib_ext()
{
#if defined(_WIN32)
    return ".dll";
#elif defined(__APPLE__)
    return ".dylib";
#else
    return ".so";
#endif
}

static String format_lib_hash_key(ulong hi, ulong lo)
{
    std::ostringstream ss;
    ss << std::hex << std::setfill('0') << std::setw(16) << hi << std::setw(16) << lo;
    return ss.str();
}

static String materialize_host_library(const String& hash_key, const ubyte* bytes, usize size)
{
    Path            dir = user_cache_dir() / "SoftGPU" / String(softgpu_platform_tag());
    std::error_code ec;
    fs::create_directories(dir, ec);

    Path dst = dir / (hash_key + String(softgpu_shared_lib_ext()));
    if (fs::exists(dst, ec)) {
        return dst.string();
    }

    auto pid = softgpu_process_id();
    auto tid = std::hash<std::thread::id>{}(std::this_thread::get_id());
    Path tmp = dir / (dst.filename().string() + ".tmp." + std::to_string(pid) + "." + std::to_string(tid));

    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            get_logger()->error("SoftGPU: failed to open cached host shader library '{}'", tmp.string());
            return {};
        }
        out.write(reinterpret_cast<const char*>(bytes), static_cast<std::streamsize>(size));
        if (out.fail()) {
            out.close();
            fs::remove(tmp, ec);
            get_logger()->error("SoftGPU: failed to write cached host shader library '{}'", tmp.string());
            return {};
        }
    }

    fs::rename(tmp, dst, ec);
    if (ec) {
        fs::remove(tmp, ec);
        if (!fs::exists(dst, ec)) {
            get_logger()->error("SoftGPU: failed to rename cached host shader library '{}': {}", dst.string(), ec.message());
            return {};
        }
    }
    return dst.string();
}

static void* load_host_shared_library(const String& hash_key, const ubyte* bytes, usize size)
{
    static Mutex                  mtx;
    static HashMap<String, void*> loaded_libs;

    LockGuard<Mutex> lock(mtx);
    auto             it = loaded_libs.find(hash_key);
    if (it != loaded_libs.end()) {
        return it->second;
    }

    String lib_path = materialize_host_library(hash_key, bytes, size);
    if (lib_path.empty()) {
        return nullptr;
    }

#ifdef _WIN32
    void* handle = reinterpret_cast<void*>(LoadLibraryA(lib_path.c_str()));
    if (!handle) {
        get_logger()->error("SoftGPU: LoadLibraryA('{}') failed (error {})", lib_path, static_cast<uint>(GetLastError()));
        return nullptr;
    }
    auto bind_fn = reinterpret_cast<void (*)(const LyraSoftRuntime*)>(
        GetProcAddress(reinterpret_cast<HMODULE>(handle), "__lyra_bind_runtime"));
#else
    void* handle = dlopen(lib_path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        const char* err = dlerror();
        get_logger()->error("SoftGPU: dlopen('{}') failed: {}", lib_path, err ? err : "unknown error");
        return nullptr;
    }
    auto bind_fn = reinterpret_cast<void (*)(const LyraSoftRuntime*)>(dlsym(handle, "__lyra_bind_runtime"));
#endif

    if (bind_fn) {
        bind_fn(get_softgpu_runtime());
    }

    loaded_libs.emplace(hash_key, handle);
    return handle;
}

static void* resolve_host_thread_symbol(void* handle, CString symbol_name)
{
    if (!handle || !symbol_name || symbol_name[0] == '\0') {
        return nullptr;
    }
    String thread_sym = String(symbol_name) + "_Thread";
#ifdef _WIN32
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(handle), thread_sym.c_str()));
#else
    return dlsym(handle, thread_sym.c_str());
#endif
}

static void* resolve_host_symbol(void* handle, CString symbol_name)
{
    if (!handle || !symbol_name || symbol_name[0] == '\0') {
        return nullptr;
    }

    auto find_sym = [handle](CString name) -> void* {
#ifdef _WIN32
        return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(handle), name));
#else
        return dlsym(handle, name);
#endif
    };

    if (void* sym = find_sym(symbol_name)) {
        return sym;
    }

    // Prefer Slang's direct per-thread entry for [numthreads(1,1,1)] VS/FS wrappers
    // to avoid 3-level nested workgroup loop overhead on every vertex/fragment call.
    String thread_wrapper = String(symbol_name) + "_Callable_Thread";
    if (void* sym = find_sym(thread_wrapper.c_str())) {
        return sym;
    }

    String wrapper = String(symbol_name) + "_Callable";
    return find_sym(wrapper.c_str());
}

CString api::get_api_name()
{
    return "SoftGPU";
}

bool api::create_instance(const RHIDescriptor& desc)
{
    get_logger()->trace("create_instance()");
    return get_device()->init(desc);
}

void api::delete_instance()
{
    get_logger()->trace("delete_instance()");
    get_device()->destroy();
}

bool api::create_adapter(GPUAdapterProps& adapter, const GPUAdapterDescriptor&)
{
    adapter = get_device()->adapter_props;
    return true;
}

void api::delete_adapter()
{
}

bool api::create_surface(GPUSurfaceHandle& surface, const GPUSurfaceDescriptor& desc)
{
    auto dev  = get_device();
    auto swap = SoftSwapchain(desc, dev->textures, dev->texture_views, dev->fences);
    auto ind  = dev->swapchains.add(swap);
    surface   = GPUSurfaceHandle::create(ind);
    return true;
}

void api::delete_surface(GPUSurfaceHandle surface)
{
    get_device()->swapchains.remove(surface.to_slotmap_handle<SoftSwapchain>());
}

bool api::get_surface_extent(GPUSurfaceHandle surface, GPUExtent2D& extent)
{
    auto dev  = get_device();
    auto swap = dev->swapchains.find(surface.to_slotmap_handle<SoftSwapchain>());
    if (!swap) return false;
    extent = swap->extent;
    return true;
}

bool api::get_surface_format(GPUSurfaceHandle surface, GPUTextureFormat& format)
{
    auto dev  = get_device();
    auto swap = dev->swapchains.find(surface.to_slotmap_handle<SoftSwapchain>());
    if (!swap) return false;
    format = swap->format;
    return true;
}

uint api::get_surface_frames(GPUSurfaceHandle surface)
{
    auto dev  = get_device();
    auto swap = dev->swapchains.find(surface.to_slotmap_handle<SoftSwapchain>());
    if (!swap) return 0;
    return static_cast<uint>(swap->frames.size());
}

bool api::create_device(const GPUDeviceDescriptor&)
{
    return true;
}

void api::delete_device()
{
}

bool api::create_fence(GPUFenceHandle& fence)
{
    auto ind = get_device()->fences.add(SoftFence());
    fence    = GPUFenceHandle::create(ind);
    return true;
}

void api::delete_fence(GPUFenceHandle fence)
{
    get_device()->fences.remove(fence.to_slotmap_handle<SoftFence>());
}

bool api::create_buffer(GPUBufferHandle& buffer, const GPUBufferDescriptor& desc)
{
    auto ind = get_device()->buffers.add(SoftBuffer(desc));
    buffer   = GPUBufferHandle::create(ind);
    return true;
}

void api::delete_buffer(GPUBufferHandle buffer)
{
    get_device()->buffers.remove(buffer.to_slotmap_handle<SoftBuffer>());
}

bool api::create_sampler(GPUSamplerHandle& sampler, const GPUSamplerDescriptor& desc)
{
    auto ind = get_device()->samplers.add(SoftSampler(desc));
    sampler  = GPUSamplerHandle::create(ind);
    return true;
}

void api::delete_sampler(GPUSamplerHandle sampler)
{
    get_device()->samplers.remove(sampler.to_slotmap_handle<SoftSampler>());
}

bool api::create_texture(GPUTextureHandle& texture, const GPUTextureDescriptor& desc)
{
    auto ind = get_device()->textures.add(SoftTexture(desc));
    texture  = GPUTextureHandle::create(ind);
    return true;
}

void api::delete_texture(GPUTextureHandle texture)
{
    get_device()->textures.remove(texture.to_slotmap_handle<SoftTexture>());
}

bool api::create_texture_view(GPUTextureViewHandle& view, GPUTextureHandle texture, const GPUTextureViewDescriptor& desc)
{
    auto dev = get_device();
    auto tex = dev->textures.find(texture.to_slotmap_handle<SoftTexture>());
    if (!tex) return false;
    auto ind = dev->texture_views.add(SoftTextureView(texture, desc, *tex));
    view     = GPUTextureViewHandle::create(ind);
    return true;
}

void api::delete_texture_view(GPUTextureViewHandle view)
{
    get_device()->texture_views.remove(view.to_slotmap_handle<SoftTextureView>());
}

bool api::create_shader_module(GPUShaderModuleHandle& shader, const GPUShaderModuleDescriptor& desc)
{
    SoftShaderModule sm{};
    sm.label        = desc.label;
    const char* lbl = desc.label ? desc.label : "<unnamed>";
    if (!desc.data || desc.size <= sizeof(HostShaderMetadata)) {
        get_logger()->error("SoftGPU: shader module '{}' has empty or truncated shader data", lbl);
        return false;
    }

    HostShaderMetadata meta{};
    std::memcpy(&meta, desc.data + desc.size - sizeof(HostShaderMetadata), sizeof(HostShaderMetadata));
    if (meta.magic != HOST_SHADER_MAGIC) {
        get_logger()->error("SoftGPU: shader module '{}' is not a valid HOST-compiled shader binary", lbl);
        return false;
    }

    if (meta.version != HOST_SHADER_VERSION ||
        meta.code_size == 0 ||
        meta.code_size != desc.size - sizeof(HostShaderMetadata) ||
        meta.param_count > HOST_SHADER_MAX_PARAMS) {
        get_logger()->error("SoftGPU: invalid host shader metadata for '{}'", lbl);
        return false;
    }

    String hash_key   = format_lib_hash_key(meta.lib_hash_hi, meta.lib_hash_lo);
    void*  lib_handle = load_host_shared_library(hash_key, desc.data, meta.code_size);
    if (!lib_handle) {
        return false;
    }

    sm.host_library     = lib_handle;
    sm.host_func        = resolve_host_symbol(lib_handle, meta.symbol);
    sm.host_thread_func = resolve_host_thread_symbol(lib_handle, meta.symbol);
    if (!sm.host_func) {
        get_logger()->error("SoftGPU: failed to resolve host shader symbol '{}' for '{}'", meta.symbol, lbl);
        return false;
    }

    sm.param_count         = meta.param_count;
    sm.depth_offset        = meta.depth_offset;
    sm.flags               = meta.flags;
    sm.threadgroup_size[0] = meta.threadgroup_size[0];
    sm.threadgroup_size[1] = meta.threadgroup_size[1];
    sm.threadgroup_size[2] = meta.threadgroup_size[2];
    std::memcpy(sm.params, meta.params, sizeof(meta.params));
    std::strncpy(sm.name, meta.name, sizeof(sm.name) - 1);

    auto ind = get_device()->shader_modules.add(sm);
    shader   = GPUShaderModuleHandle::create(ind);
    return true;
}

void api::delete_shader_module(GPUShaderModuleHandle shader)
{
    get_device()->shader_modules.remove(shader.to_slotmap_handle<SoftShaderModule>());
}

bool api::create_query_set(GPUQuerySetHandle& query, const GPUQuerySetDescriptor& desc)
{
    SoftQuerySet qs{};
    qs.type  = desc.type;
    qs.count = desc.count;
    qs.results.resize(desc.count, 0);
    qs.label = desc.label;
    auto ind = get_device()->query_sets.add(qs);
    query    = GPUQuerySetHandle::create(ind);
    return true;
}

void api::delete_query_set(GPUQuerySetHandle query)
{
    get_device()->query_sets.remove(query.to_slotmap_handle<SoftQuerySet>());
}

bool api::create_blas(GPUBlasHandle& blas, const GPUBlasDescriptor& desc, GPUBlasGeometrySizeDescriptors)
{
    auto ind = get_device()->blases.add(SoftBlas(desc));
    blas     = GPUBlasHandle::create(ind);
    return true;
}

void api::delete_blas(GPUBlasHandle blas)
{
    get_device()->blases.remove(blas.to_slotmap_handle<SoftBlas>());
}

bool api::create_tlas(GPUTlasHandle& tlas, const GPUTlasDescriptor& desc)
{
    auto ind = get_device()->tlases.add(SoftTlas(desc));
    tlas     = GPUTlasHandle::create(ind);
    return true;
}

void api::delete_tlas(GPUTlasHandle tlas)
{
    get_device()->tlases.remove(tlas.to_slotmap_handle<SoftTlas>());
}

bool api::create_pipeline_layout(GPUPipelineLayoutHandle& layout, const GPUPipelineLayoutDescriptor& desc)
{
    auto ind = get_device()->pipeline_layouts.add(SoftPipelineLayout(desc));
    layout   = GPUPipelineLayoutHandle::create(ind);
    return true;
}

void api::delete_pipeline_layout(GPUPipelineLayoutHandle layout)
{
    get_device()->pipeline_layouts.remove(layout.to_slotmap_handle<SoftPipelineLayout>());
}

bool api::create_render_pipeline(GPURenderPipelineHandle& pipeline, const GPURenderPipelineDescriptor& desc)
{
    auto ind = get_device()->render_pipelines.add(SoftRenderPipeline(desc));
    pipeline = GPURenderPipelineHandle::create(ind);
    return true;
}

bool api::create_mesh_pipeline(GPURenderPipelineHandle& pipeline, const GPUMeshPipelineDescriptor& desc)
{
    auto ind = get_device()->render_pipelines.add(SoftRenderPipeline(desc));
    pipeline = GPURenderPipelineHandle::create(ind);
    return true;
}

void api::delete_render_pipeline(GPURenderPipelineHandle pipeline)
{
    get_device()->render_pipelines.remove(pipeline.to_slotmap_handle<SoftRenderPipeline>());
}

bool api::create_compute_pipeline(GPUComputePipelineHandle& pipeline, const GPUComputePipelineDescriptor& desc)
{
    auto ind = get_device()->compute_pipelines.add(SoftComputePipeline(desc));
    pipeline = GPUComputePipelineHandle::create(ind);
    return true;
}

void api::delete_compute_pipeline(GPUComputePipelineHandle pipeline)
{
    get_device()->compute_pipelines.remove(pipeline.to_slotmap_handle<SoftComputePipeline>());
}

bool api::create_raytracing_pipeline(GPURayTracingPipelineHandle& pipeline, const GPURayTracingPipelineDescriptor& desc)
{
    auto ind = get_device()->raytracing_pipelines.add(SoftRayTracingPipeline(desc));
    pipeline = GPURayTracingPipelineHandle::create(ind);
    return true;
}

void api::delete_raytracing_pipeline(GPURayTracingPipelineHandle pipeline)
{
    get_device()->raytracing_pipelines.remove(pipeline.to_slotmap_handle<SoftRayTracingPipeline>());
}

bool api::get_raytracing_shader_group_handles(GPURayTracingPipelineHandle pipeline, uint first_group, uint group_count, GPUSize64 data_size, void* data)
{
    (void)pipeline;
    (void)first_group;
    (void)group_count;
    if (data && data_size > 0) {
        std::memset(data, 0, static_cast<usize>(data_size));
    }
    return true;
}

bool api::create_bind_group(GPUBindGroupHandle& bg, const GPUBindGroupDescriptor& desc)
{
    auto ind = get_device()->bind_groups.add(SoftBindGroup(desc));
    bg       = GPUBindGroupHandle::create(ind);
    return true;
}

bool api::create_bind_group_layout(GPUBindGroupLayoutHandle& layout, const GPUBindGroupLayoutDescriptor& desc)
{
    auto ind = get_device()->bind_group_layouts.add(SoftBindGroupLayout(desc));
    layout   = GPUBindGroupLayoutHandle::create(ind);
    return true;
}

void api::delete_bind_group_layout(GPUBindGroupLayoutHandle layout)
{
    get_device()->bind_group_layouts.remove(layout.to_slotmap_handle<SoftBindGroupLayout>());
}

bool api::create_bind_group_heap(GPUBindGroupHeapHandle& heap, const GPUBindGroupHeapDescriptor&)
{
    heap = GPUBindGroupHeapHandle(get_device()->heap_counter.fetch_add(1));
    return true;
}

void api::delete_bind_group_heap(GPUBindGroupHeapHandle)
{
}

void api::reset_bind_group_heap(GPUBindGroupHeapHandle)
{
}

bool api::create_resource_table(GPUResourceTableHandle& table, const GPUResourceTableDescriptor& desc)
{
    auto ind = get_device()->resource_tables.add(SoftResourceTable(desc));
    table    = GPUResourceTableHandle::create(ind);
    return true;
}

void api::delete_resource_table(GPUResourceTableHandle table)
{
    get_device()->resource_tables.remove(table.to_slotmap_handle<SoftResourceTable>());
}

void api::update_resource_table(GPUResourceTableHandle table, uint count, const GPUResourceTableEntry* entries)
{
    if (auto tbl = get_device()->resource_tables.find(table.to_slotmap_handle<SoftResourceTable>())) {
        tbl->update(count, entries);
    }
}

void api::new_frame()
{
}

void api::end_frame()
{
}

bool api::acquire_next_frame(GPUSurfaceHandle surface, GPUTextureHandle& texture, GPUTextureViewHandle& view,
    GPUFenceHandle& available, GPUFenceHandle& complete, bool& suboptimal)
{
    auto dev  = get_device();
    auto swap = dev->swapchains.find(surface.to_slotmap_handle<SoftSwapchain>());
    if (!swap) return false;
    return swap->acquire_next_frame(texture, view, available, complete, suboptimal);
}

bool api::present_curr_frame(GPUSurfaceHandle surface)
{
    auto dev  = get_device();
    auto swap = dev->swapchains.find(surface.to_slotmap_handle<SoftSwapchain>());
    if (!swap) return false;
    return swap->present(dev->textures);
}

void api::get_mapped_state(GPUBufferHandle buffer, GPUMapState& state)
{
    auto b = get_device()->buffers.find(buffer.to_slotmap_handle<SoftBuffer>());
    if (b)
        state = b->map_state;
    else
        state = GPUMapState::UNMAPPED;
}

void api::get_mapped_range(GPUBufferHandle buffer, MappedBufferRange& range)
{
    auto b = get_device()->buffers.find(buffer.to_slotmap_handle<SoftBuffer>());
    if (b)
        range = b->get_mapped_range();
    else
        range = MappedBufferRange{};
}

void api::map_buffer(GPUBufferHandle buffer, GPUMapMode mode, GPUSize64 offset, GPUSize64 size)
{
    auto b = get_device()->buffers.find(buffer.to_slotmap_handle<SoftBuffer>());
    if (b) b->map(mode, offset, size);
}

void api::unmap_buffer(GPUBufferHandle buffer)
{
    auto b = get_device()->buffers.find(buffer.to_slotmap_handle<SoftBuffer>());
    if (b) b->unmap();
}

void api::wait_idle()
{
}

void api::wait_fence(GPUFenceHandle fence)
{
    auto f = get_device()->fences.find(fence.to_slotmap_handle<SoftFence>());
    if (f) f->wait();
}

bool api::poll_fence(GPUFenceHandle fence)
{
    auto f = get_device()->fences.find(fence.to_slotmap_handle<SoftFence>());
    if (f) return f->poll();
    return true;
}

bool api::get_blas_sizes(GPUBlasHandle, GPUBVHSizes& sizes)
{
    sizes.bvh_size    = 1024 * 1024;
    sizes.build_size  = 1024 * 1024;
    sizes.update_size = 1024 * 1024;
    return true;
}

bool api::get_tlas_sizes(GPUTlasHandle, GPUBVHSizes& sizes)
{
    sizes.bvh_size    = 1024 * 1024;
    sizes.build_size  = 1024 * 1024;
    sizes.update_size = 1024 * 1024;
    return true;
}

bool api::create_command_buffer(GPUCommandEncoderHandle& cmdbuffer, const GPUCommandBufferDescriptor&)
{
    auto  dev = get_device();
    ulong id  = dev->cmd_counter.fetch_add(1);
    cmdbuffer = GPUCommandEncoderHandle(id);
    dev->command(cmdbuffer).reset();
    return true;
}

bool api::create_command_bundle(GPUCommandEncoderHandle& cmdbuffer, const GPUCommandBundleDescriptor&)
{
    auto  dev = get_device();
    ulong id  = dev->cmd_counter.fetch_add(1);
    cmdbuffer = GPUCommandEncoderHandle(id);
    dev->command(cmdbuffer).reset();
    return true;
}

bool api::submit_command_buffer(GPUCommandEncoderHandle cmdbuffer)
{
    auto dev = get_device();
    auto it  = dev->command_buffers.find(cmdbuffer.value);
    if (it != dev->command_buffers.end()) {
        it->second->execute_commands(*dev);
        it->second->reset();
    }
    return true;
}

LYRA_EXPORT void prepare()
{
    // prepare software backend
}

LYRA_EXPORT void cleanup()
{
    // cleanup software backend
}

LYRA_EXPORT RenderAPI create()
{
    auto api                                = RenderAPI{};
    api.get_api_name                        = api::get_api_name;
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
