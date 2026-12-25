#include <cstring>
#include <algorithm>

#include "SoftFiber.h"
#include "SoftSampler.h"
#include "SoftPipeline.h"
#include "SoftCommandBuffer.h"
#include "SoftShaderExecution.h"

using namespace lyra;
using namespace lyra::softgpu;

static usize resolve_dynamic_offset(const SoftDevice& device, const SoftBindGroup* bg, Span<uint> dynamic_offsets, uint binding)
{
    if (!bg || dynamic_offsets.empty() || !bg->desc.layout.valid()) return 0;
    auto bgl = device.bind_group_layouts.find(bg->desc.layout.to_slotmap_handle<SoftBindGroupLayout>());
    if (!bgl) return 0;
    int dyn_idx = bgl->find_dynamic_offset_index(binding);
    if (dyn_idx >= 0 && static_cast<usize>(dyn_idx) < dynamic_offsets.size()) {
        return dynamic_offsets[dyn_idx];
    }
    return 0;
}

static void prepare_host_param_arena(SoftDevice& device, const ExecutionContext& ctx, HostParamArena& arena)
{
    arena.uniform_bytes.fill(0);
    for (auto& pb : arena.pb_bytes) {
        pb.fill(0);
    }
    for (auto& ov : arena.pb_overflow_bytes) {
        if (!ov.empty()) {
            std::memset(ov.data(), 0, ov.size());
        }
    }
    arena.host_tex_count    = 0;
    arena.host_rw_tex_count = 0;
    arena.has_samplers      = false;

    usize max_tex = 16;
    for (const auto& [_, bg_entry] : ctx.bind_groups) {
        if (auto bg = device.bind_groups.find(bg_entry.handle.to_slotmap_handle<SoftBindGroup>())) {
            max_tex += bg->entries.size();
        }
    }
    for (const auto& [_, rt_handle] : ctx.resource_tables) {
        if (auto rt = device.resource_tables.find(rt_handle.to_slotmap_handle<SoftResourceTable>())) {
            max_tex += rt->entries.size();
        }
    }
    if (arena.host_textures.size() < max_tex) {
        arena.host_textures.resize(max_tex);
    }
}

static void flush_host_rw_textures(HostParamArena& arena)
{
    for (uint i = 0; i < arena.host_rw_tex_count; ++i) {
        arena.host_rw_textures[i].flush();
        arena.host_rw_textures[i].release_binding();
    }
    arena.host_rw_tex_count = 0;
}

static void populate_resource_table_param(
    SoftDevice&              device,
    const SoftResourceTable* rt,
    const HostParamBinding&  param,
    ubyte*                   target_buf,
    usize                    target_buf_size,
    Vector<ubyte>&           pb_overflow,
    HostParamArena&          arena)
{
    if (!rt) return;

    // StructuredBuffer<DescriptorHandle<...>> in a ParameterBlock:
    // Slang C++ prelude expects { const void** data; usize count; } (16 bytes).
    if (rt->desc.layout.valid() && param.size >= 16) {
        const usize elem_count = rt->desc.size;
        const usize table_off  = 512 + static_cast<usize>(param.binding) * elem_count * sizeof(void*);
        const usize needed     = table_off + elem_count * sizeof(void*);
        if (pb_overflow.size() < needed || param.offset + 16 > target_buf_size) {
            get_logger()->error("SoftGPU: resource table overflow buffer undersized (needed={}, actual={}, param_offset={})",
                needed, pb_overflow.size(), param.offset);
            return;
        }

        auto ptr_table = reinterpret_cast<const void**>(pb_overflow.data() + table_off);
        for (const auto& [_, entry] : rt->entries) {
            if (entry.binding != param.binding || entry.index >= elem_count) continue;
            if (entry.type == GPUResourceType::TEXTURE && entry.texture.valid()) {
                if (auto v = device.texture_views.find(entry.texture.to_slotmap_handle<SoftTextureView>())) {
                    if (auto t = device.textures.find(v->texture.to_slotmap_handle<SoftTexture>())) {
                        if (arena.host_tex_count < arena.host_textures.size()) {
                            uint tex_idx                 = arena.host_tex_count++;
                            arena.host_textures[tex_idx] = SoftHostTextureWrapper(t, v);
                            ptr_table[entry.index]       = &arena.host_textures[tex_idx];
                        } else {
                            get_logger()->error("SoftGPU: exceeded host texture wrapper capacity ({})", arena.host_textures.size());
                        }
                    }
                }
            } else if (entry.type == GPUResourceType::SAMPLER && entry.sampler.valid()) {
                if (auto s = device.samplers.find(entry.sampler.to_slotmap_handle<SoftSampler>())) {
                    ptr_table[entry.index] = s;
                    arena.has_samplers     = true;
                }
            }
        }
        const void* data_ptr = ptr_table;
        std::memcpy(target_buf + param.offset, &data_ptr, sizeof(void*));
        std::memcpy(target_buf + param.offset + sizeof(void*), &elem_count, sizeof(usize));
        return;
    }

    for (const auto& [_, entry] : rt->entries) {
        if (entry.binding != param.binding && entry.index < param.binding) continue;
        uint  idx          = (entry.binding == param.binding) ? entry.index : (entry.index - param.binding);
        usize elem_stride  = (entry.type == GPUResourceType::BUFFER && param.size >= 16) ? 16 : sizeof(void*);
        usize entry_offset = param.offset + idx * elem_stride;
        if (entry_offset + sizeof(void*) > target_buf_size) continue;

        if (entry.type == GPUResourceType::BUFFER && entry.buffer.buffer.valid()) {
            if (auto ubuf = device.buffers.find(entry.buffer.buffer.to_slotmap_handle<SoftBuffer>())) {
                const void* ptr = ubuf->data.data() + entry.buffer.offset;
                std::memcpy(target_buf + entry_offset, &ptr, sizeof(void*));
            }
        } else if (entry.type == GPUResourceType::TEXTURE && entry.texture.valid()) {
            if (auto v = device.texture_views.find(entry.texture.to_slotmap_handle<SoftTextureView>())) {
                if (auto t = device.textures.find(v->texture.to_slotmap_handle<SoftTexture>())) {
                    if (arena.host_tex_count < arena.host_textures.size()) {
                        uint tex_idx                 = arena.host_tex_count++;
                        arena.host_textures[tex_idx] = SoftHostTextureWrapper(t, v);
                        const void* ptr              = &arena.host_textures[tex_idx];
                        std::memcpy(target_buf + entry_offset, &ptr, sizeof(void*));
                    } else {
                        get_logger()->error("SoftGPU: exceeded host texture wrapper capacity ({})", arena.host_textures.size());
                    }
                }
            }
        } else if (entry.type == GPUResourceType::SAMPLER && entry.sampler.valid()) {
            if (auto s = device.samplers.find(entry.sampler.to_slotmap_handle<SoftSampler>())) {
                const void* ptr    = s;
                arena.has_samplers = true;
                std::memcpy(target_buf + entry_offset, &ptr, sizeof(void*));
            }
        }
    }
}

static void populate_host_shader_params(
    SoftDevice&                 device,
    const ExecutionContext&     ctx,
    HostParamArena&             arena,
    Span<GPUShaderModuleHandle> modules,
    bool                        allow_rw_textures)
{
    prepare_host_param_arena(device, ctx, arena);

    // Pre-size pb_overflow_bytes across all modules BEFORE writing any pointers into uniform_bytes
    // or ParameterBlock tables so vector reallocation can never leave dangling pointers.
    Array<usize, HostParamArena::kMaxSets> overflow_needed{};
    for (auto sm_handle : modules) {
        if (!sm_handle.valid()) continue;
        auto sm = device.shader_modules.find(sm_handle.to_slotmap_handle<SoftShaderModule>());
        if (!sm) continue;

        for (uint i = 0; i < sm->param_count; ++i) {
            const auto& param = sm->params[i];
            if (param.block_offset == 0xFFFF || param.set >= HostParamArena::kMaxSets) continue;

            auto it_bg = ctx.bind_groups.find(param.set);
            if (it_bg != ctx.bind_groups.end() && it_bg->second.handle.valid()) continue;

            auto it_rt = ctx.resource_tables.find(param.set);
            if (it_rt == ctx.resource_tables.end() || !it_rt->second.valid()) continue;

            auto rt = device.resource_tables.find(it_rt->second.to_slotmap_handle<SoftResourceTable>());
            if (!rt) continue;

            usize needed = std::max<usize>(HostParamArena::kPbBytesSize, static_cast<usize>(rt->desc.size) * 16);
            if (rt->desc.layout.valid() && param.size >= 16) {
                const usize elem_count = rt->desc.size;
                const usize table_end  = 512 + (static_cast<usize>(param.binding) + 1) * elem_count * sizeof(void*);
                needed                 = std::max(needed, table_end);
            }
            overflow_needed[param.set] = std::max(overflow_needed[param.set], needed);
        }
    }

    for (usize s = 0; s < HostParamArena::kMaxSets; ++s) {
        if (overflow_needed[s] > 0) {
            if (arena.pb_overflow_bytes[s].size() < overflow_needed[s]) {
                arena.pb_overflow_bytes[s].resize(overflow_needed[s], 0);
            }
            std::memset(arena.pb_overflow_bytes[s].data(), 0, overflow_needed[s]);
        }
    }

    for (auto sm_handle : modules) {
        if (!sm_handle.valid()) continue;
        auto sm = device.shader_modules.find(sm_handle.to_slotmap_handle<SoftShaderModule>());
        if (!sm || sm->param_count == 0) continue;

        for (uint i = 0; i < sm->param_count; ++i) {
            const auto& param = sm->params[i];

            ubyte* target_buf      = nullptr;
            usize  target_buf_size = 0;

            if (param.block_offset != 0xFFFF) {
                if (param.set >= HostParamArena::kMaxSets) {
                    get_logger()->error("SoftGPU: shader '{}' parameter set {} exceeds max sets ({})",
                        sm->name, param.set, HostParamArena::kMaxSets);
                    continue;
                }
                if (overflow_needed[param.set] > 0) {
                    target_buf      = arena.pb_overflow_bytes[param.set].data();
                    target_buf_size = arena.pb_overflow_bytes[param.set].size();
                } else {
                    target_buf      = arena.pb_bytes[param.set].data();
                    target_buf_size = arena.pb_bytes[param.set].size();
                }

                if (param.block_offset + sizeof(void*) <= arena.uniform_bytes.size()) {
                    const void* pb_ptr = target_buf;
                    std::memcpy(arena.uniform_bytes.data() + param.block_offset, &pb_ptr, sizeof(void*));
                } else {
                    get_logger()->error("SoftGPU: shader '{}' ParameterBlock offset {} exceeds uniform buffer size ({})",
                        sm->name, param.block_offset, arena.uniform_bytes.size());
                    continue;
                }
            } else {
                target_buf      = arena.uniform_bytes.data();
                target_buf_size = arena.uniform_bytes.size();
            }

            if (param.offset + sizeof(void*) > target_buf_size) {
                get_logger()->error("SoftGPU: shader '{}' parameter offset {} exceeds target buffer size ({})",
                    sm->name, param.offset, target_buf_size);
                continue;
            }

            if (param.is_immediates) {
                if (!ctx.immediates_data.empty()) {
                    const void* ptr = ctx.immediates_data.data();
                    std::memcpy(target_buf + param.offset, &ptr, sizeof(void*));
                }
                continue;
            }

            auto it_bg = ctx.bind_groups.find(param.set);
            if (it_bg == ctx.bind_groups.end() || !it_bg->second.handle.valid()) {
                auto it_rt = ctx.resource_tables.find(param.set);
                if (it_rt != ctx.resource_tables.end() && it_rt->second.valid()) {
                    auto rt = device.resource_tables.find(it_rt->second.to_slotmap_handle<SoftResourceTable>());
                    populate_resource_table_param(
                        device, rt, param, target_buf, target_buf_size,
                        arena.pb_overflow_bytes[param.set], arena);
                }
                continue;
            }

            auto bg = device.bind_groups.find(it_bg->second.handle.to_slotmap_handle<SoftBindGroup>());
            if (!bg) continue;

            for (const auto& entry : bg->entries) {
                if (entry.binding != param.binding) continue;

                usize elem_stride  = (entry.type == GPUResourceType::BUFFER && param.size >= 16) ? 16 : sizeof(void*);
                usize entry_offset = param.offset + entry.index * elem_stride;
                if (entry_offset + sizeof(void*) > target_buf_size) continue;

                if (entry.type == GPUResourceType::BUFFER && entry.buffer.buffer.valid()) {
                    if (auto ubuf = device.buffers.find(entry.buffer.buffer.to_slotmap_handle<SoftBuffer>())) {
                        usize       dyn_off = resolve_dynamic_offset(device, bg, it_bg->second.dynamic_offsets, entry.binding);
                        usize       eff_off = entry.buffer.offset + dyn_off;
                        const void* ptr     = ubuf->data.data() + eff_off;
                        std::memcpy(target_buf + entry_offset, &ptr, sizeof(void*));
                        if (param.size >= 16) {
                            usize buf_size = (ubuf->data.size() > eff_off) ? (ubuf->data.size() - eff_off) : 0;
                            std::memcpy(target_buf + entry_offset + 8, &buf_size, sizeof(usize));
                        }
                    }
                } else if (entry.type == GPUResourceType::TEXTURE && entry.texture.valid()) {
                    if (auto v = device.texture_views.find(entry.texture.to_slotmap_handle<SoftTextureView>())) {
                        if (auto t = device.textures.find(v->texture.to_slotmap_handle<SoftTexture>())) {
                            if (arena.host_tex_count < arena.host_textures.size()) {
                                uint tex_idx                 = arena.host_tex_count++;
                                arena.host_textures[tex_idx] = SoftHostTextureWrapper(t, v);
                                const void* ptr              = &arena.host_textures[tex_idx];
                                std::memcpy(target_buf + entry_offset, &ptr, sizeof(void*));
                            } else {
                                get_logger()->error("SoftGPU: exceeded host texture wrapper capacity ({})", arena.host_textures.size());
                            }
                        }
                    }
                } else if (allow_rw_textures && entry.type == GPUResourceType::STORAGE_TEXTURE && entry.texture.valid()) {
                    if (auto v = device.texture_views.find(entry.texture.to_slotmap_handle<SoftTextureView>())) {
                        if (auto t = device.textures.find(v->texture.to_slotmap_handle<SoftTexture>())) {
                            if (arena.host_rw_tex_count < HostParamArena::kMaxRwTextures) {
                                uint tex_idx = arena.host_rw_tex_count++;
                                arena.host_rw_textures[tex_idx].reset(t, v, &device.thread_pool);
                                const void* ptr = &arena.host_rw_textures[tex_idx];
                                std::memcpy(target_buf + entry_offset, &ptr, sizeof(void*));
                            } else {
                                get_logger()->error("SoftGPU: exceeded max bound storage textures ({})", HostParamArena::kMaxRwTextures);
                            }
                        }
                    }
                } else if (entry.type == GPUResourceType::SAMPLER && entry.sampler.valid()) {
                    if (auto s = device.samplers.find(entry.sampler.to_slotmap_handle<SoftSampler>())) {
                        const void* ptr    = s;
                        arena.has_samplers = true;
                        std::memcpy(target_buf + entry_offset, &ptr, sizeof(void*));
                    }
                } else if (entry.type == GPUResourceType::ACCELERATION_STRUCTURE && entry.tlas.valid()) {
                    if (auto tlas = device.tlases.find(entry.tlas.to_slotmap_handle<SoftTlas>())) {
                        const void* ptr = tlas;
                        std::memcpy(target_buf + entry_offset, &ptr, sizeof(void*));
                    }
                }
            }
        }
    }
}

struct SoftVertexStreamAttr
{
    const ubyte*    base_ptr        = nullptr;
    GPUSize64       stride          = 0;
    GPUSize64       src_offset      = 0;
    GPUSize64       dst_offset      = 0;
    GPUSize64       size            = 0;
    GPUSize64       dst_size        = 0;
    GPUSize64       buf_size        = 0;
    uint            shader_location = 0;
    GPUVertexFormat format          = GPUVertexFormat::FLOAT32x4;
    bool            is_instance     = false;
};

struct SoftVertexStreamLayout
{
    static constexpr usize               kMaxAssembledBytes = 256;
    SmallVector<SoftVertexStreamAttr, 8> attrs;
    bool                                 valid = true;

    void init(SoftDevice& device, const ExecutionContext& ctx)
    {
        attrs.clear();
        valid = true;
        if (!ctx.render_pipeline || ctx.render_pipeline->vertex_buffers.empty()) return;

        for (usize s = 0; s < ctx.render_pipeline->vertex_buffers.size(); ++s) {
            const auto& vb   = ctx.render_pipeline->vertex_buffers[s];
            auto        it_s = ctx.vertex_buffers.find(static_cast<uint>(s));
            if (it_s == ctx.vertex_buffers.end()) continue;
            auto buf = device.buffers.find(it_s->second.buffer.to_slotmap_handle<SoftBuffer>());
            if (!buf || it_s->second.offset > buf->data.size()) continue;

            const ubyte* s_ptr      = buf->data.data() + it_s->second.offset;
            GPUSize64    avail_size = buf->data.size() - it_s->second.offset;

            for (const auto& attr : vb.attributes) {
                SoftVertexStreamAttr sa{};
                sa.base_ptr   = s_ptr;
                sa.stride     = vb.array_stride;
                sa.src_offset = attr.offset;
                sa.format     = attr.format;
                sa.size       = get_vertex_format_size(attr.format);
                if (attr.format == GPUVertexFormat::UNORM8x4 || attr.format == GPUVertexFormat::SNORM8x4 ||
                    attr.format == GPUVertexFormat::UNORM8x4_BGRA) {
                    sa.dst_size = sizeof(float) * 4;
                } else if (attr.format == GPUVertexFormat::UNORM8x2 || attr.format == GPUVertexFormat::SNORM8x2) {
                    sa.dst_size = sizeof(float) * 2;
                } else if (attr.format == GPUVertexFormat::UNORM8 || attr.format == GPUVertexFormat::SNORM8) {
                    sa.dst_size = sizeof(float);
                } else {
                    sa.dst_size = sa.size;
                }
                sa.buf_size        = avail_size;
                sa.shader_location = attr.shader_location;
                sa.is_instance     = (vb.step_mode == GPUVertexStepMode::INSTANCE);
                attrs.push_back(sa);
            }
        }

        if (!attrs.empty()) {
            std::sort(attrs.begin(), attrs.end(), [](const SoftVertexStreamAttr& a, const SoftVertexStreamAttr& b) {
                return a.shader_location < b.shader_location;
            });
            GPUSize64 cur_dst = 0;
            for (auto& sa : attrs) {
                sa.dst_offset = cur_dst;
                cur_dst += sa.dst_size;
            }
            if (cur_dst > kMaxAssembledBytes) {
                get_logger()->error("SoftGPU: assembled vertex input size ({} bytes) exceeds max ({} bytes)", cur_dst, kMaxAssembledBytes);
                valid = false;
            }
        }
    }

    SoftShadedVertex shade_vertex(void* vshader_func, void* uniform_state, uint vert_idx, uint inst_idx) const
    {
        SoftShadedVertex   sv{};
        ShadedVertexOutput vs_out{};
        if (!attrs.empty()) {
            alignas(16) ubyte assembled_v[kMaxAssembledBytes] = {};
            for (const auto& sa : attrs) {
                uint      step_idx = sa.is_instance ? inst_idx : vert_idx;
                GPUSize64 offset   = static_cast<GPUSize64>(step_idx) * sa.stride + sa.src_offset;
                if (offset + sa.size > sa.buf_size) continue;

                const ubyte* src = sa.base_ptr + offset;
                if (sa.format == GPUVertexFormat::UNORM8x4) {
                    float rgba[4] = {src[0] / 255.0f, src[1] / 255.0f, src[2] / 255.0f, src[3] / 255.0f};
                    std::memcpy(assembled_v + sa.dst_offset, rgba, sizeof(rgba));
                } else if (sa.format == GPUVertexFormat::UNORM8x4_BGRA) {
                    float rgba[4] = {src[2] / 255.0f, src[1] / 255.0f, src[0] / 255.0f, src[3] / 255.0f};
                    std::memcpy(assembled_v + sa.dst_offset, rgba, sizeof(rgba));
                } else if (sa.format == GPUVertexFormat::SNORM8x4) {
                    const auto s       = reinterpret_cast<const int8_t*>(src);
                    float      rgba[4] = {
                        std::max(-1.0f, s[0] / 127.0f),
                        std::max(-1.0f, s[1] / 127.0f),
                        std::max(-1.0f, s[2] / 127.0f),
                        std::max(-1.0f, s[3] / 127.0f),
                    };
                    std::memcpy(assembled_v + sa.dst_offset, rgba, sizeof(rgba));
                } else if (sa.format == GPUVertexFormat::UNORM8x2) {
                    float rg[2] = {src[0] / 255.0f, src[1] / 255.0f};
                    std::memcpy(assembled_v + sa.dst_offset, rg, sizeof(rg));
                } else if (sa.format == GPUVertexFormat::SNORM8x2) {
                    const auto s     = reinterpret_cast<const int8_t*>(src);
                    float      rg[2] = {std::max(-1.0f, s[0] / 127.0f), std::max(-1.0f, s[1] / 127.0f)};
                    std::memcpy(assembled_v + sa.dst_offset, rg, sizeof(rg));
                } else if (sa.format == GPUVertexFormat::UNORM8) {
                    float r = src[0] / 255.0f;
                    std::memcpy(assembled_v + sa.dst_offset, &r, sizeof(r));
                } else if (sa.format == GPUVertexFormat::SNORM8) {
                    float r = std::max(-1.0f, reinterpret_cast<const int8_t*>(src)[0] / 127.0f);
                    std::memcpy(assembled_v + sa.dst_offset, &r, sizeof(r));
                } else {
                    std::memcpy(assembled_v + sa.dst_offset, src, static_cast<usize>(sa.size));
                }
            }
            invoke_vertex_shader(vshader_func, assembled_v, vs_out, uniform_state);
        } else {
            struct
            {
                uint vertex_id;
                uint instance_id;
            } vs_sys{vert_idx, inst_idx};
            invoke_vertex_shader(vshader_func, &vs_sys, vs_out, uniform_state);
        }

        sv.position = vs_out.position;
        std::memcpy(sv.varyings, vs_out.varyings, sizeof(sv.varyings));
        return sv;
    }
};

static bool setup_rasterizer_context(SoftDevice& device, const ExecutionContext& ctx, SoftRasterizerContext& r_ctx)
{
    if (!ctx.render_pipeline) return false;
    if (!ctx.render_pipeline->vshader_func) {
        get_logger()->error("SoftGPU: draw called on render pipeline '{}' without a valid HOST vertex shader",
            ctx.render_pipeline->label ? ctx.render_pipeline->label : "<unnamed>");
        return false;
    }

    auto&                           arena   = *ctx.param_arena;
    Array<GPUShaderModuleHandle, 2> modules = {
        ctx.render_pipeline->vshader_module,
        ctx.render_pipeline->fshader_module,
    };
    populate_host_shader_params(device, ctx, arena, modules, false);

    r_ctx.color_attachment         = ctx.color_attachment;
    r_ctx.color_layer              = ctx.color_layer;
    r_ctx.color_attachments        = ctx.color_attachments;
    r_ctx.color_layers             = ctx.color_layers;
    r_ctx.depth_stencil_attachment = ctx.depth_stencil_attachment;
    r_ctx.depth_layer              = ctx.depth_layer;
    r_ctx.viewport                 = ctx.viewport;
    r_ctx.scissor                  = ctx.scissor;
    r_ctx.stencil_reference        = ctx.stencil_reference;
    r_ctx.primitive                = ctx.render_pipeline->primitive;
    r_ctx.depth_stencil            = ctx.render_pipeline->depth_stencil;
    r_ctx.color_targets            = ctx.render_pipeline->color_targets;
    if (!ctx.render_pipeline->color_targets.empty()) {
        r_ctx.color_target = ctx.render_pipeline->color_targets[0];
    }
    r_ctx.fshader_func  = ctx.render_pipeline->fshader_func;
    r_ctx.depth_offset  = ctx.render_pipeline->depth_offset;
    r_ctx.uniform_state = arena.uniform_bytes.data();
    r_ctx.has_samplers  = arena.has_samplers;
    return true;
}

static void execute_draw(SoftDevice& device, ExecutionContext& ctx, uint vertex_count, uint instance_count, uint first_vertex, uint first_instance)
{
    if (instance_count == 0 || vertex_count == 0) return;

    SoftRasterizerContext r_ctx{};
    if (!setup_rasterizer_context(device, ctx, r_ctx)) return;

    SoftVertexStreamLayout stream_layout;
    stream_layout.init(device, ctx);
    if (!stream_layout.valid) return;

    bool is_strip = (r_ctx.primitive.topology == GPUPrimitiveTopology::TRIANGLE_STRIP);
    uint num_tris = is_strip ? (vertex_count >= 3 ? vertex_count - 2 : 0) : (vertex_count / 3);
    if (num_tris == 0) return;

    void* vshader_func  = ctx.render_pipeline->vshader_func;
    void* uniform_state = r_ctx.uniform_state;

    static thread_local Vector<SoftRasterTriangle> tls_draw_tris;
    Vector<SoftRasterTriangle>&                    draw_tris = tls_draw_tris;
    draw_tris.clear();

    static thread_local Vector<SoftShadedVertex> tls_verts;
    Vector<SoftShadedVertex>&                    verts = tls_verts;

    for (uint inst = 0; inst < instance_count; ++inst) {
        uint current_inst = first_instance + inst;
        if (vertex_count >= 256 && device.thread_pool.thread_count() > 1) {
            verts.resize(vertex_count);
            constexpr uint CHUNK_SIZE = 64;
            uint           num_chunks = (vertex_count + CHUNK_SIZE - 1) / CHUNK_SIZE;
            device.thread_pool.parallel_for(num_chunks, [&](uint chunk) {
                uint start = chunk * CHUNK_SIZE;
                uint end   = std::min(start + CHUNK_SIZE, vertex_count);
                for (uint i = start; i < end; ++i) {
                    verts[i] = stream_layout.shade_vertex(vshader_func, uniform_state, first_vertex + i, current_inst);
                }
            });
            for (uint t = 0; t < num_tris; ++t) {
                uint off0, off1, off2;
                if (is_strip) {
                    if ((t & 1u) == 0u) {
                        off0 = t;
                        off1 = t + 1;
                        off2 = t + 2;
                    } else {
                        off0 = t + 1;
                        off1 = t;
                        off2 = t + 2;
                    }
                } else {
                    off0 = t * 3 + 0;
                    off1 = t * 3 + 1;
                    off2 = t * 3 + 2;
                }
                SoftRasterizer::clip_and_project_triangle(verts[off0], verts[off1], verts[off2], ctx.viewport, draw_tris);
                if (draw_tris.size() >= 4096) {
                    SoftRasterizer::rasterize_triangles(draw_tris, r_ctx, &device.thread_pool);
                    draw_tris.clear();
                }
            }
        } else {
            for (uint t = 0; t < num_tris; ++t) {
                uint off0, off1, off2;
                if (is_strip) {
                    if ((t & 1u) == 0u) {
                        off0 = t;
                        off1 = t + 1;
                        off2 = t + 2;
                    } else {
                        off0 = t + 1;
                        off1 = t;
                        off2 = t + 2;
                    }
                } else {
                    off0 = t * 3 + 0;
                    off1 = t * 3 + 1;
                    off2 = t * 3 + 2;
                }

                SoftShadedVertex v0 = stream_layout.shade_vertex(vshader_func, uniform_state, first_vertex + off0, current_inst);
                SoftShadedVertex v1 = stream_layout.shade_vertex(vshader_func, uniform_state, first_vertex + off1, current_inst);
                SoftShadedVertex v2 = stream_layout.shade_vertex(vshader_func, uniform_state, first_vertex + off2, current_inst);

                SoftRasterizer::clip_and_project_triangle(v0, v1, v2, ctx.viewport, draw_tris);
                if (draw_tris.size() >= 4096) {
                    SoftRasterizer::rasterize_triangles(draw_tris, r_ctx, &device.thread_pool);
                    draw_tris.clear();
                }
            }
        }
    }
    if (!draw_tris.empty()) {
        SoftRasterizer::rasterize_triangles(draw_tris, r_ctx, &device.thread_pool);
    }
}

static void execute_draw_indexed(SoftDevice& device, ExecutionContext& ctx, uint index_count, uint instance_count, uint first_index, int32_t base_vertex, uint first_instance)
{
    if (instance_count == 0 || index_count == 0) return;
    if (!ctx.color_attachment && ctx.color_attachments.empty() && !ctx.depth_stencil_attachment) return;

    auto ibuf = device.buffers.find(ctx.index_buffer.buffer.to_slotmap_handle<SoftBuffer>());
    if (!ibuf) return;

    SoftRasterizerContext r_ctx{};
    if (!setup_rasterizer_context(device, ctx, r_ctx)) return;

    SoftVertexStreamLayout stream_layout;
    stream_layout.init(device, ctx);
    if (!stream_layout.valid) return;

    const ubyte* idata      = ibuf->data.data() + ctx.index_buffer.offset;
    auto         read_index = [&](uint idx) -> uint {
        if (ctx.index_buffer.format == GPUIndexFormat::UINT16) {
            return reinterpret_cast<const ushort*>(idata)[idx];
        }
        return reinterpret_cast<const uint*>(idata)[idx];
    };

    bool is_strip = (r_ctx.primitive.topology == GPUPrimitiveTopology::TRIANGLE_STRIP);
    uint num_tris = is_strip ? (index_count >= 3 ? index_count - 2 : 0) : (index_count / 3);
    if (num_tris == 0) return;

    void* vshader_func  = ctx.render_pipeline->vshader_func;
    void* uniform_state = r_ctx.uniform_state;

    static thread_local Vector<SoftRasterTriangle> tls_draw_tris;
    Vector<SoftRasterTriangle>&                    draw_tris = tls_draw_tris;
    draw_tris.clear();

    // Post-transform vertex cache + parallel vertex shading for indexed meshes:
    // shade each unique referenced vertex once per instance instead of once per triangle corner.
    const uint used_index_count = is_strip ? index_count : (num_tris * 3);
    bool       use_vcache       = false;
    uint       min_idx          = UINT32_MAX;
    uint       max_idx          = 0;

    if (used_index_count >= 12) {
        for (uint i = 0; i < used_index_count; ++i) {
            uint v = read_index(first_index + i) + static_cast<uint>(base_vertex);
            if (v < min_idx) min_idx = v;
            if (v > max_idx) max_idx = v;
        }
        if (max_idx >= min_idx) {
            ulong span = static_cast<ulong>(max_idx - min_idx) + 1u;
            if (span <= 262144u && span <= static_cast<ulong>(used_index_count) * 2u) {
                use_vcache = true;
            }
        }
    }

    if (use_vcache) {
        const uint span = max_idx - min_idx + 1u;

        static thread_local Vector<ubyte>            tls_used;
        static thread_local Vector<uint>             tls_unique_verts;
        static thread_local Vector<SoftShadedVertex> tls_verts;

        Vector<ubyte>&            used         = tls_used;
        Vector<uint>&             unique_verts = tls_unique_verts;
        Vector<SoftShadedVertex>& verts        = tls_verts;

        used.assign(span, 0u);
        unique_verts.clear();
        for (uint i = 0; i < used_index_count; ++i) {
            uint v   = read_index(first_index + i) + static_cast<uint>(base_vertex);
            uint rel = v - min_idx;
            if (!used[rel]) {
                used[rel] = 1u;
                unique_verts.push_back(v);
            }
        }
        verts.resize(span);

        const uint unique_count = static_cast<uint>(unique_verts.size());
        for (uint inst = 0; inst < instance_count; ++inst) {
            uint current_inst = first_instance + inst;

            if (unique_count >= 128 && device.thread_pool.thread_count() > 1) {
                constexpr uint CHUNK_SIZE = 64;
                uint           num_chunks = (unique_count + CHUNK_SIZE - 1) / CHUNK_SIZE;
                device.thread_pool.parallel_for(num_chunks, [&](uint chunk) {
                    uint start = chunk * CHUNK_SIZE;
                    uint end   = std::min(start + CHUNK_SIZE, unique_count);
                    for (uint k = start; k < end; ++k) {
                        uint v             = unique_verts[k];
                        verts[v - min_idx] = stream_layout.shade_vertex(vshader_func, uniform_state, v, current_inst);
                    }
                });
            } else {
                for (uint k = 0; k < unique_count; ++k) {
                    uint v             = unique_verts[k];
                    verts[v - min_idx] = stream_layout.shade_vertex(vshader_func, uniform_state, v, current_inst);
                }
            }

            for (uint t = 0; t < num_tris; ++t) {
                uint off0, off1, off2;
                if (is_strip) {
                    if ((t & 1u) == 0u) {
                        off0 = t;
                        off1 = t + 1;
                        off2 = t + 2;
                    } else {
                        off0 = t + 1;
                        off1 = t;
                        off2 = t + 2;
                    }
                } else {
                    off0 = t * 3 + 0;
                    off1 = t * 3 + 1;
                    off2 = t * 3 + 2;
                }

                uint i0 = read_index(first_index + off0) + static_cast<uint>(base_vertex) - min_idx;
                uint i1 = read_index(first_index + off1) + static_cast<uint>(base_vertex) - min_idx;
                uint i2 = read_index(first_index + off2) + static_cast<uint>(base_vertex) - min_idx;

                SoftRasterizer::clip_and_project_triangle(verts[i0], verts[i1], verts[i2], ctx.viewport, draw_tris);
                if (draw_tris.size() >= 4096) {
                    SoftRasterizer::rasterize_triangles(draw_tris, r_ctx, &device.thread_pool);
                    draw_tris.clear();
                }
            }
        }
    } else {
        for (uint inst = 0; inst < instance_count; ++inst) {
            uint current_inst = first_instance + inst;
            for (uint t = 0; t < num_tris; ++t) {
                uint off0, off1, off2;
                if (is_strip) {
                    if ((t & 1u) == 0u) {
                        off0 = t;
                        off1 = t + 1;
                        off2 = t + 2;
                    } else {
                        off0 = t + 1;
                        off1 = t;
                        off2 = t + 2;
                    }
                } else {
                    off0 = t * 3 + 0;
                    off1 = t * 3 + 1;
                    off2 = t * 3 + 2;
                }

                uint i0 = read_index(first_index + off0) + static_cast<uint>(base_vertex);
                uint i1 = read_index(first_index + off1) + static_cast<uint>(base_vertex);
                uint i2 = read_index(first_index + off2) + static_cast<uint>(base_vertex);

                SoftShadedVertex v0 = stream_layout.shade_vertex(vshader_func, uniform_state, i0, current_inst);
                SoftShadedVertex v1 = stream_layout.shade_vertex(vshader_func, uniform_state, i1, current_inst);
                SoftShadedVertex v2 = stream_layout.shade_vertex(vshader_func, uniform_state, i2, current_inst);

                SoftRasterizer::clip_and_project_triangle(v0, v1, v2, ctx.viewport, draw_tris);
                if (draw_tris.size() >= 4096) {
                    SoftRasterizer::rasterize_triangles(draw_tris, r_ctx, &device.thread_pool);
                    draw_tris.clear();
                }
            }
        }
    }
    if (!draw_tris.empty()) {
        SoftRasterizer::rasterize_triangles(draw_tris, r_ctx, &device.thread_pool);
    }
}

static void execute_dispatch_workgroups(SoftDevice& device, ExecutionContext& ctx, uint x, uint y, uint z)
{
    if (x == 0 || y == 0 || z == 0) return;
    if (!ctx.compute_pipeline) return;
    if (!ctx.compute_pipeline->cshader_func || !ctx.compute_pipeline->compute.module.valid()) {
        get_logger()->error("SoftGPU: dispatch_workgroups called on compute pipeline '{}' without a valid HOST compute shader",
            ctx.compute_pipeline->label ? ctx.compute_pipeline->label : "<unnamed>");
        return;
    }

    auto&                           arena   = *ctx.param_arena;
    Array<GPUShaderModuleHandle, 1> modules = {ctx.compute_pipeline->compute.module};
    populate_host_shader_params(device, ctx, arena, modules, true);

    const bool needs_workgroup_runtime =
        (ctx.compute_pipeline->flags & (HOST_SHADER_FLAG_HAS_BARRIER | HOST_SHADER_FLAG_HAS_LDS)) != 0 &&
        ctx.compute_pipeline->cshader_thread_func != nullptr;

    if (needs_workgroup_runtime) {
        auto       thread_fn   = reinterpret_cast<SlangComputeThreadCallable>(ctx.compute_pipeline->cshader_thread_func);
        const bool has_barrier = (ctx.compute_pipeline->flags & HOST_SHADER_FLAG_HAS_BARRIER) != 0;
        const uint tg[3]       = {
            ctx.compute_pipeline->threadgroup_size[0],
            ctx.compute_pipeline->threadgroup_size[1],
            ctx.compute_pipeline->threadgroup_size[2],
        };
        const uint total_wg = x * y * z;
        const uint xy       = x * y;
        if (total_wg <= 1 || device.thread_pool.thread_count() <= 1) {
            for (uint gz = 0; gz < z; ++gz) {
                for (uint gy = 0; gy < y; ++gy) {
                    for (uint gx = 0; gx < x; ++gx) {
                        uint gid[3] = {gx, gy, gz};
                        execute_workgroup(thread_fn, gid, tg, arena.uniform_bytes.data(), has_barrier);
                    }
                }
            }
        } else {
            device.thread_pool.parallel_for(total_wg, [&](uint wg) {
                uint gz     = wg / xy;
                uint rem    = wg - gz * xy;
                uint gy     = rem / x;
                uint gx     = rem - gy * x;
                uint gid[3] = {gx, gy, gz};
                execute_workgroup(thread_fn, gid, tg, arena.uniform_bytes.data(), has_barrier);
            });
        }
    } else {
        auto func     = reinterpret_cast<SlangComputeCallable>(ctx.compute_pipeline->cshader_func);
        uint max_axis = std::max({x, y, z});
        uint total_wg = x * y * z;
        if (max_axis <= 1 || total_wg < 4 || device.thread_pool.thread_count() <= 1) {
            ComputeVaryingInput vi{{0, 0, 0}, {x, y, z}};
            func(&vi, nullptr, arena.uniform_bytes.data());
        } else {
            uint num_threads = device.thread_pool.thread_count();
            if (z >= y && z >= x) {
                uint chunk_count = std::min(z, num_threads * 4);
                device.thread_pool.parallel_for(chunk_count, [&](uint chunk) {
                    uint z0 = (chunk * z) / chunk_count;
                    uint z1 = ((chunk + 1) * z) / chunk_count;
                    if (z0 < z1) {
                        ComputeVaryingInput vi{{0, 0, z0}, {x, y, z1}};
                        func(&vi, nullptr, arena.uniform_bytes.data());
                    }
                });
            } else if (y >= x) {
                uint chunk_count = std::min(y, num_threads * 4);
                device.thread_pool.parallel_for(chunk_count, [&](uint chunk) {
                    uint y0 = (chunk * y) / chunk_count;
                    uint y1 = ((chunk + 1) * y) / chunk_count;
                    if (y0 < y1) {
                        ComputeVaryingInput vi{{0, y0, 0}, {x, y1, z}};
                        func(&vi, nullptr, arena.uniform_bytes.data());
                    }
                });
            } else {
                uint chunk_count = std::min(x, num_threads * 4);
                device.thread_pool.parallel_for(chunk_count, [&](uint chunk) {
                    uint x0 = (chunk * x) / chunk_count;
                    uint x1 = ((chunk + 1) * x) / chunk_count;
                    if (x0 < x1) {
                        ComputeVaryingInput vi{{x0, 0, 0}, {x1, y, z}};
                        func(&vi, nullptr, arena.uniform_bytes.data());
                    }
                });
            }
        }
    }

    flush_host_rw_textures(arena);
}

void SoftCommandBuffer::reset()
{
    commands.clear();
    rp_color_pool.clear();
    rp_ds_pool.clear();
    dynamic_offsets_pool.clear();
    immediates_pool.clear();
    copy_buf_tex_pool.clear();
    copy_tex_buf_pool.clear();
    copy_tex_tex_pool.clear();
    blas_pool.clear();
    tlas_pool.clear();
}

void SoftCommandBuffer::begin_render_pass(const GPURenderPassDescriptor& desc)
{
    SoftCommand cmd{};
    cmd.type                          = SoftCommandType::BEGIN_RENDER_PASS;
    cmd.begin_render_pass.color_begin = static_cast<uint>(rp_color_pool.size());
    cmd.begin_render_pass.color_count = static_cast<uint>(desc.color_attachments.size());
    cmd.begin_render_pass.ds_index    = static_cast<uint>(rp_ds_pool.size());
    rp_color_pool.insert(rp_color_pool.end(), desc.color_attachments.begin(), desc.color_attachments.end());
    rp_ds_pool.push_back(desc.depth_stencil_attachment);
    commands.push_back(cmd);
}

void SoftCommandBuffer::end_render_pass()
{
    SoftCommand cmd{};
    cmd.type = SoftCommandType::END_RENDER_PASS;
    commands.push_back(cmd);
}

void SoftCommandBuffer::set_viewport(float x, float y, float w, float h, float min_d, float max_d)
{
    SoftCommand cmd{};
    cmd.type         = SoftCommandType::SET_VIEWPORT;
    cmd.set_viewport = {x, y, w, h, min_d, max_d};
    commands.push_back(cmd);
}

void SoftCommandBuffer::set_scissor(int32_t x, int32_t y, int32_t w, int32_t h)
{
    SoftCommand cmd{};
    cmd.type        = SoftCommandType::SET_SCISSOR;
    cmd.set_scissor = {x, y, w, h};
    commands.push_back(cmd);
}

void SoftCommandBuffer::set_render_pipeline(GPURenderPipelineHandle pipeline)
{
    SoftCommand cmd{};
    cmd.type                = SoftCommandType::SET_RENDER_PIPELINE;
    cmd.set_render_pipeline = {pipeline};
    commands.push_back(cmd);
}

void SoftCommandBuffer::set_compute_pipeline(GPUComputePipelineHandle pipeline)
{
    SoftCommand cmd{};
    cmd.type                 = SoftCommandType::SET_COMPUTE_PIPELINE;
    cmd.set_compute_pipeline = {pipeline};
    commands.push_back(cmd);
}

void SoftCommandBuffer::set_raytracing_pipeline(GPURayTracingPipelineHandle pipeline)
{
    SoftCommand cmd{};
    cmd.type                    = SoftCommandType::SET_RAYTRACING_PIPELINE;
    cmd.set_raytracing_pipeline = {pipeline};
    commands.push_back(cmd);
}

void SoftCommandBuffer::set_bind_group(uint index, GPUBindGroupHandle bind_group, Span<uint> dynamic_offsets)
{
    SoftCommand cmd{};
    cmd.type                         = SoftCommandType::SET_BIND_GROUP;
    cmd.set_bind_group.index         = index;
    cmd.set_bind_group.bind_group    = bind_group;
    cmd.set_bind_group.offsets_begin = static_cast<uint>(dynamic_offsets_pool.size());
    cmd.set_bind_group.offsets_count = static_cast<uint>(dynamic_offsets.size());
    if (!dynamic_offsets.empty()) {
        dynamic_offsets_pool.insert(dynamic_offsets_pool.end(), dynamic_offsets.begin(), dynamic_offsets.end());
    }
    commands.push_back(cmd);
}

void SoftCommandBuffer::set_resource_table(uint index, GPUResourceTableHandle table)
{
    SoftCommand cmd{};
    cmd.type               = SoftCommandType::SET_RESOURCE_TABLE;
    cmd.set_resource_table = {index, table};
    commands.push_back(cmd);
}

void SoftCommandBuffer::set_stencil_reference(uint reference)
{
    SoftCommand cmd{};
    cmd.type                  = SoftCommandType::SET_STENCIL_REFERENCE;
    cmd.set_stencil_reference = {reference};
    commands.push_back(cmd);
}

void SoftCommandBuffer::set_immediates(uint offset, uint size, const void* data)
{
    if (!data || size == 0) return;
    SoftCommand cmd{};
    cmd.type                      = SoftCommandType::SET_IMMEDIATES;
    cmd.set_immediates.offset     = offset;
    cmd.set_immediates.data_begin = static_cast<uint>(immediates_pool.size());
    cmd.set_immediates.data_size  = size;
    const auto bytes              = static_cast<const ubyte*>(data);
    immediates_pool.insert(immediates_pool.end(), bytes, bytes + size);
    commands.push_back(cmd);
}

void SoftCommandBuffer::set_vertex_buffer(uint slot, GPUBufferHandle buffer, GPUSize64 offset, GPUSize64 size)
{
    SoftCommand cmd{};
    cmd.type              = SoftCommandType::SET_VERTEX_BUFFER;
    cmd.set_vertex_buffer = {slot, buffer, offset, size};
    commands.push_back(cmd);
}

void SoftCommandBuffer::set_index_buffer(GPUBufferHandle buffer, GPUIndexFormat format, GPUSize64 offset, GPUSize64 size)
{
    SoftCommand cmd{};
    cmd.type             = SoftCommandType::SET_INDEX_BUFFER;
    cmd.set_index_buffer = {buffer, format, offset, size};
    commands.push_back(cmd);
}

void SoftCommandBuffer::draw(uint vertex_count, uint instance_count, uint first_vertex, uint first_instance)
{
    SoftCommand cmd{};
    cmd.type = SoftCommandType::DRAW;
    cmd.draw = {vertex_count, instance_count, first_vertex, first_instance};
    commands.push_back(cmd);
}

void SoftCommandBuffer::draw_indexed(uint index_count, uint instance_count, uint first_index, int32_t base_vertex, uint first_instance)
{
    SoftCommand cmd{};
    cmd.type         = SoftCommandType::DRAW_INDEXED;
    cmd.draw_indexed = {index_count, instance_count, first_index, base_vertex, first_instance};
    commands.push_back(cmd);
}

void SoftCommandBuffer::draw_indirect(GPUBufferHandle indirect_buffer, GPUSize64 indirect_offset, GPUSize32 draw_count)
{
    SoftCommand cmd{};
    cmd.type          = SoftCommandType::DRAW_INDIRECT;
    cmd.draw_indirect = {indirect_buffer, indirect_offset, draw_count};
    commands.push_back(cmd);
}

void SoftCommandBuffer::draw_indexed_indirect(GPUBufferHandle indirect_buffer, GPUSize64 indirect_offset, GPUSize32 draw_count)
{
    SoftCommand cmd{};
    cmd.type          = SoftCommandType::DRAW_INDEXED_INDIRECT;
    cmd.draw_indirect = {indirect_buffer, indirect_offset, draw_count};
    commands.push_back(cmd);
}

void SoftCommandBuffer::draw_mesh_tasks(GPUSize32, GPUSize32, GPUSize32)
{
    get_logger()->error("SoftGPU: draw_mesh_tasks is not supported on SoftGPU");
}

void SoftCommandBuffer::draw_mesh_tasks_indirect(GPUBufferHandle, GPUSize64)
{
    get_logger()->error("SoftGPU: draw_mesh_tasks_indirect is not supported on SoftGPU");
}

void SoftCommandBuffer::dispatch_workgroups(uint x, uint y, uint z)
{
    SoftCommand cmd{};
    cmd.type                = SoftCommandType::DISPATCH_WORKGROUPS;
    cmd.dispatch_workgroups = {x, y, z};
    commands.push_back(cmd);
}

void SoftCommandBuffer::dispatch_workgroups_indirect(GPUBufferHandle indirect_buffer, GPUSize64 indirect_offset)
{
    SoftCommand cmd{};
    cmd.type                         = SoftCommandType::DISPATCH_WORKGROUPS_INDIRECT;
    cmd.dispatch_workgroups_indirect = {indirect_buffer, indirect_offset};
    commands.push_back(cmd);
}

void SoftCommandBuffer::copy_buffer_to_buffer(GPUBufferHandle src, GPUSize64 src_off, GPUBufferHandle dst, GPUSize64 dst_off, GPUSize64 size)
{
    SoftCommand cmd{};
    cmd.type                  = SoftCommandType::COPY_BUFFER_TO_BUFFER;
    cmd.copy_buffer_to_buffer = {src, src_off, dst, dst_off, size};
    commands.push_back(cmd);
}

void SoftCommandBuffer::copy_buffer_to_texture(const GPUTexelCopyBufferInfo& src, const GPUTexelCopyTextureInfo& dst, GPUExtent3D copy_size)
{
    SoftCommand cmd{};
    cmd.type               = SoftCommandType::COPY_BUFFER_TO_TEXTURE;
    cmd.copy_op.pool_index = static_cast<uint>(copy_buf_tex_pool.size());
    copy_buf_tex_pool.push_back(CopyBufTexData{src, dst, copy_size});
    commands.push_back(cmd);
}

void SoftCommandBuffer::copy_texture_to_buffer(const GPUTexelCopyTextureInfo& src, const GPUTexelCopyBufferInfo& dst, const GPUExtent3D& copy_size)
{
    SoftCommand cmd{};
    cmd.type               = SoftCommandType::COPY_TEXTURE_TO_BUFFER;
    cmd.copy_op.pool_index = static_cast<uint>(copy_tex_buf_pool.size());
    copy_tex_buf_pool.push_back(CopyTexBufData{src, dst, copy_size});
    commands.push_back(cmd);
}

void SoftCommandBuffer::copy_texture_to_texture(const GPUTexelCopyTextureInfo& src, const GPUTexelCopyTextureInfo& dst, const GPUExtent3D& copy_size)
{
    SoftCommand cmd{};
    cmd.type               = SoftCommandType::COPY_TEXTURE_TO_TEXTURE;
    cmd.copy_op.pool_index = static_cast<uint>(copy_tex_tex_pool.size());
    copy_tex_tex_pool.push_back(CopyTexTexData{src, dst, copy_size});
    commands.push_back(cmd);
}

void SoftCommandBuffer::clear_buffer(GPUBufferHandle buffer, GPUSize64 offset, GPUSize64 size)
{
    SoftCommand cmd{};
    cmd.type         = SoftCommandType::CLEAR_BUFFER;
    cmd.clear_buffer = {buffer, offset, size};
    commands.push_back(cmd);
}

void SoftCommandBuffer::clear_texture(GPUTextureHandle texture, const GPUTextureSubresourceRange& range)
{
    SoftCommand cmd{};
    cmd.type          = SoftCommandType::CLEAR_TEXTURE;
    cmd.clear_texture = {texture, range};
    commands.push_back(cmd);
}

void SoftCommandBuffer::build_blases(GPUBufferHandle, GPUBlasBuildEntries entries)
{
    SoftCommand cmd{};
    cmd.type                 = SoftCommandType::BUILD_BLASES;
    cmd.build_as.entry_begin = static_cast<uint>(blas_pool.size());
    cmd.build_as.entry_count = static_cast<uint>(entries.size());
    for (const auto& e : entries) {
        StoredBlasEntry s;
        s.blas = e.blas;
        if (e.geometries.type == GPUBlasType::TRIANGLE) {
            s.triangles.assign(e.geometries.triangles.begin(), e.geometries.triangles.end());
        }
        blas_pool.push_back(std::move(s));
    }
    commands.push_back(cmd);
}

void SoftCommandBuffer::build_tlases(GPUBufferHandle, GPUTlasBuildEntries entries)
{
    SoftCommand cmd{};
    cmd.type                 = SoftCommandType::BUILD_TLASES;
    cmd.build_as.entry_begin = static_cast<uint>(tlas_pool.size());
    cmd.build_as.entry_count = static_cast<uint>(entries.size());
    for (const auto& e : entries) {
        StoredTlasEntry s;
        s.tlas = e.tlas;
        s.instances.assign(e.instances.begin(), e.instances.end());
        tlas_pool.push_back(std::move(s));
    }
    commands.push_back(cmd);
}

void SoftCommandBuffer::execute_commands(SoftDevice& device)
{
    ExecutionContext ctx;
    ctx.param_arena = &param_arena;

    for (const auto& cmd : commands) {
        switch (cmd.type) {
            case SoftCommandType::BEGIN_RENDER_PASS:
            {
                ctx.color_attachment = nullptr;
                ctx.color_layer      = 0;
                ctx.color_attachments.clear();
                ctx.color_layers.clear();
                ctx.depth_stencil_attachment = nullptr;
                ctx.depth_layer              = 0;
                ctx.vertex_buffers.clear();
                ctx.index_buffer = {};

                const uint begin = cmd.begin_render_pass.color_begin;
                const uint end   = begin + cmd.begin_render_pass.color_count;
                for (uint i = begin; i < end; ++i) {
                    const auto& ca = rp_color_pool[i];
                    if (!ca.view.valid()) {
                        ctx.color_attachments.push_back(nullptr);
                        ctx.color_layers.push_back(0);
                        continue;
                    }
                    auto view = device.texture_views.find(ca.view.to_slotmap_handle<SoftTextureView>());
                    if (!view) {
                        ctx.color_attachments.push_back(nullptr);
                        ctx.color_layers.push_back(0);
                        continue;
                    }
                    auto tex = device.textures.find(view->texture.to_slotmap_handle<SoftTexture>());
                    if (!tex) {
                        ctx.color_attachments.push_back(nullptr);
                        ctx.color_layers.push_back(0);
                        continue;
                    }

                    if (ca.load_op == GPULoadOp::CLEAR) {
                        tex->clear_color(ca.clear_value, view->base_mip_level, view->base_array_layer);
                    }
                    ctx.color_attachments.push_back(tex);
                    ctx.color_layers.push_back(view->base_array_layer);
                    if (!ctx.color_attachment) {
                        ctx.color_attachment = tex;
                        ctx.color_layer      = view->base_array_layer;
                    }
                }

                const auto& ds = rp_ds_pool[cmd.begin_render_pass.ds_index];
                if (ds.view.valid()) {
                    if (auto view = device.texture_views.find(ds.view.to_slotmap_handle<SoftTextureView>())) {
                        if (auto tex = device.textures.find(view->texture.to_slotmap_handle<SoftTexture>())) {
                            bool clear_d = (ds.depth_load_op == GPULoadOp::CLEAR);
                            bool clear_s = (ds.stencil_load_op == GPULoadOp::CLEAR);
                            if (clear_d || clear_s) {
                                tex->clear_depth_stencil(ds.depth_clear_value,
                                    ds.stencil_clear_value,
                                    clear_d, clear_s,
                                    static_cast<int>(view->base_array_layer));
                            }
                            ctx.depth_stencil_attachment = tex;
                            ctx.depth_layer              = view->base_array_layer;
                        }
                    }
                }
                break;
            }
            case SoftCommandType::END_RENDER_PASS:
            {
                ctx.color_attachment = nullptr;
                ctx.color_layer      = 0;
                ctx.color_attachments.clear();
                ctx.color_layers.clear();
                ctx.depth_stencil_attachment = nullptr;
                ctx.depth_layer              = 0;
                break;
            }
            case SoftCommandType::SET_VIEWPORT:
            {
                const auto& vp = cmd.set_viewport;
                ctx.viewport   = SoftViewport{vp.x, vp.y, vp.w, vp.h, vp.min_d, vp.max_d};
                break;
            }
            case SoftCommandType::SET_SCISSOR:
            {
                const auto& sc = cmd.set_scissor;
                ctx.scissor    = SoftScissor{sc.x, sc.y, sc.w, sc.h};
                break;
            }
            case SoftCommandType::SET_RENDER_PIPELINE:
            {
                ctx.render_pipeline = device.render_pipelines.find(cmd.set_render_pipeline.pipeline.to_slotmap_handle<SoftRenderPipeline>());
                break;
            }
            case SoftCommandType::SET_COMPUTE_PIPELINE:
            {
                ctx.compute_pipeline = device.compute_pipelines.find(cmd.set_compute_pipeline.pipeline.to_slotmap_handle<SoftComputePipeline>());
                break;
            }
            case SoftCommandType::SET_RAYTRACING_PIPELINE:
                break;
            case SoftCommandType::SET_BIND_GROUP:
            {
                Span<uint> offsets{};
                if (cmd.set_bind_group.offsets_count > 0) {
                    offsets = Span<uint>(dynamic_offsets_pool.data() + cmd.set_bind_group.offsets_begin, cmd.set_bind_group.offsets_count);
                }
                ctx.bind_groups[cmd.set_bind_group.index] = SoftBoundBindGroup{cmd.set_bind_group.bind_group, offsets};
                break;
            }
            case SoftCommandType::SET_RESOURCE_TABLE:
            {
                ctx.resource_tables[cmd.set_resource_table.index] = cmd.set_resource_table.table;
                break;
            }
            case SoftCommandType::SET_STENCIL_REFERENCE:
            {
                ctx.stencil_reference = cmd.set_stencil_reference.reference;
                break;
            }
            case SoftCommandType::SET_IMMEDIATES:
            {
                const uint needed = cmd.set_immediates.offset + cmd.set_immediates.data_size;
                if (needed > ctx.immediates_data.size()) {
                    ctx.immediates_data.resize(needed);
                }
                std::memcpy(ctx.immediates_data.data() + cmd.set_immediates.offset,
                    immediates_pool.data() + cmd.set_immediates.data_begin,
                    cmd.set_immediates.data_size);
                break;
            }
            case SoftCommandType::SET_VERTEX_BUFFER:
            {
                const auto& vb              = cmd.set_vertex_buffer;
                ctx.vertex_buffers[vb.slot] = SoftBoundVertexBuffer{vb.buffer, vb.offset, vb.size};
                break;
            }
            case SoftCommandType::SET_INDEX_BUFFER:
            {
                const auto& ib   = cmd.set_index_buffer;
                ctx.index_buffer = SoftBoundIndexBuffer{ib.buffer, ib.format, ib.offset, ib.size};
                break;
            }
            case SoftCommandType::DRAW:
            {
                const auto& d = cmd.draw;
                execute_draw(device, ctx, d.vertex_count, d.instance_count, d.first_vertex, d.first_instance);
                break;
            }
            case SoftCommandType::DRAW_INDEXED:
            {
                const auto& d = cmd.draw_indexed;
                execute_draw_indexed(device, ctx, d.index_count, d.instance_count, d.first_index, d.base_vertex, d.first_instance);
                break;
            }
            case SoftCommandType::DRAW_INDIRECT:
            {
                const auto& di  = cmd.draw_indirect;
                auto        buf = device.buffers.find(di.indirect_buffer.to_slotmap_handle<SoftBuffer>());
                if (!buf) break;
                for (GPUSize32 i = 0; i < di.draw_count; ++i) {
                    GPUSize64 offset = di.indirect_offset + i * sizeof(GPUDrawIndirectCommand);
                    if (offset + sizeof(GPUDrawIndirectCommand) > buf->data.size()) break;
                    const auto draw_cmd = reinterpret_cast<const GPUDrawIndirectCommand*>(buf->data.data() + offset);
                    execute_draw(device, ctx, draw_cmd->vertex_count, draw_cmd->instance_count, draw_cmd->first_vertex, draw_cmd->first_instance);
                }
                break;
            }
            case SoftCommandType::DRAW_INDEXED_INDIRECT:
            {
                const auto& di  = cmd.draw_indirect;
                auto        buf = device.buffers.find(di.indirect_buffer.to_slotmap_handle<SoftBuffer>());
                if (!buf) break;
                for (GPUSize32 i = 0; i < di.draw_count; ++i) {
                    GPUSize64 offset = di.indirect_offset + i * sizeof(GPUDrawIndexedIndirectCommand);
                    if (offset + sizeof(GPUDrawIndexedIndirectCommand) > buf->data.size()) break;
                    const auto draw_cmd = reinterpret_cast<const GPUDrawIndexedIndirectCommand*>(buf->data.data() + offset);
                    execute_draw_indexed(device, ctx, draw_cmd->index_count, draw_cmd->instance_count, draw_cmd->first_index, draw_cmd->base_vertex, draw_cmd->first_instance);
                }
                break;
            }
            case SoftCommandType::DISPATCH_WORKGROUPS:
            {
                const auto& dw = cmd.dispatch_workgroups;
                execute_dispatch_workgroups(device, ctx, dw.x, dw.y, dw.z);
                break;
            }
            case SoftCommandType::DISPATCH_WORKGROUPS_INDIRECT:
            {
                const auto& dwi = cmd.dispatch_workgroups_indirect;
                auto        b   = device.buffers.find(dwi.indirect_buffer.to_slotmap_handle<SoftBuffer>());
                if (b && dwi.indirect_offset + 12 <= b->data.size()) {
                    const auto args = reinterpret_cast<const uint*>(b->data.data() + dwi.indirect_offset);
                    execute_dispatch_workgroups(device, ctx, args[0], args[1], args[2]);
                }
                break;
            }
            case SoftCommandType::COPY_BUFFER_TO_BUFFER:
            {
                const auto& c = cmd.copy_buffer_to_buffer;
                auto        s = device.buffers.find(c.src.to_slotmap_handle<SoftBuffer>());
                auto        d = device.buffers.find(c.dst.to_slotmap_handle<SoftBuffer>());
                if (s && d && c.size > 0) {
                    if (c.src_off + c.size <= s->data.size() && c.dst_off + c.size <= d->data.size()) {
                        std::memcpy(d->data.data() + c.dst_off, s->data.data() + c.src_off, static_cast<usize>(c.size));
                    }
                }
                break;
            }
            case SoftCommandType::COPY_BUFFER_TO_TEXTURE:
            {
                const auto& op        = copy_buf_tex_pool[cmd.copy_op.pool_index];
                const auto& src       = op.src;
                const auto& dst       = op.dst;
                const auto& copy_size = op.copy_size;
                auto        s         = device.buffers.find(src.buffer.to_slotmap_handle<SoftBuffer>());
                auto        d         = device.textures.find(dst.texture.to_slotmap_handle<SoftTexture>());
                if (s && d) {
                    usize        bpp             = d->pixel_bytes();
                    const ubyte* src_bytes       = s->data.data() + src.offset;
                    usize        unaligned_pitch = copy_size.width * bpp;
                    usize        aligned_pitch   = (unaligned_pitch + 255) & ~255;
                    usize        src_row_pitch   = src.bytes_per_row;
                    if (src_row_pitch == 0) {
                        if (src.offset + aligned_pitch * copy_size.height <= s->data.size()) {
                            src_row_pitch = aligned_pitch;
                        } else {
                            src_row_pitch = unaligned_pitch;
                        }
                    }

                    for (uint layer = 0; layer < copy_size.depth; ++layer) {
                        uint dst_layer = dst.origin.z + layer;
                        for (uint y = 0; y < copy_size.height; ++y) {
                            uint         dst_y   = dst.origin.y + y;
                            const ubyte* src_row = src_bytes + layer * (src_row_pitch * copy_size.height) + y * src_row_pitch;
                            ubyte*       dst_row = d->get_texel_ptr(dst.origin.x, dst_y, 0, dst.mip_level, dst_layer);
                            if (dst_row && copy_size.width > 0) {
                                const auto& m         = d->get_mip(dst.mip_level);
                                uint        max_w     = (dst.origin.x < m.width) ? std::min(copy_size.width, m.width - dst.origin.x) : 0u;
                                usize       row_bytes = static_cast<usize>(max_w) * bpp;
                                if (row_bytes > 0) {
                                    std::memcpy(dst_row, src_row, row_bytes);
                                }
                            }
                        }
                    }
                }
                break;
            }
            case SoftCommandType::COPY_TEXTURE_TO_BUFFER:
            {
                const auto& op        = copy_tex_buf_pool[cmd.copy_op.pool_index];
                const auto& src       = op.src;
                const auto& dst       = op.dst;
                const auto& copy_size = op.copy_size;
                auto        s         = device.textures.find(src.texture.to_slotmap_handle<SoftTexture>());
                auto        d         = device.buffers.find(dst.buffer.to_slotmap_handle<SoftBuffer>());
                if (s && d) {
                    usize  bpp             = s->pixel_bytes();
                    ubyte* dst_bytes       = d->data.data() + dst.offset;
                    usize  unaligned_pitch = copy_size.width * bpp;
                    usize  aligned_pitch   = (unaligned_pitch + 255) & ~255;
                    usize  dst_row_pitch   = dst.bytes_per_row;
                    if (dst_row_pitch == 0) {
                        if (dst.offset + aligned_pitch * copy_size.height <= d->data.size()) {
                            dst_row_pitch = aligned_pitch;
                        } else {
                            dst_row_pitch = unaligned_pitch;
                        }
                    }

                    const ubyte* dst_end = d->data.data() + d->data.size();
                    for (uint layer = 0; layer < copy_size.depth; ++layer) {
                        uint src_layer = src.origin.z + layer;
                        for (uint y = 0; y < copy_size.height; ++y) {
                            uint         src_y   = src.origin.y + y;
                            const ubyte* src_row = s->get_texel_ptr(src.origin.x, src_y, 0, src.mip_level, src_layer);
                            ubyte*       dst_row = dst_bytes + layer * (dst_row_pitch * copy_size.height) + y * dst_row_pitch;
                            if (src_row && dst_row < dst_end && copy_size.width > 0) {
                                const auto& m         = s->get_mip(src.mip_level);
                                uint        max_w     = (src.origin.x < m.width) ? std::min(copy_size.width, m.width - src.origin.x) : 0u;
                                usize       row_bytes = std::min(static_cast<usize>(max_w) * bpp, static_cast<usize>(dst_end - dst_row));
                                if (row_bytes > 0) {
                                    std::memcpy(dst_row, src_row, row_bytes);
                                }
                            }
                        }
                    }
                }
                break;
            }
            case SoftCommandType::COPY_TEXTURE_TO_TEXTURE:
            {
                const auto& op        = copy_tex_tex_pool[cmd.copy_op.pool_index];
                const auto& src       = op.src;
                const auto& dst       = op.dst;
                const auto& copy_size = op.copy_size;
                auto        s         = device.textures.find(src.texture.to_slotmap_handle<SoftTexture>());
                auto        d         = device.textures.find(dst.texture.to_slotmap_handle<SoftTexture>());
                if (s && d) {
                    usize bpp = s->pixel_bytes();
                    for (uint layer = 0; layer < copy_size.depth; ++layer) {
                        uint src_layer = src.origin.z + layer;
                        uint dst_layer = dst.origin.z + layer;
                        for (uint y = 0; y < copy_size.height; ++y) {
                            uint         src_y   = src.origin.y + y;
                            uint         dst_y   = dst.origin.y + y;
                            const ubyte* src_row = s->get_texel_ptr(src.origin.x, src_y, 0, src.mip_level, src_layer);
                            ubyte*       dst_row = d->get_texel_ptr(dst.origin.x, dst_y, 0, dst.mip_level, dst_layer);
                            if (src_row && dst_row && copy_size.width > 0) {
                                const auto& sm        = s->get_mip(src.mip_level);
                                const auto& dm        = d->get_mip(dst.mip_level);
                                uint        max_src_w = (src.origin.x < sm.width) ? (sm.width - src.origin.x) : 0u;
                                uint        max_dst_w = (dst.origin.x < dm.width) ? (dm.width - dst.origin.x) : 0u;
                                uint        max_w     = std::min({copy_size.width, max_src_w, max_dst_w});
                                if (max_w > 0) {
                                    std::memcpy(dst_row, src_row, static_cast<usize>(max_w) * bpp);
                                }
                            }
                        }
                    }
                }
                break;
            }
            case SoftCommandType::CLEAR_BUFFER:
            {
                const auto& cb = cmd.clear_buffer;
                auto        b  = device.buffers.find(cb.buffer.to_slotmap_handle<SoftBuffer>());
                if (b && cb.size > 0 && cb.offset + cb.size <= b->data.size()) {
                    std::memset(b->data.data() + cb.offset, 0, static_cast<usize>(cb.size));
                }
                break;
            }
            case SoftCommandType::CLEAR_TEXTURE:
            {
                const auto& ct = cmd.clear_texture;
                auto        t  = device.textures.find(ct.texture.to_slotmap_handle<SoftTexture>());
                if (t) {
                    for (uint m = 0; m < ct.range.mip_level_count; ++m) {
                        for (uint l = 0; l < ct.range.array_layers; ++l) {
                            t->clear_color(GPUColor{0, 0, 0, 0}, ct.range.base_mip_level + m, ct.range.base_array_layer + l);
                        }
                    }
                }
                break;
            }
            case SoftCommandType::BUILD_BLASES:
            {
                const uint begin = cmd.build_as.entry_begin;
                const uint end   = begin + cmd.build_as.entry_count;
                for (uint i = begin; i < end; ++i) {
                    const auto& entry = blas_pool[i];
                    if (auto blas = device.blases.find(entry.blas.to_slotmap_handle<SoftBlas>())) {
                        GPUBlasBuildEntry b_entry{};
                        b_entry.blas                 = entry.blas;
                        b_entry.geometries.type      = GPUBlasType::TRIANGLE;
                        b_entry.geometries.triangles = Span<GPUBlasTriangleGeometry>(entry.triangles.data(), entry.triangles.size());
                        blas->build(b_entry, device.buffers);
                    }
                }
                break;
            }
            case SoftCommandType::BUILD_TLASES:
            {
                const uint begin = cmd.build_as.entry_begin;
                const uint end   = begin + cmd.build_as.entry_count;
                for (uint i = begin; i < end; ++i) {
                    const auto& entry = tlas_pool[i];
                    if (auto tlas = device.tlases.find(entry.tlas.to_slotmap_handle<SoftTlas>())) {
                        GPUTlasBuildEntry t_entry{};
                        t_entry.tlas      = entry.tlas;
                        t_entry.instances = Span<GPUTlasInstance>(entry.instances.data(), entry.instances.size());
                        tlas->build(t_entry, device.blases);
                    }
                }
                break;
            }
        }
    }
}

void cmd::insert_debug_marker(GPUCommandEncoderHandle, CString)
{
}

void cmd::push_debug_group(GPUCommandEncoderHandle, CString)
{
}

void cmd::pop_debug_group(GPUCommandEncoderHandle)
{
}

void cmd::wait_fence(GPUCommandEncoderHandle, GPUFenceHandle fence, GPUBarrierSyncFlags)
{
    auto f = get_device()->fences.find(fence.to_slotmap_handle<SoftFence>());
    if (f) f->wait();
}

void cmd::signal_fence(GPUCommandEncoderHandle, GPUFenceHandle fence, GPUBarrierSyncFlags)
{
    auto f = get_device()->fences.find(fence.to_slotmap_handle<SoftFence>());
    if (f) f->signal();
}

void cmd::begin_render_pass(GPUCommandEncoderHandle cmdbuffer, const GPURenderPassDescriptor& descriptor)
{
    get_device()->command(cmdbuffer).begin_render_pass(descriptor);
}

void cmd::end_render_pass(GPUCommandEncoderHandle cmdbuffer)
{
    get_device()->command(cmdbuffer).end_render_pass();
}

void cmd::set_render_pipeline(GPUCommandEncoderHandle cmdbuffer, GPURenderPipelineHandle pipeline)
{
    get_device()->command(cmdbuffer).set_render_pipeline(pipeline);
}

void cmd::set_compute_pipeline(GPUCommandEncoderHandle cmdbuffer, GPUComputePipelineHandle pipeline)
{
    get_device()->command(cmdbuffer).set_compute_pipeline(pipeline);
}

void cmd::set_raytracing_pipeline(GPUCommandEncoderHandle cmdbuffer, GPURayTracingPipelineHandle pipeline)
{
    get_device()->command(cmdbuffer).set_raytracing_pipeline(pipeline);
}

void cmd::set_bind_group(GPUCommandEncoderHandle cmdbuffer, GPUIndex32 index, GPUBindGroupHandle bind_group, GPUBufferDynamicOffsets offsets)
{
    get_device()->command(cmdbuffer).set_bind_group(index, bind_group, offsets);
}

void cmd::set_resource_table(GPUCommandEncoderHandle cmdbuffer, GPUIndex32 index, GPUResourceTableHandle table)
{
    get_device()->command(cmdbuffer).set_resource_table(index, table);
}

void cmd::set_immediates(GPUCommandEncoderHandle cmdbuffer, uint offset, uint size, const void* data)
{
    get_device()->command(cmdbuffer).set_immediates(offset, size, data);
}

void cmd::set_index_buffer(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle buffer, GPUIndexFormat format, GPUSize64 offset, GPUSize64 size)
{
    get_device()->command(cmdbuffer).set_index_buffer(buffer, format, offset, size);
}

void cmd::set_vertex_buffer(GPUCommandEncoderHandle cmdbuffer, GPUIndex32 slot, GPUBufferHandle buffer, GPUSize64 offset, GPUSize64 size)
{
    get_device()->command(cmdbuffer).set_vertex_buffer(slot, buffer, offset, size);
}

void cmd::draw(GPUCommandEncoderHandle cmdbuffer, GPUSize32 vertex_count, GPUSize32 instance_count, GPUSize32 first_vertex, GPUSize32 first_instance)
{
    get_device()->command(cmdbuffer).draw(vertex_count, instance_count, first_vertex, first_instance);
}

void cmd::draw_indexed(GPUCommandEncoderHandle cmdbuffer, GPUSize32 index_count, GPUSize32 instance_count, GPUSize32 first_index, GPUSignedOffset32 base_vertex, GPUSize32 first_instance)
{
    get_device()->command(cmdbuffer).draw_indexed(index_count, instance_count, first_index, base_vertex, first_instance);
}

void cmd::draw_indirect(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle indirect_buffer, GPUSize64 indirect_offset, GPUSize32 draw_count)
{
    get_device()->command(cmdbuffer).draw_indirect(indirect_buffer, indirect_offset, draw_count);
}

void cmd::draw_indexed_indirect(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle indirect_buffer, GPUSize64 indirect_offset, GPUSize32 draw_count)
{
    get_device()->command(cmdbuffer).draw_indexed_indirect(indirect_buffer, indirect_offset, draw_count);
}

void cmd::draw_mesh_tasks(GPUCommandEncoderHandle cmdbuffer, GPUSize32 group_count_x, GPUSize32 group_count_y, GPUSize32 group_count_z)
{
    get_device()->command(cmdbuffer).draw_mesh_tasks(group_count_x, group_count_y, group_count_z);
}

void cmd::draw_mesh_tasks_indirect(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle indirect_buffer, GPUSize64 indirect_offset)
{
    get_device()->command(cmdbuffer).draw_mesh_tasks_indirect(indirect_buffer, indirect_offset);
}

void cmd::dispatch_workgroups(GPUCommandEncoderHandle cmdbuffer, GPUSize32 x, GPUSize32 y, GPUSize32 z)
{
    get_device()->command(cmdbuffer).dispatch_workgroups(x, y, z);
}

void cmd::dispatch_workgroups_indirect(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle indirect_buffer, GPUSize64 indirect_offset)
{
    get_device()->command(cmdbuffer).dispatch_workgroups_indirect(indirect_buffer, indirect_offset);
}

void cmd::trace_rays(GPUCommandEncoderHandle, const GPUTraceRaysDescriptor&)
{
    get_logger()->error("SoftGPU: trace_rays (ray tracing pipelines) is not supported on SoftGPU");
}

void cmd::copy_buffer_to_buffer(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle source, GPUSize64 source_offset, GPUBufferHandle destination, GPUSize64 destination_offset, GPUSize64 size)
{
    get_device()->command(cmdbuffer).copy_buffer_to_buffer(source, source_offset, destination, destination_offset, size);
}

void cmd::copy_buffer_to_texture(GPUCommandEncoderHandle cmdbuffer, const GPUTexelCopyBufferInfo& source, const GPUTexelCopyTextureInfo& destination, GPUExtent3D copy_size)
{
    get_device()->command(cmdbuffer).copy_buffer_to_texture(source, destination, copy_size);
}

void cmd::copy_texture_to_buffer(GPUCommandEncoderHandle cmdbuffer, const GPUTexelCopyTextureInfo& source, const GPUTexelCopyBufferInfo& destination, const GPUExtent3D& copy_size)
{
    get_device()->command(cmdbuffer).copy_texture_to_buffer(source, destination, copy_size);
}

void cmd::copy_texture_to_texture(GPUCommandEncoderHandle cmdbuffer, const GPUTexelCopyTextureInfo& source, const GPUTexelCopyTextureInfo& destination, const GPUExtent3D& copy_size)
{
    get_device()->command(cmdbuffer).copy_texture_to_texture(source, destination, copy_size);
}

void cmd::clear_buffer(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle buffer, GPUSize64 offset, GPUSize64 size)
{
    get_device()->command(cmdbuffer).clear_buffer(buffer, offset, size);
}

void cmd::clear_texture(GPUCommandEncoderHandle cmdbuffer, GPUTextureHandle texture, const GPUTextureSubresourceRange& range)
{
    get_device()->command(cmdbuffer).clear_texture(texture, range);
}

void cmd::set_viewport(GPUCommandEncoderHandle cmdbuffer, float x, float y, float w, float h, float min_depth, float max_depth)
{
    get_device()->command(cmdbuffer).set_viewport(x, y, w, h, min_depth, max_depth);
}

void cmd::set_scissor_rect(GPUCommandEncoderHandle cmdbuffer, GPUIntegerCoordinate x, GPUIntegerCoordinate y, GPUIntegerCoordinate w, GPUIntegerCoordinate h)
{
    get_device()->command(cmdbuffer).set_scissor(x, y, w, h);
}

void cmd::set_blend_constant(GPUCommandEncoderHandle, GPUColor)
{
}

void cmd::set_stencil_reference(GPUCommandEncoderHandle cmdbuffer, GPUStencilValue reference)
{
    get_device()->command(cmdbuffer).set_stencil_reference(reference);
}

void cmd::begin_occlusion_query(GPUCommandEncoderHandle, GPUSize32)
{
}

void cmd::end_occlusion_query(GPUCommandEncoderHandle)
{
}

void cmd::write_timestamp(GPUCommandEncoderHandle, GPUQuerySetHandle, GPUSize32)
{
}

void cmd::write_blas_properties(GPUCommandEncoderHandle, GPUQuerySetHandle, GPUSize32, GPUBlasHandle)
{
}

void cmd::resolve_query_set(GPUCommandEncoderHandle, GPUQuerySetHandle, GPUSize32, GPUSize32, GPUBufferHandle, GPUSize64)
{
}

void cmd::memory_barrier(GPUCommandEncoderHandle, GPUMemoryBarriers)
{
}

void cmd::buffer_barrier(GPUCommandEncoderHandle, GPUBufferBarriers)
{
}

void cmd::texture_barrier(GPUCommandEncoderHandle, GPUTextureBarriers)
{
}

void cmd::build_tlases(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle scratch_buffer, GPUTlasBuildEntries entries)
{
    get_device()->command(cmdbuffer).build_tlases(scratch_buffer, entries);
}

void cmd::build_blases(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle scratch_buffer, GPUBlasBuildEntries entries)
{
    get_device()->command(cmdbuffer).build_blases(scratch_buffer, entries);
}

void cmd::copy_blas(GPUCommandEncoderHandle, GPUBlasHandle, GPUBlasHandle)
{
}
