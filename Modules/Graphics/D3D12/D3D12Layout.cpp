// reference: https://alain.xyz/blog/raw-directx12
#include "D3D12Utils.h"

uint round_up_to_multiple_of(uint size, uint align)
{
    return (size + align - 1) / align * align;
}

bool is_dynamic_bind_group_entry(const GPUBindGroupLayoutEntry& entry)
{
    return entry.type == GPUResourceType::BUFFER
               ? entry.buffer.has_dynamic_offset
               : false;
}

D3D12_DESCRIPTOR_RANGE_TYPE infer_buffer_descriptor_type(const GPUBufferBindingLayout& entry)
{
    switch (entry.type) {
        case GPUBufferBindingType::STORAGE:
            return D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        case GPUBufferBindingType::READ_ONLY_STORAGE:
            return D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        case GPUBufferBindingType::UNIFORM:
            return D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
        default:
            throw std::invalid_argument("Invalid GPUBufferBindingType!");
    }
}

D3D12_DESCRIPTOR_RANGE_TYPE infer_sampler_descriptor_type(const GPUSamplerBindingLayout&)
{
    return D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
}

D3D12_DESCRIPTOR_RANGE_TYPE infer_texture_descriptor_type(const GPUTextureBindingLayout&)
{
    return D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
}

D3D12_DESCRIPTOR_RANGE_TYPE infer_storage_texture_descriptor_type(const GPUStorageTextureBindingLayout&)
{
    return D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
}

D3D12_DESCRIPTOR_RANGE_TYPE infer_bvh_descriptor_type(const GPUBVHBindingLayout&)
{
    return D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
}

D3D12_DESCRIPTOR_RANGE_TYPE infer_descriptor_type(const GPUBindGroupLayoutEntry& entry)
{
    switch (entry.type) {
        case GPUResourceType::BUFFER:
            return infer_buffer_descriptor_type(entry.buffer);
        case GPUResourceType::SAMPLER:
            return infer_sampler_descriptor_type(entry.sampler);
        case GPUResourceType::TEXTURE:
            return infer_texture_descriptor_type(entry.texture);
        case GPUResourceType::STORAGE_TEXTURE:
            return infer_storage_texture_descriptor_type(entry.storage_texture);
        case GPUResourceType::ACCELERATION_STRUCTURE:
            return infer_bvh_descriptor_type(entry.bvh);
        default:
            throw std::invalid_argument("Unsupported GPU binding resource type!");
    }
}

#pragma region D3D12ResourceTable
D3D12ResourceTable::D3D12ResourceTable(const GPUResourceTableDescriptor& descriptor)
    : desc(descriptor), label(descriptor.label)
{
    auto rhi          = get_rhi();
    uint tex_capacity = std::max(desc.size, 1u);

    if (desc.layout.valid()) {
        auto& bgl        = fetch_resource(rhi->bind_group_layouts, desc.layout);
        num_bgl_defaults = bgl.num_defaults;
        num_bgl_samplers = bgl.num_samplers;
    }

    sampler_cap   = std::max(num_bgl_samplers, desc.sampler_capacity > 0 ? desc.sampler_capacity : 64u);
    default_alloc = rhi->gpu_default_heap.allocator.allocate(num_bgl_defaults + tex_capacity);
    sampler_alloc = rhi->gpu_sampler_heap.allocator.allocate(sampler_cap);

    if (desc.layout.valid()) {
        auto& bgl = fetch_resource(rhi->bind_group_layouts, desc.layout);
        for (uint bidx = 0; bidx < bgl.bindings.size(); ++bidx) {
            const auto& binfo = bgl.bindings[bidx];
            if (binfo.type != D3D12_DESCRIPTOR_RANGE_TYPE_SRV) continue;

            D3D12_HEAP_PROPERTIES heap_props{};
            heap_props.Type = D3D12_HEAP_TYPE_UPLOAD;

            D3D12_RESOURCE_DESC buf_desc{};
            buf_desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
            buf_desc.Width            = static_cast<UINT64>(tex_capacity) * sizeof(uint) * 2u;
            buf_desc.Height           = 1;
            buf_desc.DepthOrArraySize = 1;
            buf_desc.MipLevels        = 1;
            buf_desc.SampleDesc.Count = 1;
            buf_desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

            HandleBuffer hb{};
            if (SUCCEEDED(rhi->device->CreateCommittedResource(
                    &heap_props,
                    D3D12_HEAP_FLAG_NONE,
                    &buf_desc,
                    D3D12_RESOURCE_STATE_GENERIC_READ,
                    nullptr,
                    IID_PPV_ARGS(&hb.buffer)))) {
                D3D12_RANGE read_range{0, 0};
                void*       mapped = nullptr;
                if (SUCCEEDED(hb.buffer->Map(0, &read_range, &mapped))) {
                    hb.mapped = static_cast<uint*>(mapped);
                    std::memset(hb.mapped, 0, buf_desc.Width);
                }

                D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc{};
                srv_desc.Format                     = DXGI_FORMAT_UNKNOWN;
                srv_desc.ViewDimension              = D3D12_SRV_DIMENSION_BUFFER;
                srv_desc.Shader4ComponentMapping    = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                srv_desc.Buffer.NumElements         = tex_capacity;
                srv_desc.Buffer.StructureByteStride = sizeof(uint) * 2u;
                rhi->device->CreateShaderResourceView(
                    hb.buffer,
                    &srv_desc,
                    rhi->gpu_default_heap.cpu(static_cast<uint>(default_alloc.get_offset()) + binfo.start));
            }
            binding_buffers[bidx] = hb;
        }
    }
}

void D3D12ResourceTable::update(uint count, const GPUResourceTableEntry* in_entries)
{
    if (!in_entries) return;
    auto rhi = get_rhi();
    for (uint i = 0; i < count; ++i) {
        const auto& entry = in_entries[i];
        if (entry.index >= desc.size) continue;

        ulong key    = (static_cast<ulong>(entry.binding) << 32) | entry.index;
        entries[key] = entry;

        auto hb_it     = binding_buffers.find(entry.binding);
        bool is_handle = (hb_it != binding_buffers.end());

        if (entry.type == GPUResourceType::SAMPLER && entry.sampler.valid()) {
            uint slot = (is_handle ? num_bgl_samplers : 0u) + entry.index;
            if (slot >= sampler_cap) continue;
            uint  heap_idx = static_cast<uint>(sampler_alloc.get_offset()) + slot;
            auto& smp      = fetch_resource(rhi->samplers, entry.sampler);
            rhi->device->CopyDescriptorsSimple(
                1,
                rhi->gpu_sampler_heap.cpu(heap_idx),
                smp.sampler.handle,
                D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
            if (is_handle && hb_it->second.mapped) {
                hb_it->second.mapped[entry.index * 2u + 0u] = heap_idx;
                hb_it->second.mapped[entry.index * 2u + 1u] = 0u;
            }
        } else if ((entry.type == GPUResourceType::TEXTURE || entry.type == GPUResourceType::STORAGE_TEXTURE) &&
                   entry.texture.valid()) {
            auto& view     = fetch_resource(rhi->views, entry.texture);
            uint  heap_idx = static_cast<uint>(default_alloc.get_offset()) + num_bgl_defaults + entry.index;
            rhi->device->CopyDescriptorsSimple(
                1,
                rhi->gpu_default_heap.cpu(heap_idx),
                entry.type == GPUResourceType::TEXTURE ? view.srv_view.handle : view.uav_view.handle,
                D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            if (is_handle && hb_it->second.mapped) {
                hb_it->second.mapped[entry.index * 2u + 0u] = heap_idx;
                hb_it->second.mapped[entry.index * 2u + 1u] = 0u;
            }
        }
    }
}

void D3D12ResourceTable::destroy()
{
    auto rhi = get_rhi();
    for (auto& [_, hb] : binding_buffers) {
        if (hb.buffer) {
            if (hb.mapped) {
                hb.buffer->Unmap(0, nullptr);
            }
            hb.buffer->Release();
        }
    }
    binding_buffers.clear();
    if (rhi) {
        if (default_alloc.valid()) {
            rhi->gpu_default_heap.allocator.deallocate(default_alloc);
            default_alloc = {};
        }
        if (sampler_alloc.valid()) {
            rhi->gpu_sampler_heap.allocator.deallocate(sampler_alloc);
            sampler_alloc = {};
        }
    }
    entries.clear();
}
#pragma endregion D3D12ResourceTable

#pragma region D3D12PipelineLayout
D3D12PipelineLayout::D3D12PipelineLayout()
{
    layout = nullptr;
}

D3D12PipelineLayout::D3D12PipelineLayout(const GPUPipelineLayoutDescriptor& desc)
{
    layout = nullptr;

    auto rhi = get_rhi();

    uint root_parameter_index = 0;
    uint register_space_index = 0;

    Vector<D3D12_ROOT_PARAMETER1> root_parameters;
    bindgroups.resize(desc.bind_group_layouts.size());
    root_parameters.reserve(desc.bind_group_layouts.size() * 2);

    // regular bindings
    for (auto& layout_handle : desc.bind_group_layouts) {
        auto& layout = fetch_resource(rhi->bind_group_layouts, layout_handle);

        auto& bindgroup = bindgroups.at(register_space_index);

        // fix the register space
        for (auto& range : layout.default_ranges)
            range.RegisterSpace = register_space_index;

        // fix the register space
        for (auto& range : layout.sampler_ranges)
            range.RegisterSpace = register_space_index;

        // add default ranges
        if (!layout.default_ranges.empty()) {
            root_parameters.push_back({});
            auto& root_param                               = root_parameters.back();
            root_param.ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            root_param.ShaderVisibility                    = layout.visibility;
            root_param.DescriptorTable.NumDescriptorRanges = static_cast<UINT>(layout.default_ranges.size());
            root_param.DescriptorTable.pDescriptorRanges   = layout.default_ranges.data();
            bindgroup.default_root_parameter               = root_parameter_index++;
        }

        // add sampler ranges
        if (!layout.sampler_ranges.empty()) {
            root_parameters.push_back({});
            auto& root_param                               = root_parameters.back();
            root_param.ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            root_param.ShaderVisibility                    = layout.visibility;
            root_param.DescriptorTable.NumDescriptorRanges = static_cast<UINT>(layout.sampler_ranges.size());
            root_param.DescriptorTable.pDescriptorRanges   = layout.sampler_ranges.data();
            bindgroup.sampler_root_parameter               = root_parameter_index++;
        }

        // add dynamic ranges
        if (!layout.dynamic_ranges.empty()) {
            bindgroup.dynamic_root_parameter = root_parameter_index++;
            for (auto& range : layout.dynamic_ranges) {
                root_parameters.push_back({});
                auto& root_param                     = root_parameters.back();
                root_param.ParameterType             = range.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_CBV
                                                           ? D3D12_ROOT_PARAMETER_TYPE_CBV
                                                           : (range.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_SRV
                                                                     ? D3D12_ROOT_PARAMETER_TYPE_SRV
                                                                     : D3D12_ROOT_PARAMETER_TYPE_UAV);
                root_param.ShaderVisibility          = layout.visibility;
                root_param.Descriptor.ShaderRegister = range.BaseShaderRegister;
                root_param.Descriptor.RegisterSpace  = range.RegisterSpace;
                root_param.Descriptor.Flags          = D3D12_ROOT_DESCRIPTOR_FLAG_NONE;
            }
        }

        register_space_index++;
    }

    // immediates (root constants)
    if (desc.immediate_size > 0) {
        root_parameters.push_back({});
        auto& root_param                    = root_parameters.back();
        root_param.ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        root_param.ShaderVisibility         = D3D12_SHADER_VISIBILITY_ALL;
        root_param.Constants.ShaderRegister = 0;
        root_param.Constants.RegisterSpace  = D3D12_ImmediateRegisterSpace;
        root_param.Constants.Num32BitValues = round_up_to_multiple_of(desc.immediate_size, 4) / sizeof(uint);

        this->immediate_root_parameter = root_parameter_index++;
    }

    // create root signature descriptor
    D3D12_ROOT_SIGNATURE_DESC1 root_signature_desc = {};
    root_signature_desc.NumParameters              = static_cast<UINT>(root_parameters.size());
    root_signature_desc.pParameters                = root_parameters.data();
    root_signature_desc.NumStaticSamplers          = 0;
    root_signature_desc.pStaticSamplers            = nullptr;
    root_signature_desc.Flags                      = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT |
                                                     D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED |
                                                     D3D12_ROOT_SIGNATURE_FLAG_SAMPLER_HEAP_DIRECTLY_INDEXED;

    // use versioned root signature for better performance
    D3D12_VERSIONED_ROOT_SIGNATURE_DESC versioned_desc = {};
    versioned_desc.Version                             = D3D_ROOT_SIGNATURE_VERSION_1_1;
    versioned_desc.Desc_1_1                            = root_signature_desc;

    ID3DBlob* error_blob = nullptr;
    ID3DBlob* signature  = nullptr;
    HRESULT   hr         = D3D12SerializeVersionedRootSignature(&versioned_desc, &signature, &error_blob);
    if (FAILED(hr)) {
        if (error_blob) {
            const char* error_msg = static_cast<const char*>(error_blob->GetBufferPointer());
            get_logger()->error("{}", error_msg);
            error_blob->Release();
            error_blob = nullptr;
        }

        if (signature) {
            signature->Release();
            signature = nullptr;
        }
    }

    if (error_blob)
        error_blob->Release();

    if (FAILED(hr)) return;

    ThrowIfFailed(rhi->device->CreateRootSignature(0, signature->GetBufferPointer(),
        signature->GetBufferSize(),
        IID_PPV_ARGS(&layout)));

    if (desc.label)
        layout->SetName(to_wstring(desc.label).c_str());
}

void D3D12PipelineLayout::destroy()
{
    if (!layout) return;

    layout->Release();
    layout = nullptr;
}

void D3D12PipelineLayout::create_dispatch_indirect_signature()
{
    if (signatures.dispatch_indirect) return;

    D3D12_INDIRECT_ARGUMENT_DESC args[1];
    args[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;

    D3D12_COMMAND_SIGNATURE_DESC program_desc{};
    program_desc.ByteStride       = 12;
    program_desc.NumArgumentDescs = 1;
    program_desc.pArgumentDescs   = args;

    auto rhi = get_rhi();
    ThrowIfFailed(rhi->device->CreateCommandSignature(&program_desc, nullptr, IID_PPV_ARGS(&signatures.dispatch_indirect)));
}

void D3D12PipelineLayout::create_draw_indirect_signature()
{
    if (signatures.draw_indirect) return;

    D3D12_INDIRECT_ARGUMENT_DESC args[1];
    args[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;

    D3D12_COMMAND_SIGNATURE_DESC program_desc{};
    program_desc.ByteStride       = 16;
    program_desc.NumArgumentDescs = 1;
    program_desc.pArgumentDescs   = args;

    auto rhi = get_rhi();
    ThrowIfFailed(rhi->device->CreateCommandSignature(&program_desc, nullptr, IID_PPV_ARGS(&signatures.draw_indirect)));
}

void D3D12PipelineLayout::create_draw_indexed_indirect_signature()
{
    if (signatures.draw_indexed_indirect) return;

    D3D12_INDIRECT_ARGUMENT_DESC args[1];
    args[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;

    D3D12_COMMAND_SIGNATURE_DESC program_desc{};
    program_desc.ByteStride       = 20;
    program_desc.NumArgumentDescs = 1;
    program_desc.pArgumentDescs   = args;

    auto rhi = get_rhi();
    ThrowIfFailed(rhi->device->CreateCommandSignature(&program_desc, nullptr, IID_PPV_ARGS(&signatures.draw_indexed_indirect)));
}

#pragma endregion D3D12PipelineLayout

#pragma region D3D12BindGroupLayout
D3D12BindGroupLayout::D3D12BindGroupLayout()
{
    default_ranges.clear();
    sampler_ranges.clear();
    visibility = D3D12_SHADER_VISIBILITY_ALL;
    bindless   = false;
}

D3D12BindGroupLayout::D3D12BindGroupLayout(const GPUBindGroupLayoutDescriptor& desc)
{
    // bindless = desc.bindless;

    // determine overall shader visibility
    visibility = D3D12_SHADER_VISIBILITY_ALL;

    // record requires stages
    GPUShaderStageFlags stages = 0;

    // check binding type (D3D12 has requirement that sampler cannot be mixed with others)
    uint binding_count = static_cast<uint>(desc.entries.size());
    uint sampler_count = 0;
    uint default_count = 0;
    uint dynamic_count = 0;
    for (const auto& entry : desc.entries) {
        if (entry.type == GPUResourceType::SAMPLER)
            sampler_count++;
        else if (is_dynamic_bind_group_entry(entry))
            dynamic_count++;
        else
            default_count++;
    }

    // reserve enough space for ranges
    sampler_ranges.reserve(sampler_count);
    default_ranges.reserve(default_count);
    dynamic_ranges.reserve(dynamic_count);
    bindings.reserve(binding_count);

    // initialize ranges vector based on descriptor entries
    for (const auto& entry : desc.entries) {
        D3D12_DESCRIPTOR_RANGE1 range{};

        const uint effective_count = (entry.count == static_cast<GPUIndex32>(~0u)) ? 4096u : entry.count;

        // range info
        range.BaseShaderRegister                = entry.binding.index;
        range.NumDescriptors                    = effective_count;
        range.RegisterSpace                     = 0; // NOTE: need to be changed later in the pipeline layout
        range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
        range.Flags                             = (entry.count == static_cast<GPUIndex32>(~0u))
                                                      ? D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE
                                                      : D3D12_DESCRIPTOR_RANGE_FLAG_NONE;
        range.RangeType                         = infer_descriptor_type(entry);

        // additional flag for read-only buffer resources
        if (entry.type == GPUResourceType::BUFFER)
            if (entry.buffer.type == GPUBufferBindingType::READ_ONLY_STORAGE)
                range.Flags |= D3D12_DESCRIPTOR_RANGE_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE;

        // save this range into corresponding ranges
        if (entry.type == GPUResourceType::SAMPLER)
            sampler_ranges.push_back(range);
        else if (is_dynamic_bind_group_entry(entry))
            dynamic_ranges.push_back(range);
        else
            default_ranges.push_back(range);

        // update shader visibility
        stages = stages | entry.visibility;

        // populate binding info
        auto binding    = D3D12BindInfo{};
        binding.type    = range.RangeType;
        binding.count   = entry.count;
        binding.dynamic = is_dynamic_bind_group_entry(entry);
        bindings.push_back(binding);
    }

    // populate default descriptor counts
    this->num_defaults = 0;
    for (auto& range : default_ranges)
        this->num_defaults += range.NumDescriptors;

    // populate sampler descriptor counts
    this->num_samplers = 0;
    for (auto& range : sampler_ranges)
        this->num_samplers += range.NumDescriptors;

    // populate dynamic descriptor counts
    this->num_dynamics = 0;
    for (auto& range : dynamic_ranges)
        this->num_dynamics += range.NumDescriptors;

    // populate binding offsets
    uint default_offset = 0;
    uint sampler_offset = 0;
    for (auto& binding : bindings) {
        if (binding.type == D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER) {
            binding.start = sampler_offset;
            sampler_offset += binding.count;
        } else if (!binding.dynamic) {
            binding.start = default_offset;
            default_offset += binding.count;
        }
    }

    // optimize shader visibility if possible
    visibility = d3d12enum(stages);
}

void D3D12BindGroupLayout::destroy()
{
    default_ranges.clear();
    sampler_ranges.clear();
    dynamic_ranges.clear();
    bindings.clear();
    visibility = D3D12_SHADER_VISIBILITY_ALL;
    bindless   = false;
}

D3D12BindGroup* D3D12BindGroupLayout::create(GPUBindGroupHeapHandle heap_handle, const GPUBindGroupDescriptor& desc)
{
    assert(!bindless && "Cannot create bindless descriptor using bound descriptor entries!");
    auto rhi = get_rhi();

    // allocate descriptors
    auto& heap       = fetch_resource(rhi->bind_group_heaps, heap_handle);
    auto  bind_group = heap.memory->allocate<D3D12BindGroup>();

    bind_group->default_index = std::numeric_limits<uint>::max();
    bind_group->sampler_index = std::numeric_limits<uint>::max();
    bind_group->dynamic_index = std::numeric_limits<ushort>::max();
    bind_group->heap          = heap_handle;

    // allocate descriptors for default ranges
    if (num_defaults)
        bind_group->default_index = heap.default_heap.allocate(num_defaults);

    // allocate descriptors for sampler ranges
    if (num_samplers)
        bind_group->sampler_index = heap.sampler_heap.allocate(num_samplers);

    // write to descriptors
    for (auto& entry : desc.entries) {
        if (entry.binding >= bindings.size()) continue;
        const auto& bind_info = bindings.at(entry.binding);
        copy_regular_descriptors(heap, entry, bind_info, *bind_group);
    }

    return bind_group;
}

void D3D12BindGroupLayout::copy_regular_descriptors(D3D12BindGroupHeap& heap, const GPUBindGroupEntry& entry, const D3D12BindInfo& bind_info, D3D12BindGroup& bind_group)
{
    switch (entry.type) {
        case GPUResourceType::SAMPLER:
            copy_sampler_descriptor(heap, entry, bind_info, bind_group);
            break;
        case GPUResourceType::BUFFER:
            create_buffer_descriptor(heap, entry, bind_info, bind_group);
            break;
        case GPUResourceType::TEXTURE:
        case GPUResourceType::STORAGE_TEXTURE:
            copy_texture_descriptor(heap, entry, bind_info, bind_group);
            break;
        case GPUResourceType::ACCELERATION_STRUCTURE:
            create_bvh_descriptor(heap, entry, bind_info, bind_group);
            break;
        default:
            assert(!!!"Invaid GPUResourceType");
    }
}

void D3D12BindGroupLayout::copy_sampler_descriptor(D3D12BindGroupHeap& heap, const GPUBindGroupEntry& entry, const D3D12BindInfo& bind_info, D3D12BindGroup& bind_group)
{
    auto  rhi = get_rhi();
    auto& smp = fetch_resource(rhi->samplers, entry.sampler);

    D3D12_CPU_DESCRIPTOR_HANDLE src_handle = smp.sampler.handle;
    D3D12_CPU_DESCRIPTOR_HANDLE dst_handle = rhi->gpu_sampler_heap.cpu(bind_group.sampler_index + bind_info.start + entry.index);
    rhi->device->CopyDescriptorsSimple(1, dst_handle, src_handle, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
}

void D3D12BindGroupLayout::copy_texture_descriptor(D3D12BindGroupHeap& heap, const GPUBindGroupEntry& entry, const D3D12BindInfo& bind_info, D3D12BindGroup& bind_group)
{
    auto  rhi = get_rhi();
    auto& tex = fetch_resource(rhi->views, entry.texture);

    D3D12_CPU_DESCRIPTOR_HANDLE src_handle = entry.type == GPUResourceType::TEXTURE ? tex.srv_view.handle : tex.uav_view.handle;
    D3D12_CPU_DESCRIPTOR_HANDLE dst_handle = rhi->gpu_default_heap.cpu(bind_group.default_index + bind_info.start + entry.index);
    rhi->device->CopyDescriptorsSimple(1, dst_handle, src_handle, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
}

void D3D12BindGroupLayout::create_buffer_descriptor(D3D12BindGroupHeap& heap, const GPUBindGroupEntry& entry, const D3D12BindInfo& bind_info, D3D12BindGroup& bind_group)
{
    switch (bind_info.type) {
        case D3D12_DESCRIPTOR_RANGE_TYPE_CBV:
            create_buffer_cbv_descriptor(heap, entry, bind_info, bind_group);
            break;
        case D3D12_DESCRIPTOR_RANGE_TYPE_SRV:
            create_buffer_srv_descriptor(heap, entry, bind_info, bind_group);
            break;
        case D3D12_DESCRIPTOR_RANGE_TYPE_UAV:
            create_buffer_uav_descriptor(heap, entry, bind_info, bind_group);
            break;
        default:
            assert(!!!"Buffer descriptor only supports CBV, SRV, and UAV!");
    }
}

void D3D12BindGroupLayout::create_buffer_srv_descriptor(D3D12BindGroupHeap& heap, const GPUBindGroupEntry& entry, const D3D12BindInfo& bind_info, D3D12BindGroup& bind_group)
{
    auto  rhi = get_rhi();
    auto& buf = fetch_resource(rhi->buffers, entry.buffer.buffer);

    if (bind_info.dynamic) {
        uint  index    = heap.dynamic_heap.allocate();
        auto& object   = heap.dynamic_heap.at(index);
        object.type    = D3D12_ROOT_PARAMETER_TYPE_SRV;
        object.address = buf.buffer->GetGPUVirtualAddress() + entry.buffer.offset;
        if (bind_group.dynamic_index == std::numeric_limits<ushort>::max())
            bind_group.dynamic_index = index;
    } else {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc{};
        srv_desc.Format                     = DXGI_FORMAT_R32_TYPELESS;
        srv_desc.ViewDimension              = D3D12_SRV_DIMENSION_BUFFER;
        srv_desc.Shader4ComponentMapping    = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv_desc.Buffer.FirstElement        = entry.buffer.offset / 4;
        auto total_size                     = static_cast<uint>(entry.buffer.size == 0 ? buf.size() : entry.buffer.size);
        srv_desc.Buffer.NumElements         = total_size / 4;
        srv_desc.Buffer.StructureByteStride = 0;
        srv_desc.Buffer.Flags               = D3D12_BUFFER_SRV_FLAG_RAW;

        D3D12_CPU_DESCRIPTOR_HANDLE descriptor = rhi->gpu_default_heap.cpu(bind_group.default_index + bind_info.start + entry.index);
        rhi->device->CreateShaderResourceView(buf.buffer, &srv_desc, descriptor);
    }
}

void D3D12BindGroupLayout::create_buffer_cbv_descriptor(D3D12BindGroupHeap& heap, const GPUBindGroupEntry& entry, const D3D12BindInfo& bind_info, D3D12BindGroup& bind_group)
{
    auto  rhi = get_rhi();
    auto& buf = fetch_resource(rhi->buffers, entry.buffer.buffer);

    if (bind_info.dynamic) {
        uint  index    = heap.dynamic_heap.allocate();
        auto& object   = heap.dynamic_heap.at(index);
        object.type    = D3D12_ROOT_PARAMETER_TYPE_CBV;
        object.address = buf.buffer->GetGPUVirtualAddress() + entry.buffer.offset;
        if (bind_group.dynamic_index == std::numeric_limits<ushort>::max())
            bind_group.dynamic_index = index;
    } else {
        D3D12_CONSTANT_BUFFER_VIEW_DESC cbv_desc{};
        cbv_desc.BufferLocation = buf.buffer->GetGPUVirtualAddress() + entry.buffer.offset;
        cbv_desc.SizeInBytes    = static_cast<uint>(entry.buffer.size == 0 ? buf.size() : entry.buffer.size);
        cbv_desc.SizeInBytes    = (cbv_desc.SizeInBytes + 255) & ~255; // CBV alignment

        D3D12_CPU_DESCRIPTOR_HANDLE descriptor = rhi->gpu_default_heap.cpu(bind_group.default_index + bind_info.start + entry.index);
        rhi->device->CreateConstantBufferView(&cbv_desc, descriptor);
    }
}

void D3D12BindGroupLayout::create_buffer_uav_descriptor(D3D12BindGroupHeap& heap, const GPUBindGroupEntry& entry, const D3D12BindInfo& bind_info, D3D12BindGroup& bind_group)
{
    auto  rhi = get_rhi();
    auto& buf = fetch_resource(rhi->buffers, entry.buffer.buffer);

    if (bind_info.dynamic) {
        uint  index    = heap.dynamic_heap.allocate();
        auto& object   = heap.dynamic_heap.at(index);
        object.type    = D3D12_ROOT_PARAMETER_TYPE_UAV;
        object.address = buf.buffer->GetGPUVirtualAddress() + entry.buffer.offset;
        if (bind_group.dynamic_index == std::numeric_limits<ushort>::max())
            bind_group.dynamic_index = index;
    } else {
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav_desc{};
        uav_desc.Format                      = DXGI_FORMAT_R32_TYPELESS;
        uav_desc.ViewDimension               = D3D12_UAV_DIMENSION_BUFFER;
        uav_desc.Buffer.FirstElement         = entry.buffer.offset / 4;
        auto total_size                      = static_cast<uint>(entry.buffer.size == 0 ? buf.size() : entry.buffer.size);
        uav_desc.Buffer.NumElements          = total_size / 4;
        uav_desc.Buffer.StructureByteStride  = 0;
        uav_desc.Buffer.CounterOffsetInBytes = 0;
        uav_desc.Buffer.Flags                = D3D12_BUFFER_UAV_FLAG_RAW;

        D3D12_CPU_DESCRIPTOR_HANDLE descriptor = rhi->gpu_default_heap.cpu(bind_group.default_index + bind_info.start + entry.index);
        rhi->device->CreateUnorderedAccessView(buf.buffer, nullptr, &uav_desc, descriptor);
    }
}

void D3D12BindGroupLayout::create_bvh_descriptor(D3D12BindGroupHeap& heap, const GPUBindGroupEntry& entry, const D3D12BindInfo& bind_info, D3D12BindGroup& bind_group)
{
    auto  rhi = get_rhi();
    auto& acc = fetch_resource(rhi->tlases, entry.tlas);

    D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc          = {};
    srv_desc.Format                                   = DXGI_FORMAT_UNKNOWN;
    srv_desc.ViewDimension                            = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
    srv_desc.Shader4ComponentMapping                  = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv_desc.RaytracingAccelerationStructure.Location = acc.tlas->GetGPUVirtualAddress();

    D3D12_CPU_DESCRIPTOR_HANDLE descriptor = rhi->gpu_default_heap.cpu(bind_group.default_index + bind_info.start + entry.index);
    rhi->device->CreateShaderResourceView(nullptr, &srv_desc, descriptor);
}
#pragma endregion D3D12BindGroupLayout
