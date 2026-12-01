#pragma once

#ifndef LYRA_ENGINE_GRAPHICS_RHIDESCS_H
#define LYRA_ENGINE_GRAPHICS_RHIDESCS_H

#include <Lyra/Windowing/WSIUtils.h>
#include <Lyra/Graphics/RHIEnums.h>
#include <Lyra/Graphics/RHIUtils.h>

namespace lyra
{
    struct GPUObjectDescriptorBase
    {
        CString label = "";
    };

    struct RHIDescriptor : public GPUObjectDescriptorBase
    {
        RHIFlags     flags = 0;
        RHIBackend   backend;
        StringView   custom_backend = {};
        WindowHandle window         = {};
    };

    struct GPUAdapterDescriptor : public GPUObjectDescriptorBase
    {
        GPUFeatureNames features = {};
    };

    struct GPUDeviceDescriptor : public GPUObjectDescriptorBase
    {
        GPUFeatureNames features = {};
    };

    struct GPUMemoryHint
    {
        uint slot = 0; // 0 = dedicated, >0 = alias slot

        constexpr GPUMemoryHint() noexcept = default;
        constexpr explicit GPUMemoryHint(uint slot) noexcept : slot(slot) {}

        constexpr bool is_aliased() const noexcept { return slot != 0; }
        constexpr bool is_dedicated() const noexcept { return slot == 0; }

        static constexpr GPUMemoryHint dedicated() noexcept
        {
            return GPUMemoryHint{0};
        }

        static constexpr GPUMemoryHint aliased(uint slot) noexcept
        {
            return GPUMemoryHint{slot};
        }

        constexpr bool operator==(const GPUMemoryHint&) const noexcept = default;
        constexpr bool operator!=(const GPUMemoryHint&) const noexcept = default;
    };

    static_assert(sizeof(GPUMemoryHint) == sizeof(uint), "GPUMemoryHint must be exactly 4 bytes");

    // NOTE: Non-WebGPU standard API
    // WebGPU does not need to directly operating with GPU surface,
    // it should directly work with <canvas> element in web context.
    // This API is inspired by wgpu.
    struct GPUSurfaceDescriptor : public GPUObjectDescriptorBase
    {
        WindowHandle window = {};

        GPUCompositeAlphaMode alpha_mode   = GPUCompositeAlphaMode::Opaque;
        GPUPresentMode        present_mode = GPUPresentMode::Fifo;
        GPUColorSpace         color_space  = GPUColorSpace::SRGB;
        uint                  frames       = 3;
    };

    struct GPUQueueDescriptor : public GPUObjectDescriptorBase
    {
        // nothing here for now
    };

    struct GPUBufferDescriptor : public GPUObjectDescriptorBase
    {
        GPUSize64           size               = 0;
        GPUBufferUsageFlags usage              = 0;
        bool                virtual_address    = false;
        bool                mapped_at_creation = false;
        GPUMemoryHint       memory_hint        = GPUMemoryHint::dedicated();

        friend bool operator==(const GPUBufferDescriptor& lhs, const GPUBufferDescriptor& rhs)
        {
            return lhs.size == rhs.size &&
                   lhs.usage.value == rhs.usage &&
                   lhs.virtual_address == rhs.virtual_address &&
                   lhs.memory_hint == rhs.memory_hint;
        }
    };

    struct GPUSamplerDescriptor : public GPUObjectDescriptorBase
    {
        GPUAddressMode      address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
        GPUAddressMode      address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
        GPUAddressMode      address_mode_w = GPUAddressMode::CLAMP_TO_EDGE;
        GPUFilterMode       mag_filter     = GPUFilterMode::NEAREST;
        GPUFilterMode       min_filter     = GPUFilterMode::NEAREST;
        GPUMipmapFilterMode mipmap_filter  = GPUMipmapFilterMode::NEAREST;
        float               lod_min_clamp  = 0.0f;
        float               lod_max_clamp  = 32.0f;
        GPUCompareFunction  compare        = GPUCompareFunction::GREATER;
        uint                max_anisotropy = 1u;
        bool                compare_enable = false;
    };

    struct GPUTextureDescriptor : public GPUObjectDescriptorBase
    {
        GPUExtent3D          size;
        GPUIntegerCoordinate mip_level_count = 1;
        GPUIntegerCoordinate array_layers    = 1;
        GPUSize32            sample_count    = 1;
        GPUTextureDimension  dimension       = GPUTextureDimension::x2D;
        GPUTextureFormat     format          = GPUTextureFormat::RGBA8UNORM;
        GPUTextureUsageFlags usage           = 0;
        GPUMemoryHint        memory_hint     = GPUMemoryHint::dedicated();

        friend bool operator==(const GPUTextureDescriptor& lhs, const GPUTextureDescriptor& rhs)
        {
            return lhs.size.width == rhs.size.width &&
                   lhs.size.height == rhs.size.height &&
                   lhs.size.depth == rhs.size.depth &&
                   lhs.mip_level_count == rhs.mip_level_count &&
                   lhs.array_layers == rhs.array_layers &&
                   lhs.sample_count == rhs.sample_count &&
                   lhs.dimension == rhs.dimension &&
                   lhs.format == rhs.format &&
                   lhs.usage.value == rhs.usage &&
                   lhs.memory_hint == rhs.memory_hint;
        }
    };

    struct GPUTextureViewDescriptor : public GPUObjectDescriptorBase
    {
        GPUTextureFormat        format;
        GPUTextureViewDimension dimension;
        GPUTextureUsageFlags    usage             = 0; // if specified as 0, use texture's usage
        GPUTextureAspectFlags   aspect            = GPUTextureAspect::ALL;
        GPUIntegerCoordinate    base_mip_level    = 0;
        GPUIntegerCoordinate    mip_level_count   = 1;
        GPUIntegerCoordinate    base_array_layer  = 0;
        GPUIntegerCoordinate    array_layer_count = 1;
    };

    struct GPUShaderModuleDescriptor : public GPUObjectDescriptorBase
    {
        uint8_t* data = nullptr;
        uint     size = 0;
    };

    struct GPUQuerySetDescriptor : public GPUObjectDescriptorBase
    {
        GPUQueryType type;
        GPUSize32    count;
    };

    // NOTE: Non-WebGPU standard API
    // WebGPU does not support raytracing.
    struct GPUBlasDescriptor : public GPUObjectDescriptorBase
    {
        GPUBVHFlags      flags       = 0;
        GPUBVHUpdateMode update_mode = GPUBVHUpdateMode::BUILD;
    };

    // NOTE: Non-WebGPU standard API
    // WebGPU does not support raytracing.
    struct GPUTlasDescriptor : public GPUObjectDescriptorBase
    {
        uint             max_instances = 0;
        GPUBVHFlags      flags         = 0;
        GPUBVHUpdateMode update_mode   = GPUBVHUpdateMode::BUILD;
    };

    // NOTE: Non-WebGPU standard API
    // WebGPU does not support heap based bind group allocation.
    // WebGPU uses implicit lifetime tracking for bind groups.
    struct GPUBindGroupHeapDescriptor : public GPUObjectDescriptorBase
    {
        uint page_size = 2048;
    };

    // NOTE: heap is Non-WebGPU standard API
    // WebGPU does not support heap based bind group allocation.
    // WebGPU uses implicit lifetime tracking for bind groups.
    struct GPUBindGroupDescriptor : public GPUObjectDescriptorBase
    {
        GPUBindGroupHeapHandle   heap;
        GPUBindGroupLayoutHandle layout;
        GPUBindGroupEntries      entries;
    };

    struct GPUBindGroupLayoutDescriptor : public GPUObjectDescriptorBase
    {
        GPUBindGroupLayoutEntries entries = {};
    };

    struct GPUPipelineLayoutDescriptor : public GPUObjectDescriptorBase
    {
        GPUBindGroupLayoutHandles bind_group_layouts;
        uint                      immediate_size = 0;
    };

    struct GPUPipelineDescriptorBase : public GPUObjectDescriptorBase
    {
        GPUPipelineLayoutHandle layout;
    };

    struct GPUComputePipelineDescriptor : public GPUPipelineDescriptorBase
    {
        GPUProgrammableStage compute;
    };

    struct GPURenderPipelineDescriptor : public GPUPipelineDescriptorBase
    {
        GPUVertexState       vertex        = {};
        GPUPrimitiveState    primitive     = {};
        GPUDepthStencilState depth_stencil = {};
        GPUMultisampleState  multisample   = {};
        GPUFragmentState     fragment      = {};
    };

    // NOTE: Non-WebGPU standard API (Experimental Mesh Shader Extension)
    // Matches wgpu::MeshPipelineDescriptor (W3C WebGPU Issue #3015)
    struct GPUMeshPipelineDescriptor : public GPUPipelineDescriptorBase
    {
        GPUTaskState         task          = {}; // Optional task (amplification) shader stage
        GPUMeshState         mesh          = {}; // Required mesh shader stage
        GPUPrimitiveState    primitive     = {};
        GPUDepthStencilState depth_stencil = {};
        GPUMultisampleState  multisample   = {};
        GPUFragmentState     fragment      = {};
    };

    struct GPURayTracingPipelineDescriptor : public GPUPipelineDescriptorBase
    {
        GPUProgrammableStage    raygen              = {};
        GPURayTracingMissStages miss                = {};
        GPURayTracingHitGroups  hit_groups          = {};
        uint                    max_recursion_depth = 5;
        uint                    max_payload_size    = 64;
        uint                    max_attribute_size  = 8;
    };

    struct GPUTraceRaysDescriptor
    {
        GPUShaderBindingTableRegion raygen   = {};
        GPUShaderBindingTableRegion miss     = {};
        GPUShaderBindingTableRegion hit      = {};
        GPUShaderBindingTableRegion callable = {};
        GPUSize32                   width    = 1;
        GPUSize32                   height   = 1;
        GPUSize32                   depth    = 1;
    };

    struct GPURenderPassLayout : public GPUObjectDescriptorBase
    {
        GPUTextureFormats color_formats;
        GPUTextureFormat  depth_stencil_format;
        GPUSize32         sample_count = 1;
    };

    struct GPURenderPassDescriptor : public GPUObjectDescriptorBase
    {
        GPURenderPassColorAttachments       color_attachments;
        GPURenderPassDepthStencilAttachment depth_stencil_attachment;
        GPUQuerySetHandle                   occlusion_query_set;
        GPUSize64                           max_draw_count = 50000000;
    };

    struct GPUCommandBufferDescriptor : public GPUObjectDescriptorBase
    {
        GPUQueueType queue = GPUQueueType::DEFAULT;
    };

    struct GPUCommandBundleDescriptor : public GPUObjectDescriptorBase
    {
        GPUQueueType queue = GPUQueueType::DEFAULT;
    };

} // namespace lyra

#endif // LYRA_ENGINE_GRAPHICS_RHIDESCS_H
