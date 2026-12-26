#pragma once

#ifndef LYRA_MODULES_GRAPHICS_SOFTGPU_SOFTCOMMANDBUFFER_H
#define LYRA_MODULES_GRAPHICS_SOFTGPU_SOFTCOMMANDBUFFER_H

#include "SoftCommon.h"
#include "SoftDevice.h"
#include "SoftRasterizer.h"
#include "SoftRaytracing.h"

using namespace lyra;

namespace lyra::softgpu
{
    struct SoftBoundVertexBuffer
    {
        GPUBufferHandle buffer;
        GPUSize64       offset = 0;
        GPUSize64       size   = 0;
    };

    struct SoftBoundIndexBuffer
    {
        GPUBufferHandle buffer;
        GPUIndexFormat  format = GPUIndexFormat::UINT32;
        GPUSize64       offset = 0;
        GPUSize64       size   = 0;
    };

    struct SoftBoundBindGroup
    {
        GPUBindGroupHandle handle;
        Span<uint>         dynamic_offsets;
    };

    struct HostParamArena
    {
        static constexpr usize kUniformBytesSize = 4096;
        static constexpr usize kPbBytesSize      = 2048;
        static constexpr usize kMaxSets          = 8;
        static constexpr usize kMaxRwTextures    = 16;

        alignas(16) Array<ubyte, kUniformBytesSize> uniform_bytes{};
        alignas(16) Array<Array<ubyte, kPbBytesSize>, kMaxSets> pb_bytes{};
        Array<Vector<ubyte>, kMaxSets>                  pb_overflow_bytes{};
        Vector<SoftHostTextureWrapper>                  host_textures{};
        Array<SoftHostRWTextureWrapper, kMaxRwTextures> host_rw_textures{};
        uint                                            host_tex_count    = 0;
        uint                                            host_rw_tex_count = 0;
        bool                                            has_samplers      = false;
    };

    struct ExecutionContext
    {
        SoftViewport         viewport{};
        SoftScissor          scissor{};
        SoftRenderPipeline*  render_pipeline  = nullptr;
        SoftComputePipeline* compute_pipeline = nullptr;

        HashMap<uint, SoftBoundBindGroup>     bind_groups;
        HashMap<uint, GPUResourceTableHandle> resource_tables;
        HashMap<uint, SoftBoundVertexBuffer>  vertex_buffers;
        SoftBoundIndexBuffer                  index_buffer;
        Vector<ubyte>                         immediates_data;
        uint                                  stencil_reference = 0;

        Vector<SoftTexture*> color_attachments;
        Vector<uint>         color_layers;
        SoftTexture*         color_attachment         = nullptr;
        uint                 color_layer              = 0;
        SoftTexture*         depth_stencil_attachment = nullptr;
        uint                 depth_layer              = 0;

        HostParamArena* param_arena = nullptr;
    };

    enum struct SoftCommandType : uint
    {
        BEGIN_RENDER_PASS,
        END_RENDER_PASS,
        SET_VIEWPORT,
        SET_SCISSOR,
        SET_RENDER_PIPELINE,
        SET_COMPUTE_PIPELINE,
        SET_RAYTRACING_PIPELINE,
        SET_BIND_GROUP,
        SET_RESOURCE_TABLE,
        SET_STENCIL_REFERENCE,
        SET_IMMEDIATES,
        SET_VERTEX_BUFFER,
        SET_INDEX_BUFFER,
        DRAW,
        DRAW_INDEXED,
        DRAW_INDIRECT,
        DRAW_INDEXED_INDIRECT,
        DISPATCH_WORKGROUPS,
        DISPATCH_WORKGROUPS_INDIRECT,
        COPY_BUFFER_TO_BUFFER,
        COPY_BUFFER_TO_TEXTURE,
        COPY_TEXTURE_TO_BUFFER,
        COPY_TEXTURE_TO_TEXTURE,
        CLEAR_BUFFER,
        CLEAR_TEXTURE,
        BUILD_BLASES,
        BUILD_TLASES,
    };

    struct SoftCommand
    {
        SoftCommandType type = SoftCommandType::END_RENDER_PASS;
        union
        {
            struct
            {
                uint color_begin;
                uint color_count;
                uint ds_index;
            } begin_render_pass;
            struct
            {
                float x, y, w, h, min_d, max_d;
            } set_viewport;
            struct
            {
                int32_t x, y, w, h;
            } set_scissor;
            struct
            {
                GPURenderPipelineHandle pipeline;
            } set_render_pipeline;
            struct
            {
                GPUComputePipelineHandle pipeline;
            } set_compute_pipeline;
            struct
            {
                GPURayTracingPipelineHandle pipeline;
            } set_raytracing_pipeline;
            struct
            {
                uint               index;
                GPUBindGroupHandle bind_group;
                uint               offsets_begin;
                uint               offsets_count;
            } set_bind_group;
            struct
            {
                uint                   index;
                GPUResourceTableHandle table;
            } set_resource_table;
            struct
            {
                uint reference;
            } set_stencil_reference;
            struct
            {
                uint offset;
                uint data_begin;
                uint data_size;
            } set_immediates;
            struct
            {
                uint            slot;
                GPUBufferHandle buffer;
                GPUSize64       offset;
                GPUSize64       size;
            } set_vertex_buffer;
            struct
            {
                GPUBufferHandle buffer;
                GPUIndexFormat  format;
                GPUSize64       offset;
                GPUSize64       size;
            } set_index_buffer;
            struct
            {
                uint vertex_count;
                uint instance_count;
                uint first_vertex;
                uint first_instance;
            } draw;
            struct
            {
                uint    index_count;
                uint    instance_count;
                uint    first_index;
                int32_t base_vertex;
                uint    first_instance;
            } draw_indexed;
            struct
            {
                GPUBufferHandle indirect_buffer;
                GPUSize64       indirect_offset;
                GPUSize32       draw_count;
            } draw_indirect;
            struct
            {
                uint x, y, z;
            } dispatch_workgroups;
            struct
            {
                GPUBufferHandle indirect_buffer;
                GPUSize64       indirect_offset;
            } dispatch_workgroups_indirect;
            struct
            {
                GPUBufferHandle src;
                GPUSize64       src_off;
                GPUBufferHandle dst;
                GPUSize64       dst_off;
                GPUSize64       size;
            } copy_buffer_to_buffer;
            struct
            {
                uint pool_index;
            } copy_op;
            struct
            {
                GPUBufferHandle buffer;
                GPUSize64       offset;
                GPUSize64       size;
            } clear_buffer;
            struct
            {
                GPUTextureHandle           texture;
                GPUTextureSubresourceRange range;
            } clear_texture;
            struct
            {
                uint entry_begin;
                uint entry_count;
            } build_as;
        };
    };

    struct SoftCommandBuffer
    {
    public:
        SoftCommandBuffer() = default;

        void reset();

        // recording API
        void begin_render_pass(const GPURenderPassDescriptor& desc);
        void end_render_pass();

        void set_viewport(float x, float y, float w, float h, float min_d, float max_d);
        void set_scissor(int x, int y, int w, int h);

        void set_render_pipeline(GPURenderPipelineHandle pipeline);
        void set_compute_pipeline(GPUComputePipelineHandle pipeline);
        void set_raytracing_pipeline(GPURayTracingPipelineHandle pipeline);

        void set_bind_group(uint index, GPUBindGroupHandle bind_group, Span<uint> dynamic_offsets = {});
        void set_resource_table(uint index, GPUResourceTableHandle table);
        void set_stencil_reference(uint reference);
        void set_immediates(uint offset, uint size, const void* data);
        void set_vertex_buffer(uint slot, GPUBufferHandle buffer, GPUSize64 offset, GPUSize64 size);
        void set_index_buffer(GPUBufferHandle buffer, GPUIndexFormat format, GPUSize64 offset, GPUSize64 size);

        void draw(uint vertex_count, uint instance_count, uint first_vertex, uint first_instance);
        void draw_indexed(uint index_count, uint instance_count, uint first_index, int base_vertex, uint first_instance);
        void draw_indirect(GPUBufferHandle indirect_buffer, GPUSize64 indirect_offset, GPUSize32 draw_count);
        void draw_indexed_indirect(GPUBufferHandle indirect_buffer, GPUSize64 indirect_offset, GPUSize32 draw_count);
        void draw_mesh_tasks(GPUSize32 group_count_x, GPUSize32 group_count_y, GPUSize32 group_count_z);
        void draw_mesh_tasks_indirect(GPUBufferHandle indirect_buffer, GPUSize64 indirect_offset);

        void dispatch_workgroups(uint x, uint y, uint z);
        void dispatch_workgroups_indirect(GPUBufferHandle indirect_buffer, GPUSize64 indirect_offset);

        void copy_buffer_to_buffer(GPUBufferHandle src, GPUSize64 src_off, GPUBufferHandle dst, GPUSize64 dst_off, GPUSize64 size);
        void copy_buffer_to_texture(const GPUTexelCopyBufferInfo& src, const GPUTexelCopyTextureInfo& dst, GPUExtent3D copy_size);
        void copy_texture_to_buffer(const GPUTexelCopyTextureInfo& src, const GPUTexelCopyBufferInfo& dst, const GPUExtent3D& copy_size);
        void copy_texture_to_texture(const GPUTexelCopyTextureInfo& src, const GPUTexelCopyTextureInfo& dst, const GPUExtent3D& copy_size);

        void clear_buffer(GPUBufferHandle buffer, GPUSize64 offset, GPUSize64 size);
        void clear_texture(GPUTextureHandle texture, const GPUTextureSubresourceRange& range);

        void build_blases(GPUBufferHandle scratch, GPUBlasBuildEntries entries);
        void build_tlases(GPUBufferHandle scratch, GPUTlasBuildEntries entries);

        void execute_commands(SoftDevice& device);

    private:
        struct CopyBufTexData
        {
            GPUTexelCopyBufferInfo  src;
            GPUTexelCopyTextureInfo dst;
            GPUExtent3D             copy_size;
        };

        struct CopyTexBufData
        {
            GPUTexelCopyTextureInfo src;
            GPUTexelCopyBufferInfo  dst;
            GPUExtent3D             copy_size;
        };

        struct CopyTexTexData
        {
            GPUTexelCopyTextureInfo src;
            GPUTexelCopyTextureInfo dst;
            GPUExtent3D             copy_size;
        };

        struct StoredBlasEntry
        {
            GPUBlasHandle                   blas;
            Vector<GPUBlasTriangleGeometry> triangles;
        };

        struct StoredTlasEntry
        {
            GPUTlasHandle           tlas;
            Vector<GPUTlasInstance> instances;
        };

        Vector<SoftCommand>                         commands;
        Vector<GPURenderPassColorAttachment>        rp_color_pool;
        Vector<GPURenderPassDepthStencilAttachment> rp_ds_pool;
        Vector<uint>                                dynamic_offsets_pool;
        Vector<ubyte>                               immediates_pool;
        Vector<CopyBufTexData>                      copy_buf_tex_pool;
        Vector<CopyTexBufData>                      copy_tex_buf_pool;
        Vector<CopyTexTexData>                      copy_tex_tex_pool;
        Vector<StoredBlasEntry>                     blas_pool;
        Vector<StoredTlasEntry>                     tlas_pool;
        HostParamArena                              param_arena;
    };
} // namespace lyra::softgpu

namespace cmd
{
    using namespace lyra;

    void insert_debug_marker(GPUCommandEncoderHandle cmdbuffer, CString marker);
    void push_debug_group(GPUCommandEncoderHandle cmdbuffer, CString group);
    void pop_debug_group(GPUCommandEncoderHandle cmdbuffer);
    void wait_fence(GPUCommandEncoderHandle cmdbuffer, GPUFenceHandle fence, GPUBarrierSyncFlags sync);
    void signal_fence(GPUCommandEncoderHandle cmdbuffer, GPUFenceHandle fence, GPUBarrierSyncFlags sync);
    void begin_render_pass(GPUCommandEncoderHandle cmdbuffer, const GPURenderPassDescriptor& descriptor);
    void end_render_pass(GPUCommandEncoderHandle cmdbuffer);
    void set_render_pipeline(GPUCommandEncoderHandle cmdbuffer, GPURenderPipelineHandle pipeline);
    void set_compute_pipeline(GPUCommandEncoderHandle cmdbuffer, GPUComputePipelineHandle pipeline);
    void set_raytracing_pipeline(GPUCommandEncoderHandle cmdbuffer, GPURayTracingPipelineHandle pipeline);
    void set_bind_group(GPUCommandEncoderHandle cmdbuffer, GPUIndex32 index, GPUBindGroupHandle bind_group, GPUBufferDynamicOffsets offsets);
    void set_resource_table(GPUCommandEncoderHandle cmdbuffer, GPUIndex32 index, GPUResourceTableHandle table);
    void set_immediates(GPUCommandEncoderHandle cmdbuffer, uint offset, uint size, const void* data);
    void set_index_buffer(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle buffer, GPUIndexFormat format, GPUSize64 offset, GPUSize64 size);
    void set_vertex_buffer(GPUCommandEncoderHandle cmdbuffer, GPUIndex32 slot, GPUBufferHandle buffer, GPUSize64 offset, GPUSize64 size);
    void draw(GPUCommandEncoderHandle cmdbuffer, GPUSize32 vertex_count, GPUSize32 instance_count, GPUSize32 first_vertex, GPUSize32 first_instance);
    void draw_indexed(GPUCommandEncoderHandle cmdbuffer, GPUSize32 index_count, GPUSize32 instance_count, GPUSize32 first_index, GPUSignedOffset32 base_vertex, GPUSize32 first_instance);
    void draw_indirect(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle indirect_buffer, GPUSize64 indirect_offset, GPUSize32 draw_count);
    void draw_indexed_indirect(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle indirect_buffer, GPUSize64 indirect_offset, GPUSize32 draw_count);
    void draw_mesh_tasks(GPUCommandEncoderHandle cmdbuffer, GPUSize32 group_count_x, GPUSize32 group_count_y, GPUSize32 group_count_z);
    void draw_mesh_tasks_indirect(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle indirect_buffer, GPUSize64 indirect_offset);
    void dispatch_workgroups(GPUCommandEncoderHandle cmdbuffer, GPUSize32 x, GPUSize32 y, GPUSize32 z);
    void dispatch_workgroups_indirect(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle indirect_buffer, GPUSize64 indirect_offset);
    void trace_rays(GPUCommandEncoderHandle cmdbuffer, const GPUTraceRaysDescriptor& descriptor);
    void copy_buffer_to_buffer(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle source, GPUSize64 source_offset, GPUBufferHandle destination, GPUSize64 destination_offset, GPUSize64 size);
    void copy_buffer_to_texture(GPUCommandEncoderHandle cmdbuffer, const GPUTexelCopyBufferInfo& source, const GPUTexelCopyTextureInfo& destination, GPUExtent3D copy_size);
    void copy_texture_to_buffer(GPUCommandEncoderHandle cmdbuffer, const GPUTexelCopyTextureInfo& source, const GPUTexelCopyBufferInfo& destination, const GPUExtent3D& copy_size);
    void copy_texture_to_texture(GPUCommandEncoderHandle cmdbuffer, const GPUTexelCopyTextureInfo& source, const GPUTexelCopyTextureInfo& destination, const GPUExtent3D& copy_size);
    void clear_buffer(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle buffer, GPUSize64 offset, GPUSize64 size);
    void clear_texture(GPUCommandEncoderHandle cmdbuffer, GPUTextureHandle texture, const GPUTextureSubresourceRange& range);
    void set_viewport(GPUCommandEncoderHandle cmdbuffer, float x, float y, float w, float h, float min_depth, float max_depth);
    void set_scissor_rect(GPUCommandEncoderHandle cmdbuffer, GPUIntegerCoordinate x, GPUIntegerCoordinate y, GPUIntegerCoordinate w, GPUIntegerCoordinate h);
    void set_blend_constant(GPUCommandEncoderHandle cmdbuffer, GPUColor color);
    void set_stencil_reference(GPUCommandEncoderHandle cmdbuffer, GPUStencilValue reference);
    void begin_occlusion_query(GPUCommandEncoderHandle cmdbuffer, GPUSize32 query);
    void end_occlusion_query(GPUCommandEncoderHandle cmdbuffer);
    void write_timestamp(GPUCommandEncoderHandle cmdbuffer, GPUQuerySetHandle query_set, GPUSize32 query_index);
    void write_blas_properties(GPUCommandEncoderHandle cmdbuffer, GPUQuerySetHandle query_set, GPUSize32 query_index, GPUBlasHandle blas);
    void resolve_query_set(GPUCommandEncoderHandle cmdbuffer, GPUQuerySetHandle query_set, GPUSize32 first_query, GPUSize32 query_count, GPUBufferHandle destination, GPUSize64 destination_offset);
    void memory_barrier(GPUCommandEncoderHandle cmdbuffer, GPUMemoryBarriers barriers);
    void buffer_barrier(GPUCommandEncoderHandle cmdbuffer, GPUBufferBarriers barriers);
    void texture_barrier(GPUCommandEncoderHandle cmdbuffer, GPUTextureBarriers barriers);
    void build_tlases(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle scratch_buffer, GPUTlasBuildEntries entries);
    void build_blases(GPUCommandEncoderHandle cmdbuffer, GPUBufferHandle scratch_buffer, GPUBlasBuildEntries entries);
    void copy_blas(GPUCommandEncoderHandle cmdbuffer, GPUBlasHandle source, GPUBlasHandle destination);
} // namespace cmd

#endif // LYRA_MODULES_GRAPHICS_SOFTGPU_SOFTCOMMANDBUFFER_H
