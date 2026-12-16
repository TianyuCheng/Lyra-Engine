#include "VkUtils.h"

static bool is_device_suitable(VkPhysicalDevice device, const Vector<const char*>& requiredExtensions)
{
    auto rhi = get_rhi();

    QueueFamilyIndices indices = find_queue_family_indices(device, rhi->surface);

    if (!indices.graphics.has_value() || (rhi->surface && !indices.present.has_value())) {
        return false;
    }

    auto supported_extensions = get_supported_device_extensions(device);

    for (auto ext : requiredExtensions) {
        if (!supported_extensions.contains(ext)) {
            return false;
        }
    }

    // Validate essential feature bits rather than relying solely on extension names.
    auto queried = query_physical_device_features(device, supported_extensions);
    return queried.timeline_semaphore.timelineSemaphore &&
           queried.dynamic_rendering.dynamicRendering &&
           queried.imageless_framebuffer.imagelessFramebuffer &&
           queried.synchronization2.synchronization2;
}

static int calculate_device_score(VkPhysicalDevice device)
{
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(device, &properties);

    VkPhysicalDeviceFeatures features;
    vkGetPhysicalDeviceFeatures(device, &features);

    int score = 0;

    // feature richness is more important
    uint extension_count;
    vkEnumerateDeviceExtensionProperties(device, nullptr, &extension_count, nullptr);
    Vector<VkExtensionProperties> available_extensions(extension_count);
    vkEnumerateDeviceExtensionProperties(device, nullptr, &extension_count, available_extensions.data());

    auto has_extension = [&](const char* ext_name) {
        for (const auto& ext : available_extensions)
            if (strcmp(ext.extensionName, ext_name) == 0)
                return true;
        return false;
    };

    if (has_extension(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME))
        score += 2000;
    if (has_extension(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && has_extension(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME))
        score += 5000;
    if (features.samplerAnisotropy)
        score += 500;
    if (features.wideLines)
        score += 100;

    // power/performance
    if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
        score += 10000;
    else if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)
        score += 1000;

    VkPhysicalDeviceMemoryProperties mem_properties;
    vkGetPhysicalDeviceMemoryProperties(device, &mem_properties);
    VkDeviceSize local_memory = 0;
    for (uint i = 0; i < mem_properties.memoryHeapCount; i++) {
        if (mem_properties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
            local_memory += mem_properties.memoryHeaps[i].size;
        }
    }
    score += static_cast<int>(local_memory / (1024 * 1024)); // score per MB
    score += properties.limits.maxImageDimension2D / 100;
    return score;
}

static void populate_device_properties(GPUSupportedLimits& limits)
{
    auto rhi = get_rhi();

    const VkPhysicalDeviceLimits& vk_limits = rhi->props.limits;

    // texture dimensions
    limits.max_texture_dimension_1d = vk_limits.maxImageDimension1D;
    limits.max_texture_dimension_2d = vk_limits.maxImageDimension2D;
    limits.max_texture_dimension_3d = vk_limits.maxImageDimension3D;
    limits.max_texture_array_layers = vk_limits.maxImageArrayLayers;

    // descriptor sets and bindings (WebGPU bind groups ~ Vulkan descriptor sets)
    limits.max_bind_groups             = vk_limits.maxBoundDescriptorSets;
    limits.max_bindings_per_bind_group = std::min({
        vk_limits.maxDescriptorSetSamplers,
        vk_limits.maxDescriptorSetUniformBuffers,
        vk_limits.maxDescriptorSetStorageBuffers,
        vk_limits.maxDescriptorSetSampledImages,
        vk_limits.maxDescriptorSetStorageImages,
    });

    // dynamic buffers
    limits.max_dynamic_uniform_buffers_per_pipeline_layout = vk_limits.maxDescriptorSetUniformBuffersDynamic;
    limits.max_dynamic_storage_buffers_per_pipeline_layout = vk_limits.maxDescriptorSetStorageBuffersDynamic;

    // per-shader stage limits
    limits.max_sampled_textures_per_shader_stage = vk_limits.maxPerStageDescriptorSampledImages;
    limits.max_samplers_per_shader_stage         = vk_limits.maxPerStageDescriptorSamplers;
    limits.max_storage_buffers_per_shader_stage  = vk_limits.maxPerStageDescriptorStorageBuffers;
    limits.max_storage_textures_per_shader_stage = vk_limits.maxPerStageDescriptorStorageImages;
    limits.max_uniform_buffers_per_shader_stage  = vk_limits.maxPerStageDescriptorUniformBuffers;

    // buffer sizes and alignment
    limits.max_uniform_buffer_binding_size     = vk_limits.maxUniformBufferRange;
    limits.max_storage_buffer_binding_size     = vk_limits.maxStorageBufferRange;
    limits.min_uniform_buffer_offset_alignment = static_cast<uint>(vk_limits.minUniformBufferOffsetAlignment);
    limits.min_storage_buffer_offset_alignment = static_cast<uint>(vk_limits.minStorageBufferOffsetAlignment);

    // vertex attributes
    limits.max_vertex_buffers             = vk_limits.maxVertexInputBindings;
    limits.max_vertex_attributes          = vk_limits.maxVertexInputAttributes;
    limits.max_vertex_buffer_array_stride = vk_limits.maxVertexInputBindingStride;

    // general buffer size (use storage buffer range as approximation)
    limits.max_buffer_size = vk_limits.maxStorageBufferRange;

    // inter-stage variables (approximation)
    limits.max_inter_stage_shader_variables =
        std::min(
            vk_limits.maxVertexOutputComponents,
            vk_limits.maxFragmentInputComponents) /
        4; // Divide by 4 assuming vec4 components

    // color attachments
    limits.max_color_attachments                 = vk_limits.maxColorAttachments;
    limits.max_color_attachment_bytes_per_sample = 32; // Common max, may need adjustment

    // compute limits
    limits.max_compute_workgroup_storage_size    = vk_limits.maxComputeSharedMemorySize;
    limits.max_compute_invocations_per_workgroup = vk_limits.maxComputeWorkGroupInvocations;
    limits.max_compute_workgroup_size_x          = vk_limits.maxComputeWorkGroupSize[0];
    limits.max_compute_workgroup_size_y          = vk_limits.maxComputeWorkGroupSize[1];
    limits.max_compute_workgroup_size_z          = vk_limits.maxComputeWorkGroupSize[2];
    limits.max_compute_workgroups_per_dimension  = vk_limits.maxComputeWorkGroupCount[0];
}

static void populate_device_properties(GPUProperties& properties)
{
    auto rhi = get_rhi();

    const VkPhysicalDeviceLimits& vk_limits = rhi->props.limits;

    // texture row pitch alignment (buffer image properties)
    properties.texture_row_pitch_alignment = 4; // common minimum, may need device-specific query

    // push constant alignment
    properties.min_uniform_buffer_alignment = static_cast<int>(vk_limits.minUniformBufferOffsetAlignment);

    // subgroup properties (requires VK_KHR_shader_subgroup_extended_types or Vulkan 1.1+)
    if (!rhi->props2.pNext) return;

    // look for subgroup and raytracing pipeline properties in the pNext chain
    const VkPhysicalDeviceSubgroupProperties*              subgroup_props = nullptr;
    const VkPhysicalDeviceRayTracingPipelinePropertiesKHR* rt_props       = nullptr;
    const VkBaseInStructure*                               current        = reinterpret_cast<const VkBaseInStructure*>(rhi->props2.pNext);
    while (current) {
        if (current->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES) {
            subgroup_props = reinterpret_cast<const VkPhysicalDeviceSubgroupProperties*>(current);
        } else if (current->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR) {
            rt_props = reinterpret_cast<const VkPhysicalDeviceRayTracingPipelinePropertiesKHR*>(current);
        }
        current = current->pNext;
    }

    if (subgroup_props) {
        properties.subgroup_max_size = subgroup_props->subgroupSize;
        properties.subgroup_min_size = subgroup_props->subgroupSize; // Vulkan reports fixed size
    }

    if (rt_props) {
        properties.shader_group_handle_size      = rt_props->shaderGroupHandleSize;
        properties.shader_group_handle_alignment = rt_props->shaderGroupHandleAlignment;
        properties.shader_group_base_alignment   = rt_props->shaderGroupBaseAlignment;
        properties.max_ray_recursion_depth       = rt_props->maxRayRecursionDepth;
    }
}

static void populate_device_features(GPUSupportedFeatures& features)
{
    auto rhi                  = get_rhi();
    auto supported_extensions = get_supported_device_extensions(rhi->adapter);
    auto queried              = query_physical_device_features(rhi->adapter, supported_extensions);

    const auto& device_features = queried.features2.features;

    features.texture_compression_bc   = device_features.textureCompressionBC;
    features.texture_compression_astc = device_features.textureCompressionASTC_LDR;
    features.texture_compression_etc2 = device_features.textureCompressionETC2;
    features.dual_source_blending     = device_features.dualSrcBlend;
    features.clip_distances           = device_features.shaderClipDistance;
    features.indirect_first_instance  = device_features.drawIndirectFirstInstance;

    features.bindless =
        supported_extensions.contains(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME) &&
        supports_bindless_features(queried.descriptor_indexing);

    features.acceleration_structure =
        supports_acceleration_structure_features(supported_extensions, queried);

    features.ray_query =
        features.acceleration_structure &&
        supported_extensions.contains(VK_KHR_RAY_QUERY_EXTENSION_NAME) &&
        queried.ray_query.rayQuery;

    features.raytracing_pipeline =
        features.acceleration_structure &&
        supported_extensions.contains(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME) &&
        supported_extensions.contains(VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME) &&
        queried.raytracing_pipeline.rayTracingPipeline;

    features.depth_clip_control =
        supported_extensions.contains(VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME) &&
        queried.depth_clip_control.depthClipControl;

    features.timestamp_query    = true;
    features.bgra8unorm_storage = true;
}

bool api::create_adapter(GPUAdapterProps& adapter, const GPUAdapterDescriptor& descriptor)
{
    auto rhi = get_rhi();

    uint count;
    vk_check(vkEnumeratePhysicalDevices(rhi->instance, &count, nullptr));

    Vector<VkPhysicalDevice> devices(count);
    vk_check(vkEnumeratePhysicalDevices(rhi->instance, &count, devices.data()));

    Vector<const char*> requiredExtensions;
    if (rhi->surface) {
        requiredExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }
    // Essential extensions for a modern renderer
    requiredExtensions.push_back(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
    requiredExtensions.push_back(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
    requiredExtensions.push_back(VK_KHR_MAINTENANCE1_EXTENSION_NAME);
    requiredExtensions.push_back(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
    requiredExtensions.push_back(VK_KHR_IMAGELESS_FRAMEBUFFER_EXTENSION_NAME);

    MultiMap<int, VkPhysicalDevice> candidates;
    for (const auto& device : devices) {
        if (is_device_suitable(device, requiredExtensions)) {
            int score = calculate_device_score(device);
            candidates.insert(std::make_pair(score, device));
        }
    }

    if (candidates.empty()) {
        throw GPUInternalError("Failed to find a suitable GPU!");
    }

    rhi->adapter = candidates.rbegin()->second;

    VkPhysicalDeviceRayTracingPipelinePropertiesKHR rt_props{};
    rt_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;

    VkPhysicalDeviceSubgroupProperties subgroup_props{};
    subgroup_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES;
    if (get_supported_device_extensions(rhi->adapter).contains(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME)) {
        subgroup_props.pNext = &rt_props;
    }

    rhi->props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    rhi->props2.pNext = &subgroup_props;

    // query some basic properties
    vkGetPhysicalDeviceProperties(rhi->adapter, &rhi->props);
    vkGetPhysicalDeviceProperties2(rhi->adapter, &rhi->props2);

    adapter.info.device       = rhi->props.deviceName;
    adapter.info.description  = rhi->props.deviceName;
    adapter.info.vendor       = "Vulkan";
    adapter.info.architecture = "Vulkan";

    populate_device_properties(adapter.limits);
    populate_device_properties(adapter.properties);
    populate_device_features(adapter.features);

    rhi->props2.pNext = nullptr;

    return true;
}

void api::delete_adapter()
{
    // Vulkan Physical Device does not need to be deleted
}
