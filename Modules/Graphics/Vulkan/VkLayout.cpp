#include "VkUtils.h"

VkDescriptorType infer_buffer_descriptor_type(const GPUBufferBindingLayout& entry)
{
    switch (entry.type) {
        case GPUBufferBindingType::STORAGE:
        case GPUBufferBindingType::READ_ONLY_STORAGE:
            return entry.has_dynamic_offset ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        case GPUBufferBindingType::UNIFORM:
            return entry.has_dynamic_offset ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        default:
            throw std::invalid_argument("Invalid GPUBufferBindingType!");
    }
}

VkDescriptorType infer_sampler_descriptor_type(const GPUSamplerBindingLayout&)
{
    return VK_DESCRIPTOR_TYPE_SAMPLER;
}

VkDescriptorType infer_texture_descriptor_type(const GPUTextureBindingLayout&)
{
    return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
}

VkDescriptorType infer_storage_texture_descriptor_type(const GPUStorageTextureBindingLayout&)
{
    return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
}

VkDescriptorType infer_bvh_descriptor_type(const GPUBVHBindingLayout&)
{
    return VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
}

VkDescriptorType infer_descriptor_type(const GPUBindGroupLayoutEntry& entry)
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

// NOTE: a possible optimization is that we could hash the layout
// to avoid creating identical layouts, not sure if this is useful.

VulkanBindGroupLayout::VulkanBindGroupLayout() : layout(VK_NULL_HANDLE)
{
    // do nothing
}

VulkanBindGroupLayout::VulkanBindGroupLayout(const GPUBindGroupLayoutDescriptor& desc)
{
    auto rhi = get_rhi();
    binding_types.clear();
    entries.assign(desc.entries.begin(), desc.entries.end());
    Vector<VkDescriptorSetLayoutBinding> bindings;
    Vector<VkDescriptorBindingFlags>     binding_flags;

    bindless = false;
    if (rhi->features.bindless) {
        for (const auto& entry : desc.entries) {
            if (entry.count > 1 || entry.count == static_cast<GPUIndex32>(~0u)) {
                bindless = true;
                break;
            }
        }
    }

    for (auto& entry : desc.entries) {
        auto type                  = infer_descriptor_type(entry);
        auto binding               = VkDescriptorSetLayoutBinding{};
        binding.binding            = entry.binding.index;
        binding.descriptorCount    = (entry.count == static_cast<GPUIndex32>(~0u)) ? 65536 : entry.count;
        binding.descriptorType     = type;
        binding.stageFlags         = vkenum(entry.visibility);
        binding.pImmutableSamplers = nullptr;
        bindings.push_back(binding);

        // keep track of basic properties for bind group layout by binding index
        binding_types[entry.binding.index] = binding.descriptorType;

        if (bindless) {
            VkDescriptorBindingFlags flag = 0;
            if (entry.count > 1 || entry.count == static_cast<GPUIndex32>(~0u))
                flag |= VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;
            if (entry.count == static_cast<GPUIndex32>(~0u))
                flag |= VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT;
            binding_flags.push_back(flag);
        }
    }

    layout = VK_NULL_HANDLE;

    if (!bindings.empty()) {
        auto bindingflags_info          = VkDescriptorSetLayoutBindingFlagsCreateInfo{};
        bindingflags_info.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
        bindingflags_info.bindingCount  = static_cast<uint>(binding_flags.size());
        bindingflags_info.pBindingFlags = binding_flags.data();

        // prepare create info
        auto create_info         = VkDescriptorSetLayoutCreateInfo{};
        create_info.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        create_info.pBindings    = bindings.data();
        create_info.bindingCount = static_cast<uint>(bindings.size());
        if (bindless) {
            create_info.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
            create_info.pNext = &bindingflags_info;
        } else {
            create_info.pNext = nullptr;
        }

        // create descriptor set layout
        auto rhi = get_rhi();
        vk_check(rhi->vtable.vkCreateDescriptorSetLayout(rhi->device, &create_info, nullptr, &layout));

        if (desc.label)
            rhi->set_debug_label(VK_OBJECT_TYPE_DESCRIPTOR_SET_LAYOUT, (ulong)layout, desc.label);
    }
}

void VulkanBindGroupLayout::destroy()
{
    if (layout == VK_NULL_HANDLE) return;

    auto rhi = get_rhi();
    if (rhi && rhi->device) {
        rhi->vtable.vkDestroyDescriptorSetLayout(rhi->device, layout, nullptr);
    }
    layout = VK_NULL_HANDLE;
}

VulkanPipelineLayout::VulkanPipelineLayout() : layout(VK_NULL_HANDLE)
{
    // do nothing
}

VkDescriptorSetLayout VulkanRHI::get_or_create_bindless_heap_set_layout()
{
    if (bindless_heap_set_layout != VK_NULL_HANDLE) {
        return bindless_heap_set_layout;
    }

    Array<VkDescriptorSetLayoutBinding, 2> bindings{};
    bindings[0].binding            = 0; // Slang __slang_resource_heap samplers binding
    bindings[0].descriptorType     = VK_DESCRIPTOR_TYPE_SAMPLER;
    bindings[0].descriptorCount    = 2048u;
    bindings[0].stageFlags         = VK_SHADER_STAGE_ALL;
    bindings[0].pImmutableSamplers = nullptr;

    bindings[1].binding            = 2; // Slang __slang_resource_heap sampled images binding
    bindings[1].descriptorType     = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    bindings[1].descriptorCount    = 65536u;
    bindings[1].stageFlags         = VK_SHADER_STAGE_ALL;
    bindings[1].pImmutableSamplers = nullptr;

    Array<VkDescriptorBindingFlags, 2> binding_flags{};
    binding_flags[0] =
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
        VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;
    binding_flags[1] =
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
        VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
        VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT;

    VkDescriptorSetLayoutBindingFlagsCreateInfo flags_info{};
    flags_info.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
    flags_info.bindingCount  = static_cast<uint>(binding_flags.size());
    flags_info.pBindingFlags = binding_flags.data();

    VkDescriptorSetLayoutCreateInfo info{};
    info.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    info.pNext        = &flags_info;
    info.flags        = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
    info.bindingCount = static_cast<uint>(bindings.size());
    info.pBindings    = bindings.data();

    vk_check(vtable.vkCreateDescriptorSetLayout(device, &info, nullptr, &bindless_heap_set_layout));
    return bindless_heap_set_layout;
}

VulkanPipelineLayout::VulkanPipelineLayout(const GPUPipelineLayoutDescriptor& desc)
{
    auto rhi = get_rhi();

    Vector<VkDescriptorSetLayout> bind_group_layouts;
    bind_group_layout_handles.clear();
    for (const auto& handle : desc.bind_group_layouts) {
        bind_group_layout_handles.push_back(handle);
        auto  bind_gorup_handle = handle.to_slotmap_handle<VulkanBindGroupLayout>();
        auto& bind_group_layout = rhi->bind_group_layouts.at(bind_gorup_handle);
        assert(bind_group_layout.layout != VK_NULL_HANDLE);
        bind_group_layouts.push_back(bind_group_layout.layout);
    }

    if (bind_group_layouts.size() == 3) {
        auto heap_layout = rhi->get_or_create_bindless_heap_set_layout();
        if (heap_layout != VK_NULL_HANDLE) {
            bind_group_layouts.push_back(heap_layout);
            has_bindless_heap = true;
        }
    }

    VkPushConstantRange immediate_range{};
    if (desc.immediate_size > 0) {
        immediate_range.stageFlags = VK_SHADER_STAGE_ALL;
        immediate_range.offset     = 0;
        immediate_range.size       = desc.immediate_size;
    }

    // prepare pipeline layout
    auto create_info                   = VkPipelineLayoutCreateInfo{};
    create_info.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    create_info.pSetLayouts            = bind_group_layouts.data();
    create_info.setLayoutCount         = static_cast<uint>(bind_group_layouts.size());
    create_info.pPushConstantRanges    = desc.immediate_size > 0 ? &immediate_range : nullptr;
    create_info.pushConstantRangeCount = desc.immediate_size > 0 ? 1 : 0;

    // create pipeline layout
    vk_check(rhi->vtable.vkCreatePipelineLayout(rhi->device, &create_info, nullptr, &layout));

    if (desc.label)
        rhi->set_debug_label(VK_OBJECT_TYPE_PIPELINE_LAYOUT, (ulong)layout, desc.label);
}

void VulkanPipelineLayout::destroy()
{
    if (layout == VK_NULL_HANDLE) return;

    auto rhi = get_rhi();
    if (rhi && rhi->device) {
        rhi->vtable.vkDestroyPipelineLayout(rhi->device, layout, nullptr);
    }
    bind_group_layout_handles.clear();
    layout = VK_NULL_HANDLE;
}

VulkanResourceTable::HandleBuffer& VulkanResourceTable::get_or_create_handle_buffer(GPUIndex32 binding, uint capacity)
{
    auto it = binding_buffers.find(binding);
    if (it != binding_buffers.end() && it->second.buffer != VK_NULL_HANDLE) {
        return it->second;
    }

    auto         rhi = get_rhi();
    HandleBuffer hb{};
    uint         cap = std::max(capacity, 1u);

    VkBufferCreateInfo bci{};
    bci.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size        = static_cast<VkDeviceSize>(cap) * sizeof(uint32_t) * 2;
    bci.usage       = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

    VmaAllocationInfo alloc_info{};
    vk_check(vmaCreateBuffer(rhi->alloc, &bci, &aci, &hb.buffer, &hb.allocation, &alloc_info));
    hb.mapped = alloc_info.pMappedData;

    return binding_buffers.emplace(binding, hb).first->second;
}

void VulkanResourceTable::update(uint count, const GPUResourceTableEntry* in_entries)
{
    if (!in_entries) return;
    for (uint i = 0; i < count; ++i) {
        const auto& entry = in_entries[i];
        if (entry.index < desc.size) {
            uint64_t key = (static_cast<uint64_t>(entry.binding) << 32) | entry.index;
            entries[key] = entry;
            ++generation;
        }
    }
}

void VulkanResourceTable::destroy()
{
    auto rhi = get_rhi();
    if (rhi && rhi->device) {
        for (auto& [_, bs] : cached_sets) {
            if (bs.pool != VK_NULL_HANDLE) {
                rhi->vtable.vkDestroyDescriptorPool(rhi->device, bs.pool, nullptr);
            }
        }
        if (heap_pool != VK_NULL_HANDLE) {
            rhi->vtable.vkDestroyDescriptorPool(rhi->device, heap_pool, nullptr);
            heap_pool = VK_NULL_HANDLE;
            heap_set  = VK_NULL_HANDLE;
        }
        if (rhi->alloc) {
            for (auto& [_, hb] : binding_buffers) {
                if (hb.buffer != VK_NULL_HANDLE) {
                    vmaDestroyBuffer(rhi->alloc, hb.buffer, hb.allocation);
                }
            }
        }
    }
    binding_buffers.clear();
    cached_sets.clear();
    entries.clear();
}

VkDescriptorSet VulkanResourceTable::get_or_sync_heap_set()
{
    auto rhi = get_rhi();
    if (!rhi || !rhi->device) {
        return VK_NULL_HANDLE;
    }

    uint tex_capacity = std::max(desc.size, 1u);
    if (heap_set == VK_NULL_HANDLE) {
        auto heap_layout = rhi->get_or_create_bindless_heap_set_layout();

        Array<VkDescriptorPoolSize, 2> ps{};
        ps[0].type            = VK_DESCRIPTOR_TYPE_SAMPLER;
        ps[0].descriptorCount = 2048u;
        ps[1].type            = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        ps[1].descriptorCount = tex_capacity;

        VkDescriptorPoolCreateInfo pool_info{};
        pool_info.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_info.flags         = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
        pool_info.maxSets       = 1;
        pool_info.poolSizeCount = static_cast<uint>(ps.size());
        pool_info.pPoolSizes    = ps.data();
        vk_check(rhi->vtable.vkCreateDescriptorPool(rhi->device, &pool_info, nullptr, &heap_pool));

        VkDescriptorSetVariableDescriptorCountAllocateInfo var_info{};
        var_info.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO;
        var_info.descriptorSetCount = 1;
        var_info.pDescriptorCounts  = &tex_capacity;

        VkDescriptorSetAllocateInfo alloc_info{};
        alloc_info.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc_info.pNext              = &var_info;
        alloc_info.descriptorPool     = heap_pool;
        alloc_info.descriptorSetCount = 1;
        alloc_info.pSetLayouts        = &heap_layout;
        vk_check(rhi->vtable.vkAllocateDescriptorSets(rhi->device, &alloc_info, &heap_set));
    }

    if (heap_synced_generation == generation) {
        return heap_set;
    }

    Vector<VkWriteDescriptorSet>  writes;
    Vector<VkDescriptorImageInfo> image_infos;
    writes.reserve(entries.size());
    image_infos.reserve(entries.size());

    for (const auto& [_, entry] : entries) {
        uint slot = entry.index;
        if (entry.type == GPUResourceType::TEXTURE || entry.type == GPUResourceType::STORAGE_TEXTURE) {
            if (!entry.texture.valid() || slot >= tex_capacity) continue;
            auto& view = fetch_resource(rhi->views, entry.texture);
            if (view.view == VK_NULL_HANDLE) continue;

            auto& img_info       = image_infos.emplace_back();
            img_info.imageView   = view.view;
            img_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkWriteDescriptorSet w{};
            w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet          = heap_set;
            w.dstBinding      = 2;
            w.dstArrayElement = slot;
            w.descriptorCount = 1;
            w.descriptorType  = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            w.pImageInfo      = &img_info;
            writes.push_back(w);
        } else if (entry.type == GPUResourceType::SAMPLER) {
            if (!entry.sampler.valid() || slot >= 2048u) continue;
            auto& smp = fetch_resource(rhi->samplers, entry.sampler);
            if (smp.sampler == VK_NULL_HANDLE) continue;

            auto& img_info   = image_infos.emplace_back();
            img_info.sampler = smp.sampler;

            VkWriteDescriptorSet w{};
            w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet          = heap_set;
            w.dstBinding      = 0;
            w.dstArrayElement = slot;
            w.descriptorCount = 1;
            w.descriptorType  = VK_DESCRIPTOR_TYPE_SAMPLER;
            w.pImageInfo      = &img_info;
            writes.push_back(w);
        } else {
            continue;
        }

        if (auto hb_it = binding_buffers.find(entry.binding); hb_it != binding_buffers.end() && hb_it->second.mapped) {
            auto* dst = static_cast<uint32_t*>(hb_it->second.mapped) + (slot * 2);
            dst[0]    = slot;
            dst[1]    = 0u;
        }
    }

    if (!writes.empty()) {
        rhi->vtable.vkUpdateDescriptorSets(rhi->device, static_cast<uint>(writes.size()), writes.data(), 0, nullptr);
    }
    heap_synced_generation = generation;
    return heap_set;
}

VkDescriptorSet VulkanResourceTable::get_or_sync_descriptor_set(const VulkanBindGroupLayout& bgl)
{
    auto rhi = get_rhi();
    if (!rhi || !rhi->device || !bgl.valid()) {
        return VK_NULL_HANDLE;
    }

    uintptr_t key = reinterpret_cast<uintptr_t>(bgl.layout);
    auto      it  = cached_sets.find(key);
    if (it == cached_sets.end()) {
        BoundSet bs{};

        HashMap<VkDescriptorType, uint> type_counts;
        uint                            variable_count = 0;
        bool                            has_variable   = false;
        for (const auto& e : bgl.entries) {
            VkDescriptorType dtype = infer_descriptor_type(e);
            uint             cnt   = (e.count == static_cast<GPUIndex32>(~0u)) ? std::min(desc.size, 65536u) : e.count;
            type_counts[dtype] += cnt;
            if (e.count == static_cast<GPUIndex32>(~0u)) {
                has_variable   = true;
                variable_count = cnt;
            }
        }

        Vector<VkDescriptorPoolSize> pool_sizes;
        pool_sizes.reserve(type_counts.size());
        for (const auto& [dtype, cnt] : type_counts) {
            VkDescriptorPoolSize ps{};
            ps.type            = dtype;
            ps.descriptorCount = std::max(cnt, 1u);
            pool_sizes.push_back(ps);
        }

        VkDescriptorPoolCreateInfo pool_info{};
        pool_info.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_info.flags         = bgl.bindless ? VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT : 0;
        pool_info.maxSets       = 1;
        pool_info.poolSizeCount = static_cast<uint>(pool_sizes.size());
        pool_info.pPoolSizes    = pool_sizes.data();
        vk_check(rhi->vtable.vkCreateDescriptorPool(rhi->device, &pool_info, nullptr, &bs.pool));

        VkDescriptorSetVariableDescriptorCountAllocateInfo var_info{};
        var_info.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO;
        var_info.descriptorSetCount = 1;
        var_info.pDescriptorCounts  = &variable_count;

        VkDescriptorSetAllocateInfo alloc_info{};
        alloc_info.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc_info.pNext              = has_variable ? &var_info : nullptr;
        alloc_info.descriptorPool     = bs.pool;
        alloc_info.descriptorSetCount = 1;
        alloc_info.pSetLayouts        = &bgl.layout;
        vk_check(rhi->vtable.vkAllocateDescriptorSets(rhi->device, &alloc_info, &bs.set));

        it = cached_sets.emplace(key, bs).first;
    }

    BoundSet& bs = it->second;
    if (bs.synced_generation == generation) {
        return bs.set;
    }

    Vector<VkWriteDescriptorSet>   writes;
    Vector<VkDescriptorImageInfo>  image_infos;
    Vector<VkDescriptorBufferInfo> buffer_infos;
    writes.reserve(entries.size() + bgl.entries.size());
    image_infos.reserve(entries.size());
    buffer_infos.reserve(entries.size() + bgl.entries.size());

    if (desc.layout.valid()) {
        for (const auto& bgl_entry : bgl.entries) {
            if (bgl_entry.type != GPUResourceType::BUFFER) continue;
            auto& hb       = get_or_create_handle_buffer(bgl_entry.binding.index, desc.size);
            auto& buf_info = buffer_infos.emplace_back();
            buf_info.buffer = hb.buffer;
            buf_info.offset = 0;
            buf_info.range  = VK_WHOLE_SIZE;

            VkWriteDescriptorSet w{};
            w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet          = bs.set;
            w.dstBinding      = bgl_entry.binding.index;
            w.dstArrayElement = 0;
            w.descriptorCount = 1;
            w.descriptorType  = infer_descriptor_type(bgl_entry);
            w.pBufferInfo     = &buf_info;
            writes.push_back(w);
        }
    }

    // Map GPUResourceTable entries onto the target VulkanBindGroupLayout bindings.
    uint single_prefix_count = 0;
    while (single_prefix_count < bgl.entries.size() && bgl.entries[single_prefix_count].count == 1) {
        ++single_prefix_count;
    }

    for (const auto& [_, entry] : entries) {
        if (desc.layout.valid() && binding_buffers.find(entry.binding) != binding_buffers.end()) {
            continue;
        }

        const GPUBindGroupLayoutEntry* target_entry  = nullptr;
        uint                           array_element = 0;

        if (desc.layout.valid()) {
            for (const auto& bgl_entry : bgl.entries) {
                if (bgl_entry.binding.index == entry.binding) {
                    target_entry  = &bgl_entry;
                    array_element = entry.index;
                    break;
                }
            }
            if (!target_entry) continue;
            uint max_cnt = (target_entry->count == static_cast<GPUIndex32>(~0u)) ? std::min(desc.size, 65536u) : target_entry->count;
            if (array_element >= max_cnt) continue;
        } else {
            uint idx = entry.index;
            if (idx < single_prefix_count) {
                target_entry  = &bgl.entries[idx];
                array_element = 0;
            } else if (single_prefix_count < bgl.entries.size()) {
                target_entry  = &bgl.entries[single_prefix_count];
                array_element = idx - single_prefix_count;
                uint max_cnt  = (target_entry->count == static_cast<GPUIndex32>(~0u)) ? std::min(desc.size, 65536u) : target_entry->count;
                if (array_element >= max_cnt) {
                    continue;
                }
            } else {
                continue;
            }
        }

        if (target_entry->type != entry.type) {
            continue;
        }

        VkWriteDescriptorSet w{};
        w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet          = bs.set;
        w.dstBinding      = target_entry->binding.index;
        w.dstArrayElement = array_element;
        w.descriptorCount = 1;
        w.descriptorType  = infer_descriptor_type(*target_entry);

        switch (entry.type) {
            case GPUResourceType::TEXTURE:
            case GPUResourceType::STORAGE_TEXTURE:
            {
                if (!entry.texture.valid()) continue;
                auto& view = fetch_resource(rhi->views, entry.texture);
                if (view.view == VK_NULL_HANDLE) continue;
                auto& img_info       = image_infos.emplace_back();
                img_info.imageView   = view.view;
                img_info.imageLayout = (entry.type == GPUResourceType::STORAGE_TEXTURE)
                                           ? VK_IMAGE_LAYOUT_GENERAL
                                           : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                w.pImageInfo         = &img_info;
                writes.push_back(w);
                break;
            }
            case GPUResourceType::SAMPLER:
            {
                if (!entry.sampler.valid()) continue;
                auto& smp      = fetch_resource(rhi->samplers, entry.sampler);
                if (smp.sampler == VK_NULL_HANDLE) continue;
                auto& img_info = image_infos.emplace_back();
                img_info.sampler = smp.sampler;
                w.pImageInfo     = &img_info;
                writes.push_back(w);
                break;
            }
            case GPUResourceType::BUFFER:
            {
                if (!entry.buffer.buffer.valid()) continue;
                auto& buf       = fetch_resource(rhi->buffers, entry.buffer.buffer);
                if (buf.buffer == VK_NULL_HANDLE) continue;
                auto& buf_info  = buffer_infos.emplace_back();
                buf_info.buffer = buf.buffer;
                buf_info.offset = entry.buffer.offset;
                buf_info.range  = (entry.buffer.size == 0) ? VK_WHOLE_SIZE : entry.buffer.size;
                w.pBufferInfo   = &buf_info;
                writes.push_back(w);
                break;
            }
            default:
                break;
        }
    }

    if (!writes.empty()) {
        rhi->vtable.vkUpdateDescriptorSets(rhi->device, static_cast<uint>(writes.size()), writes.data(), 0, nullptr);
    }
    bs.synced_generation = generation;
    return bs.set;
}
