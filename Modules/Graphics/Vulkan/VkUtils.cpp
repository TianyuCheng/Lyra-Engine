#include "VkUtils.h"

#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>

static Logger logger = create_logger("Vulkan", LogLevel::info);

static VulkanRHI* VK_RHI = nullptr;

void set_rhi(VulkanRHI* instance)
{
    VK_RHI = instance;
}

VulkanRHI* get_rhi()
{
    return VK_RHI;
}

Logger get_logger()
{
    return logger;
}

// clang-format off
CString to_string(VkResult result)
{
    switch (result) {
        case VK_SUCCESS:                        return "[VkResult] Success!";
        case VK_NOT_READY:                      return "[VkResult] ERROR: A fence or query has not yet completed!";
        case VK_TIMEOUT:                        return "[VkResult] ERROR: A wait operation has not completed in the specified time!";
        case VK_EVENT_SET:                      return "[VkResult] ERROR: An event is signaled!";
        case VK_EVENT_RESET:                    return "[VkResult] ERROR: An event is unsignaled!";
        case VK_INCOMPLETE:                     return "[VkResult] ERROR: A return array was too small for the result!";
        case VK_ERROR_OUT_OF_HOST_MEMORY:       return "[VkResult] ERROR: A host memory allocation has failed!";
        case VK_ERROR_OUT_OF_DEVICE_MEMORY:     return "[VkResult] ERROR: A device memory allocation has failed!";
        case VK_ERROR_INITIALIZATION_FAILED:    return "[VkResult] ERROR: Initialization of an object could not be completed for implementation-specific reasons!";
        case VK_ERROR_DEVICE_LOST:              return "[VkResult] ERROR: The logical or physical device has been lost!";
        case VK_ERROR_MEMORY_MAP_FAILED:        return "[VkResult] ERROR: Mapping of a memory object has failed!";
        case VK_ERROR_LAYER_NOT_PRESENT:        return "[VkResult] ERROR: A requested layer is not present or could not be loaded!";
        case VK_ERROR_EXTENSION_NOT_PRESENT:    return "[VkResult] ERROR: A requested extension is not supported!";
        case VK_ERROR_FEATURE_NOT_PRESENT:      return "[VkResult] ERROR: A requested feature is not supported!";
        case VK_ERROR_INCOMPATIBLE_DRIVER:      return "[VkResult] ERROR: The requested version of Vulkan is not supported by the driver or is otherwise incompatible!";
        case VK_ERROR_TOO_MANY_OBJECTS:         return "[VkResult] ERROR: Too many objects of the type have already been created!";
        case VK_ERROR_FORMAT_NOT_SUPPORTED:     return "[VkResult] ERROR: A requested format is not supported on this device!";
        case VK_ERROR_SURFACE_LOST_KHR:         return "[VkResult] ERROR: A surface is no longer available!";
        case VK_SUBOPTIMAL_KHR:                 return "[VkResult] ERROR: A swapchain no longer matches the surface properties exactly, but can still be used!";
        case VK_ERROR_OUT_OF_DATE_KHR:          return "[VkResult] ERROR: A surface has changed in such a way that it is no longer compatible with the swapchain!";
        case VK_ERROR_INCOMPATIBLE_DISPLAY_KHR: return "[VkResult] ERROR: The display used by a swapchain does not use the same presentable image layout!";
        case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR: return "[VkResult] ERROR: The requested window is already connected to a VkSurfaceKHR, or to some other non-Vulkan API!";
        case VK_ERROR_VALIDATION_FAILED_EXT:    return "[VkResult] ERROR: A validation layer found an error!";
        default:                                return "[VkResult] ERROR: UNKNOWN VULKAN ERROR!";
    }
}
// clang-format on

// clang-format off
CString to_string(VkDebugUtilsMessageSeverityFlagBitsEXT severity)
{
    switch (severity) {
        case VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT:        return "Verbose";
        case VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT:           return "Info";
        case VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT:        return "Warning";
        case VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT:          return "Error";
        case VK_DEBUG_UTILS_MESSAGE_SEVERITY_FLAG_BITS_MAX_ENUM_EXT: return "MaxEnum";
    }
    return "Unknown";
}
// clang-format on

// clang-format off
CString to_string(VkDebugUtilsMessageTypeFlagsEXT type)
{
    switch (type) {
        case VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT:        return "General";
        case VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT:     return "Validation";
        case VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT:    return "Performance";
        case VK_DEBUG_UTILS_MESSAGE_TYPE_FLAG_BITS_MAX_ENUM_EXT: return "MaxEnum";
    }
    return "Unknown";
}

bool has_portability_subset(VkPhysicalDevice physicalDevice)
{
    uint extensionCount;
    vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extensionCount, nullptr);
    Vector<VkExtensionProperties> availableExtensions(extensionCount);
    vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extensionCount, availableExtensions.data());
    for (const auto& extension : availableExtensions) {
        if (String(extension.extensionName) == "VK_KHR_portability_subset") {
            return true;
        }
    }
    return false;
}

HashSet<String> get_supported_instance_extensions()
{
    uint count;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr); // get number of extensions
    Vector<VkExtensionProperties> extensions(count);
    vkEnumerateInstanceExtensionProperties(nullptr, &count, extensions.data()); // populate buffer
    HashSet<String> results;
    for (auto& extension : extensions) {
        results.insert(extension.extensionName);
    }
    return results;
}

HashSet<String> get_supported_device_extensions(VkPhysicalDevice device)
{
    uint extensionCount;
    vkEnumerateDeviceExtensionProperties(device, nullptr, &extensionCount, nullptr);

    Vector<VkExtensionProperties> availableExtensions(extensionCount);
    vkEnumerateDeviceExtensionProperties(device, nullptr, &extensionCount, availableExtensions.data());

    HashSet<String> extensions;
    for (const auto& extension : availableExtensions) {
        extensions.emplace(extension.extensionName);
    }
    return extensions;
}

VulkanPhysicalDeviceFeatures query_physical_device_features(VkPhysicalDevice device, const HashSet<String>& supported_extensions)
{
    VulkanPhysicalDeviceFeatures queried{};

    queried.features2.sType              = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    queried.vulkan11.sType               = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    queried.scalar_layout.sType          = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES;
    queried.synchronization2.sType       = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES;
    queried.timeline_semaphore.sType     = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES;
    queried.imageless_framebuffer.sType  = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGELESS_FRAMEBUFFER_FEATURES;
    queried.dynamic_rendering.sType      = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES;
    queried.descriptor_indexing.sType    = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES;
    queried.buffer_device_address.sType  = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES;
    queried.host_query_reset.sType       = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES;
    queried.acceleration_structure.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    queried.raytracing_pipeline.sType    = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;
    queried.ray_query.sType              = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
    queried.maintenance5.sType           = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR;
    queried.depth_clip_control.sType     = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT;

    auto append_feature = [&](void* feature) {
        auto base               = reinterpret_cast<VulkanBase*>(feature);
        base->pNext             = queried.features2.pNext;
        queried.features2.pNext = base;
    };

    append_feature(&queried.vulkan11);
    append_feature(&queried.scalar_layout);
    append_feature(&queried.synchronization2);
    append_feature(&queried.timeline_semaphore);
    append_feature(&queried.imageless_framebuffer);
    append_feature(&queried.dynamic_rendering);

    if (supported_extensions.contains(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME))
        append_feature(&queried.descriptor_indexing);
    if (supported_extensions.contains(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME))
        append_feature(&queried.buffer_device_address);
    if (supported_extensions.contains(VK_EXT_HOST_QUERY_RESET_EXTENSION_NAME))
        append_feature(&queried.host_query_reset);
    if (supported_extensions.contains(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME))
        append_feature(&queried.acceleration_structure);
    if (supported_extensions.contains(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME))
        append_feature(&queried.raytracing_pipeline);
    if (supported_extensions.contains(VK_KHR_RAY_QUERY_EXTENSION_NAME))
        append_feature(&queried.ray_query);
    if (supported_extensions.contains(VK_KHR_MAINTENANCE_5_EXTENSION_NAME))
        append_feature(&queried.maintenance5);
    if (supported_extensions.contains(VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME))
        append_feature(&queried.depth_clip_control);

    vkGetPhysicalDeviceFeatures2(device, &queried.features2);

    // Clear pNext pointers so the returned value struct has no dangling internal pointers.
    queried.features2.pNext              = nullptr;
    queried.vulkan11.pNext               = nullptr;
    queried.scalar_layout.pNext          = nullptr;
    queried.synchronization2.pNext       = nullptr;
    queried.timeline_semaphore.pNext     = nullptr;
    queried.imageless_framebuffer.pNext  = nullptr;
    queried.dynamic_rendering.pNext      = nullptr;
    queried.descriptor_indexing.pNext    = nullptr;
    queried.buffer_device_address.pNext  = nullptr;
    queried.host_query_reset.pNext       = nullptr;
    queried.acceleration_structure.pNext = nullptr;
    queried.raytracing_pipeline.pNext    = nullptr;
    queried.ray_query.pNext              = nullptr;
    queried.maintenance5.pNext           = nullptr;
    queried.depth_clip_control.pNext     = nullptr;

    return queried;
}

GPUSupportedFeatures query_device_supported_features(
    VkPhysicalDevice                          device,
    VkSurfaceKHR                              surface,
    const HashSet<String>&                    supported_extensions,
    const VulkanPhysicalDeviceFeatures&       queried,
    const VkPhysicalDeviceSubgroupProperties* subgroup_props)
{
    GPUSupportedFeatures features{};
    if (device == VK_NULL_HANDLE) {
        return features;
    }

    const auto& device_features = queried.features2.features;

    features.texture_compression_bc   = device_features.textureCompressionBC != VK_FALSE;
    features.texture_compression_astc = device_features.textureCompressionASTC_LDR != VK_FALSE;
    features.texture_compression_etc2 = device_features.textureCompressionETC2 != VK_FALSE;
    features.dual_source_blending     = device_features.dualSrcBlend != VK_FALSE;
    features.clip_distances           = device_features.shaderClipDistance != VK_FALSE;
    features.indirect_first_instance  = device_features.drawIndirectFirstInstance != VK_FALSE;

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

    // Query timestamp_query from timestampValidBits of the selected queue families.
    uint queue_family_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &queue_family_count, nullptr);
    Vector<VkQueueFamilyProperties> queue_families(queue_family_count);
    if (queue_family_count > 0) {
        vkGetPhysicalDeviceQueueFamilyProperties(device, &queue_family_count, queue_families.data());
    }

    QueueFamilyIndices indices = find_queue_family_indices(device, surface);
    if (indices.graphics.has_value() && indices.graphics.value() < queue_families.size()) {
        bool supports_timestamps = queue_families[indices.graphics.value()].timestampValidBits > 0;
        if (indices.compute.has_value() && indices.compute.value() < queue_families.size()) {
            supports_timestamps = supports_timestamps &&
                                  (queue_families[indices.compute.value()].timestampValidBits > 0);
        }
        features.timestamp_query = supports_timestamps;
    }

    // Query format-dependent features from physical device format properties.
    auto supports_optimal_format_features = [&](VkFormat format, VkFormatFeatureFlags required) -> bool {
        VkFormatProperties format_props{};
        vkGetPhysicalDeviceFormatProperties(device, format, &format_props);
        return (format_props.optimalTilingFeatures & required) == required;
    };

    features.bgra8unorm_storage = supports_optimal_format_features(
        VK_FORMAT_B8G8R8A8_UNORM,
        VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT);

    features.depth32float_stencil8 = supports_optimal_format_features(
        VK_FORMAT_D32_SFLOAT_S8_UINT,
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT);

    features.float32_filterable =
        supports_optimal_format_features(VK_FORMAT_R32_SFLOAT, VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) &&
        supports_optimal_format_features(VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) &&
        supports_optimal_format_features(VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT);

    features.float32_blendable =
        supports_optimal_format_features(VK_FORMAT_R32_SFLOAT, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT) &&
        supports_optimal_format_features(VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT) &&
        supports_optimal_format_features(VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT);

    features.rg11b10ufloat_renderable = supports_optimal_format_features(
        VK_FORMAT_B10G11R11_UFLOAT_PACK32,
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT);

    // Query subgroup support from physical device subgroup properties.
    VkPhysicalDeviceSubgroupProperties local_subgroup_props{};
    if (!subgroup_props) {
        local_subgroup_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES;
        VkPhysicalDeviceProperties2 props2{};
        props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        props2.pNext = &local_subgroup_props;
        vkGetPhysicalDeviceProperties2(device, &props2);
        subgroup_props = &local_subgroup_props;
    }
    features.subgroups =
        subgroup_props->subgroupSize > 0 &&
        (subgroup_props->supportedStages & VK_SHADER_STAGE_COMPUTE_BIT) != 0 &&
        (subgroup_props->supportedOperations & VK_SUBGROUP_FEATURE_BASIC_BIT) != 0;

    return features;
}

bool supports_bindless_features(const VkPhysicalDeviceDescriptorIndexingFeatures& features)
{
    return features.shaderSampledImageArrayNonUniformIndexing &&
           features.runtimeDescriptorArray &&
           features.descriptorBindingVariableDescriptorCount &&
           features.descriptorBindingPartiallyBound &&
           features.descriptorBindingSampledImageUpdateAfterBind &&
           features.descriptorBindingStorageBufferUpdateAfterBind &&
           features.descriptorBindingStorageImageUpdateAfterBind &&
           features.descriptorBindingUniformBufferUpdateAfterBind;
}

bool supports_acceleration_structure_features(const HashSet<String>& supported_extensions, const VulkanPhysicalDeviceFeatures& features)
{
    return supported_extensions.contains(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME) &&
           supported_extensions.contains(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
           supported_extensions.contains(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME) &&
           features.buffer_device_address.bufferDeviceAddress &&
           features.acceleration_structure.accelerationStructure;
}

QueueFamilyIndices find_queue_family_indices(VkPhysicalDevice device, VkSurfaceKHR surface)
{
    uint queueFamilyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCount, nullptr);

    Vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCount, queueFamilies.data());

    QueueFamilyIndices indices;

    int i = 0;
    for (const auto& queueFamily : queueFamilies) {
        // check graphics queue family
        if (queueFamily.queueFlags & VK_QUEUE_GRAPHICS_BIT)
            indices.graphics = i;

        // check compute queue family
        if (queueFamily.queueFlags & VK_QUEUE_COMPUTE_BIT)
            indices.compute = i;

        // check transfer queue family
        if (queueFamily.queueFlags & VK_QUEUE_TRANSFER_BIT)
            indices.transfer = i;

        // check present queue family
        if (surface != VK_NULL_HANDLE) {
            VkBool32 presentSupport = false;
            vkGetPhysicalDeviceSurfaceSupportKHR(device, i, surface, &presentSupport);
            if (presentSupport) indices.present = i;
        }

        if (surface != VK_NULL_HANDLE) {
            // check for all queue families
            if (indices.graphics.has_value() &&
                indices.compute.has_value() &&
                indices.present.has_value()) {
                break;
            }
        } else {
            // check for only compute and graphics families
            if (indices.graphics.has_value() &&
                indices.compute.has_value()) {
                break;
            }
        }

        i++;
    }
    return indices;
}

uint infer_texture_row_length(VkFormat format, uint bytes_per_row)
{
    // tightly packed
    if (bytes_per_row == 0) return 0;

    // otherwise convert it to number of texels
    uint texel_size = size_of(format);
    return (bytes_per_row + texel_size - 1) / texel_size;
}

SwapchainSupportDetails query_swapchain_support(VkPhysicalDevice adapter, VkSurfaceKHR surface)
{
    SwapchainSupportDetails details;

    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(adapter, surface, &details.capabilities);

    uint format_count;
    vkGetPhysicalDeviceSurfaceFormatsKHR(adapter, surface, &format_count, nullptr);

    if (format_count != 0) {
        details.formats.resize(format_count);
        vkGetPhysicalDeviceSurfaceFormatsKHR(adapter, surface, &format_count, details.formats.data());
    }

    uint present_mode_count;
    vkGetPhysicalDeviceSurfacePresentModesKHR(adapter, surface, &present_mode_count, nullptr);

    if (present_mode_count != 0) {
        details.present_modes.resize(present_mode_count);
        vkGetPhysicalDeviceSurfacePresentModesKHR(adapter, surface, &present_mode_count, details.present_modes.data());
    }

    return details;
}

VkSurfaceFormatKHR choose_swap_surface_format(const Vector<VkSurfaceFormatKHR>& availableFormats)
{
    for (const auto& availableFormat : availableFormats) {
        if (availableFormat.format == VK_FORMAT_B8G8R8A8_UNORM &&
            availableFormat.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            return availableFormat;
        }
    }
    return availableFormats.at(0);
}

VkPresentModeKHR choose_swap_present_mode(GPUPresentMode mode, const Vector<VkPresentModeKHR>& availablePresentModes)
{
    VkPresentModeKHR desired = vkenum(mode);
    for (const auto& availablePresentMode : availablePresentModes) {
        if (availablePresentMode == desired) {
            return desired;
        }
    }
    return VK_PRESENT_MODE_FIFO_KHR;
}

VkExtent2D choose_swap_extent(const GPUSurfaceDescriptor& desc, const VkSurfaceCapabilitiesKHR& capabilities)
{
    if (capabilities.currentExtent.width != UINT32_MAX) {
        return capabilities.currentExtent;
    }

    // query window size
    uint width, height;
    Window::api()->get_window_size(desc.window, width, height);

    // query window scale
    float fb_xscale, fb_yscale;
    Window::api()->get_framebuffer_scale(desc.window, fb_xscale, fb_yscale);

    VkExtent2D actual_extent;
    actual_extent.width  = static_cast<uint>(width * fb_xscale);
    actual_extent.height = static_cast<uint>(height * fb_yscale);
    actual_extent.width  = std::clamp(actual_extent.width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width);
    actual_extent.height = std::clamp(actual_extent.height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height);
    return actual_extent;
}
