#include "MetalUtils.h"
#import <Metal/MTLArgument.h>

using namespace lyra;

MTLDataType get_mtl_data_type(GPUResourceType type)
{
    switch (type) {
        case GPUResourceType::BUFFER:
            return MTLDataTypePointer;
        case GPUResourceType::TEXTURE:
        case GPUResourceType::STORAGE_TEXTURE:
            return MTLDataTypeTexture;
        case GPUResourceType::SAMPLER:
            return MTLDataTypeSampler;
        case GPUResourceType::ACCELERATION_STRUCTURE:
            return MTLDataTypeInstanceAccelerationStructure;
        default:
            return MTLDataTypeNone;
    }
}

#pragma region MetalBindGroupLayout
MetalBindGroupLayout::MetalBindGroupLayout()
{
    // do nothing
}

MetalBindGroupLayout::MetalBindGroupLayout(const GPUBindGroupLayoutDescriptor& desc)
{
    @autoreleasepool {
        // store entries for pipeline layout mapping
        for (auto& entry : desc.entries) {
            entries.push_back(entry);
        }
        if (entries.empty()) {
            return;
        }

        bool use_argument_buffer = false;
        for (const auto& entry : entries) {
            if (entry.count == static_cast<GPUIndex32>(~0u) || entry.count >= 1024u) {
                is_unbounded = true;
            }
            if (entry.binding.from_argument_buffer || entry.count > 1) {
                use_argument_buffer = true;
            }
        }

        if (use_argument_buffer && !is_unbounded) {
            auto            rhi       = get_rhi();
            NSMutableArray* arguments = [NSMutableArray new];
            for (const auto& entry : entries) {
                MTLArgumentDescriptor* arg = [MTLArgumentDescriptor new];
                arg.index                  = entry.binding.index;
                arg.dataType               = get_mtl_data_type(entry.type);
                arg.arrayLength            = entry.count;
                arg.access                 = MTLBindingAccessReadOnly;

                if (arg.dataType == MTLDataTypeTexture) {
                    arg.textureType = mtlenum(entry.texture.view_dimension);
                }
                [arguments addObject:arg];
            }
            encoder = [rhi->device newArgumentEncoderWithArguments:arguments];
        }
    }
}

void MetalBindGroupLayout::destroy()
{
    @autoreleasepool {
        entries.clear();
        encoder = nil;
    }
}
#pragma endregion MetalBindGroupLayout

#pragma region MetalPipelineLayout
MetalPipelineLayout::MetalPipelineLayout()
{
    // do nothing
}

MetalPipelineLayout::MetalPipelineLayout(const GPUPipelineLayoutDescriptor& desc)
{
    init(desc);
}

void MetalPipelineLayout::init(const GPUPipelineLayoutDescriptor& desc)
{
    auto rhi = get_rhi();

    // store immediate size
    immediate_size = desc.immediate_size;

    // generate flat mapping
    uint current_buffer_index         = 0;
    uint current_texture_index        = 0;
    uint current_sampler_index        = 0;
    uint current_dynamic_offset_index = 0;

    for (uint set = 0; set < desc.bind_group_layouts.size(); ++set) {
        GPUBindGroupLayoutHandle handle = desc.bind_group_layouts[set];
        bind_group_layouts.push_back(handle);

        auto& layout = fetch_resource(rhi->bind_group_layouts, handle);

        if (layout.encoder || layout.is_unbounded) {
            uint key            = (set << 16) | 0; // Use binding 0 as representative for the set
            buffer_indices[key] = current_buffer_index++;
        } else {
            for (const auto& entry : layout.entries) {
                uint key = (set << 16) | entry.binding.index;

                switch (entry.type) {
                    case GPUResourceType::BUFFER:
                        if (entry.buffer.has_dynamic_offset) { // assuming this field exists
                            dynamic_binding_to_offset_index[key] = current_dynamic_offset_index++;
                        }
                        buffer_indices[key] = current_buffer_index++;
                        break;
                    case GPUResourceType::TEXTURE:
                    case GPUResourceType::STORAGE_TEXTURE:
                        texture_indices[key] = current_texture_index++;
                        break;
                    case GPUResourceType::SAMPLER:
                        sampler_indices[key] = current_sampler_index++;
                        break;
                    case GPUResourceType::ACCELERATION_STRUCTURE:
                        buffer_indices[key] = current_buffer_index++;
                        break;
                }
            }
        }
    }

    max_buffer_index  = current_buffer_index;
    max_texture_index = current_texture_index;
    max_sampler_index = current_sampler_index;

    // bounds checking
    if (max_buffer_index >= METAL_ImmediateBufferIndex) {
        get_logger()->error("Pipeline layout exceeds available Metal buffer slots! Used: {}, Available: <{}",
            max_buffer_index, METAL_ImmediateBufferIndex);
        throw GPUValidationError("Pipeline layout exceeds available Metal buffer slots");
    }
}

void MetalPipelineLayout::destroy()
{
    bind_group_layouts.clear();
    immediate_size = 0;
    buffer_indices.clear();
    texture_indices.clear();
    sampler_indices.clear();
    dynamic_binding_to_offset_index.clear();
    max_buffer_index  = 0;
    max_texture_index = 0;
    max_sampler_index = 0;
}
#pragma endregion MetalPipelineLayout
