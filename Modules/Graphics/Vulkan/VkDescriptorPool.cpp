#include "VkUtils.h"

struct DescriptorObjects
{
    List<VkDescriptorBufferInfo>                       buffers;
    List<VkDescriptorImageInfo>                        images;
    List<VkWriteDescriptorSetAccelerationStructureKHR> as_writes;
    List<VkAccelerationStructureKHR>                   as_handles;
};

static HashMap<VkDescriptorType, uint> compute_layout_descriptor_counts(const VulkanBindGroupLayout& layout)
{
    HashMap<VkDescriptorType, uint> counts;
    for (const auto& entry : layout.entries) {
        if (entry.count == static_cast<GPUIndex32>(~0u)) {
            get_logger()->error("Unbounded bindless layout (count == ~0u) cannot be allocated from GPUBindGroupHeap; use GPUResourceTable instead.");
            assert(false && "Unbounded bindless layout must use GPUResourceTable, not GPUBindGroupHeap!");
            throw std::invalid_argument("Unbounded bindless layout must use GPUResourceTable!");
        }

        auto it = layout.binding_types.find(entry.binding.index);
        if (it == layout.binding_types.end()) {
            continue;
        }
        counts[it->second] += std::max(entry.count, 1u);
    }
    return counts;
}

static bool page_can_fit(const VulkanDescriptorPool::PoolPage& page, const HashMap<VkDescriptorType, uint>& required_per_set, uint set_count)
{
    if (page.used_sets + set_count > page.max_sets) {
        return false;
    }

    for (const auto& [dtype, per_set_cnt] : required_per_set) {
        const uint need   = per_set_cnt * set_count;
        auto       max_it = page.max_counts.find(dtype);
        if (max_it == page.max_counts.end()) {
            return false;
        }
        auto       used_it = page.used_counts.find(dtype);
        const uint used    = (used_it != page.used_counts.end()) ? used_it->second : 0u;
        if (used + need > max_it->second) {
            return false;
        }
    }
    return true;
}

static void record_page_allocation(VulkanDescriptorPool::PoolPage& page, const HashMap<VkDescriptorType, uint>& required_per_set, uint set_count)
{
    page.used_sets += set_count;
    for (const auto& [dtype, per_set_cnt] : required_per_set) {
        page.used_counts[dtype] += per_set_cnt * set_count;
    }
}

void VulkanDescriptorPool::destroy()
{
    for (auto& page : pages)
        delete_descriptor_pool(page.pool);
    pages.clear();
    poolindex = 0;
}

void VulkanDescriptorPool::reset()
{
    poolindex = 0;

    for (auto& page : pages) {
        page.used_sets = 0;
        for (auto& [dtype, count] : page.used_counts)
            count = 0;
        reset_descriptor_pool(page.pool);
    }
}

uint VulkanDescriptorPool::create_page(const HashMap<VkDescriptorType, uint>& required_per_set, uint set_count)
{
    auto rhi = get_rhi();

    const uint page_cap = std::max(desc.page_size, 1u);
    const uint max_sets = std::max(page_cap, set_count);

    // Baseline capacities for common descriptor types so a single pool page can serve
    // heterogeneous regular layouts, scaled up to match any layout's actual array counts.
    static constexpr VkDescriptorType baseline_types[] = {
        VK_DESCRIPTOR_TYPE_SAMPLER,
        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC,
        VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
    };

    HashMap<VkDescriptorType, uint> type_capacities;
    for (VkDescriptorType dtype : baseline_types) {
        if (!rhi->features.acceleration_structure && dtype == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)
            continue;
        type_capacities[dtype] = max_sets;
    }

    for (const auto& [dtype, per_set_cnt] : required_per_set) {
        const uint needed = per_set_cnt * max_sets;
        auto&      cap    = type_capacities[dtype];
        if (cap < needed) {
            cap = needed;
        }
    }

    PoolPage page{};
    page.max_sets   = max_sets;
    page.max_counts = type_capacities;
    page.pool       = create_descriptor_pool(max_sets, type_capacities, rhi->features.bindless);

    pages.push_back(std::move(page));
    return static_cast<uint>(pages.size() - 1);
}

uint VulkanDescriptorPool::find_or_create_page(const HashMap<VkDescriptorType, uint>& required_per_set, uint set_count)
{
    for (uint i = poolindex; i < static_cast<uint>(pages.size()); ++i) {
        if (page_can_fit(pages[i], required_per_set, set_count)) {
            return i;
        }
    }

    return create_page(required_per_set, set_count);
}

VkDescriptorSet VulkanDescriptorPool::allocate(const VulkanBindGroupLayout& layout)
{
    auto sets = allocate_batch(layout, 1);
    return sets.empty() ? VK_NULL_HANDLE : sets[0];
}

Vector<VkDescriptorSet> VulkanDescriptorPool::allocate_batch(const VulkanBindGroupLayout& layout, uint set_count)
{
    if (set_count == 0) {
        return {};
    }

    auto rhi              = get_rhi();
    auto required_per_set = compute_layout_descriptor_counts(layout);

    poolindex = find_or_create_page(required_per_set, set_count);

    Vector<VkDescriptorSetLayout> layouts(set_count, layout.layout);
    Vector<VkDescriptorSet>       descriptors(set_count, VK_NULL_HANDLE);

    auto alloc_info               = VkDescriptorSetAllocateInfo{};
    alloc_info.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    alloc_info.descriptorPool     = pages.at(poolindex).pool;
    alloc_info.descriptorSetCount = set_count;
    alloc_info.pSetLayouts        = layouts.data();

    VkResult alloc_res = rhi->vtable.vkAllocateDescriptorSets(rhi->device, &alloc_info, descriptors.data());
    if (alloc_res == VK_ERROR_OUT_OF_POOL_MEMORY || alloc_res == VK_ERROR_FRAGMENTED_POOL) {
        poolindex                 = create_page(required_per_set, set_count);
        alloc_info.descriptorPool = pages.at(poolindex).pool;
        alloc_res                 = rhi->vtable.vkAllocateDescriptorSets(rhi->device, &alloc_info, descriptors.data());
    }
    vk_check(alloc_res);

    record_page_allocation(pages.at(poolindex), required_per_set, set_count);
    return descriptors;
}

void fill_descriptor_write(VkWriteDescriptorSet& write, DescriptorObjects& objects, VkDescriptorSet descriptor, const VulkanBindGroupLayout& layout, const GPUBindGroupEntry& entry)
{
    auto rhi = get_rhi();

    auto it = layout.binding_types.find(entry.binding);
    if (it == layout.binding_types.end()) {
        get_logger()->error("Binding index {} not found in bind group layout!", entry.binding);
        throw std::out_of_range("Binding index not found in bind group layout!");
    }

    write                  = {};
    write.sType            = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.descriptorCount  = 1;
    write.descriptorType   = it->second;
    write.dstArrayElement  = entry.index;
    write.dstBinding       = entry.binding;
    write.dstSet           = descriptor;
    write.pBufferInfo      = nullptr;
    write.pImageInfo       = nullptr;
    write.pTexelBufferView = nullptr;
    write.pNext            = nullptr;

    switch (entry.type) {
        case GPUResourceType::BUFFER:
        {
            objects.buffers.emplace_front();
            auto& buffer      = objects.buffers.front();
            buffer.buffer     = fetch_resource(rhi->buffers, entry.buffer.buffer).buffer;
            buffer.offset     = entry.buffer.offset;
            buffer.range      = entry.buffer.size == 0 ? VK_WHOLE_SIZE : entry.buffer.size;
            write.pBufferInfo = &buffer;
            break;
        }
        case GPUResourceType::SAMPLER:
        {
            objects.images.emplace_front();
            auto& sampler       = objects.images.front();
            sampler.imageView   = VK_NULL_HANDLE;
            sampler.imageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            sampler.sampler     = fetch_resource(rhi->samplers, entry.sampler).sampler;
            write.pImageInfo    = &sampler;
            break;
        }
        case GPUResourceType::TEXTURE:
        {
            objects.images.emplace_front();
            auto& image       = objects.images.front();
            image.imageView   = fetch_resource(rhi->views, entry.texture).view;
            image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            image.sampler     = VK_NULL_HANDLE;
            write.pImageInfo  = &image;
            break;
        }
        case GPUResourceType::STORAGE_TEXTURE:
        {
            objects.images.emplace_front();
            auto& image       = objects.images.front();
            image.imageView   = fetch_resource(rhi->views, entry.texture).view;
            image.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            image.sampler     = VK_NULL_HANDLE;
            write.pImageInfo  = &image;
            break;
        }
        case GPUResourceType::ACCELERATION_STRUCTURE:
        {
            objects.as_handles.emplace_front();
            auto& handle = objects.as_handles.front();
            handle       = fetch_resource(rhi->tlases, entry.tlas).tlas;

            objects.as_writes.emplace_front();
            auto& as_write                      = objects.as_writes.front();
            as_write.sType                      = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
            as_write.pNext                      = nullptr;
            as_write.accelerationStructureCount = 1;
            as_write.pAccelerationStructures    = &handle;

            write.pNext = &as_write;
            break;
        }
    }
}

GPUBindGroupHandle create_bind_group(const GPUBindGroupDescriptor& desc)
{
    assert(desc.heap.valid() && "Failed to create bind group (because bind group heap is invalid!)");

    auto  rhi    = get_rhi();
    auto& heap   = fetch_resource(rhi->descriptor_pools, desc.heap);
    auto& layout = fetch_resource(rhi->bind_group_layouts, desc.layout);

    // allocate descriptor set
    auto descriptor = heap.allocate(layout);

    // prepare descriptor writes
    DescriptorObjects            objects;
    Vector<VkWriteDescriptorSet> writes;
    for (auto& entry : desc.entries) {
        writes.push_back(VkWriteDescriptorSet{});
        fill_descriptor_write(writes.back(), objects, descriptor, layout, entry);
    }

    // update descriptor sets
    rhi->vtable.vkUpdateDescriptorSets(rhi->device, static_cast<uint>(writes.size()), writes.data(), 0, nullptr);

    // directly cast descriptor set to bind group handle for
    // 1. faster access (avoid indirection to vector)
    // 2. minimal storage (no need to store descriptors in RHI backend)
    // once descriptor set is created, it is never changed for rest of its life
    auto handle = as_type<ulong>(descriptor);
    return GPUBindGroupHandle(handle);
}

VkDescriptorPool create_descriptor_pool(uint max_sets, const HashMap<VkDescriptorType, uint>& type_capacities, bool update_after_bind)
{
    auto rhi = get_rhi();

    Vector<VkDescriptorPoolSize> pool_sizes;
    pool_sizes.reserve(type_capacities.size());
    for (const auto& [dtype, count] : type_capacities) {
        if (count == 0) continue;
        if (!rhi->features.acceleration_structure && dtype == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)
            continue;

        auto pool_size            = VkDescriptorPoolSize{};
        pool_size.type            = dtype;
        pool_size.descriptorCount = count;
        pool_sizes.push_back(pool_size);
    }

    // allocate a new descriptor pool
    auto create_info          = VkDescriptorPoolCreateInfo{};
    create_info.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    create_info.poolSizeCount = static_cast<uint>(pool_sizes.size());
    create_info.pPoolSizes    = pool_sizes.data();
    create_info.maxSets       = max_sets;
    create_info.flags         = update_after_bind ? VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT : 0;

    VkDescriptorPool pool;
    vk_check(rhi->vtable.vkCreateDescriptorPool(rhi->device, &create_info, nullptr, &pool));
    return pool;
}

void reset_descriptor_pool(VkDescriptorPool pool)
{
    auto rhi = get_rhi();
    vk_check(rhi->vtable.vkResetDescriptorPool(rhi->device, pool, VkDescriptorPoolResetFlags(0)));
}

void delete_descriptor_pool(VkDescriptorPool pool)
{
    if (pool == VK_NULL_HANDLE) return;

    auto rhi = get_rhi();
    if (rhi && rhi->device) {
        rhi->vtable.vkDestroyDescriptorPool(rhi->device, pool, nullptr);
    }
}
