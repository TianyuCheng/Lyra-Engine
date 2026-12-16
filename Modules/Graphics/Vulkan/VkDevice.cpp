#include "VkUtils.h"

#define VK_LOAD(HANDLE, FUNC)                                                             \
    {                                                                                     \
        (HANDLE)->vtable.FUNC = (PFN_##FUNC)vkGetDeviceProcAddr((HANDLE)->device, #FUNC); \
        assert((HANDLE)->vtable.FUNC && "Failed to load device function " #FUNC);         \
    }

bool is_supported(const Vector<CString>& extensions, CString name)
{
    for (auto& extension : extensions)
        if (strcmp(extension, name) == 0)
            return true;
    return false;
}

bool is_requested(GPUFeatureNames features, GPUFeatureName feature)
{
    return std::find(features.begin(), features.end(), feature) != features.end();
}

void create_allocator(VulkanRHI* rhi, bool enable_buffer_device_address)
{
    VmaAllocatorCreateInfo allocator_info = {};
    allocator_info.instance               = rhi->instance;
    allocator_info.physicalDevice         = rhi->adapter;
    allocator_info.device                 = rhi->device;
    allocator_info.vulkanApiVersion       = VK_API_VERSION_1_3;
    allocator_info.flags                  = 0;

    // enable buffer device address capability for vma allocator
    if (enable_buffer_device_address)
        allocator_info.flags |= VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;

    VmaVulkanFunctions vulkan_functions = {};
    vmaImportVulkanFunctionsFromVolk(&allocator_info, &vulkan_functions);
    allocator_info.pVulkanFunctions = &vulkan_functions;

    vk_check(vmaCreateAllocator(&allocator_info, &rhi->alloc));
}

bool api::create_device(const GPUDeviceDescriptor& desc)
{
    auto logger = get_logger();

    auto rhi = get_rhi();

    Vector<CString> device_extensions   = {};
    Vector<CString> debugger_extensions = {};
    Vector<CString> validation_layers   = {};

    // Stage 1: Query actual physical device extensions and feature bits via vkGetPhysicalDeviceFeatures2.
    auto supported_extensions = get_supported_device_extensions(rhi->adapter);
    auto supported            = query_physical_device_features(rhi->adapter, supported_extensions);

    // Stage 2: Negotiate engine-requested features against device-supported features.
    if (!supported.synchronization2.synchronization2 ||
        !supported.timeline_semaphore.timelineSemaphore ||
        !supported.imageless_framebuffer.imagelessFramebuffer ||
        !supported.dynamic_rendering.dynamicRendering) {
        logger->error("Vulkan Render Backend: Physical device lacks required synchronization/rendering feature bits!");
        return false;
    }

    const bool bindless_requested            = is_requested(desc.features, GPUFeatureName::BINDLESS);
    const bool as_requested                  = is_requested(desc.features, GPUFeatureName::ACCELERATION_STRUCTURE) ||
                                               is_requested(desc.features, GPUFeatureName::RAY_QUERY) ||
                                               is_requested(desc.features, GPUFeatureName::RAYTRACING_PIPELINE);
    const bool ray_query_requested           = is_requested(desc.features, GPUFeatureName::RAY_QUERY);
    const bool raytracing_pipeline_requested = is_requested(desc.features, GPUFeatureName::RAYTRACING_PIPELINE);
    const bool depth_clip_control_requested  = is_requested(desc.features, GPUFeatureName::DEPTH_CLIP_CONTROL);

    const bool bindless_supported =
        supported_extensions.contains(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME) &&
        supports_bindless_features(supported.descriptor_indexing);
    const bool as_supported =
        supports_acceleration_structure_features(supported_extensions, supported);
    const bool ray_query_supported =
        as_supported &&
        supported_extensions.contains(VK_KHR_RAY_QUERY_EXTENSION_NAME) &&
        supported.ray_query.rayQuery;
    const bool raytracing_pipeline_supported =
        as_supported &&
        supported_extensions.contains(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME) &&
        supported_extensions.contains(VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME) &&
        supported.raytracing_pipeline.rayTracingPipeline;
    const bool depth_clip_control_supported =
        supported_extensions.contains(VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME) &&
        supported.depth_clip_control.depthClipControl;

    if (bindless_requested && !bindless_supported) {
        logger->error("Vulkan Render Backend: Requested BINDLESS feature is not supported by physical device!");
        return false;
    }
    if (as_requested && !as_supported) {
        logger->error("Vulkan Render Backend: Requested ACCELERATION_STRUCTURE feature is not supported by physical device!");
        return false;
    }
    if (ray_query_requested && !ray_query_supported) {
        logger->error("Vulkan Render Backend: Requested RAY_QUERY feature is not supported by physical device!");
        return false;
    }
    if (raytracing_pipeline_requested && !raytracing_pipeline_supported) {
        logger->error("Vulkan Render Backend: Requested RAYTRACING_PIPELINE feature is not supported by physical device!");
        return false;
    }
    if (depth_clip_control_requested && !depth_clip_control_supported) {
        logger->error("Vulkan Render Backend: Requested DEPTH_CLIP_CONTROL feature is not supported by physical device!");
        return false;
    }

    rhi->features                          = GPUSupportedFeatures{};
    rhi->features.bindless                 = bindless_supported;
    rhi->features.acceleration_structure   = as_requested && as_supported;
    rhi->features.ray_query                = ray_query_requested && ray_query_supported;
    rhi->features.raytracing_pipeline      = raytracing_pipeline_requested && raytracing_pipeline_supported;
    rhi->features.depth_clip_control       = depth_clip_control_requested && depth_clip_control_supported;
    rhi->features.texture_compression_bc   = supported.features2.features.textureCompressionBC;
    rhi->features.texture_compression_astc = supported.features2.features.textureCompressionASTC_LDR;
    rhi->features.texture_compression_etc2 = supported.features2.features.textureCompressionETC2;
    rhi->features.dual_source_blending     = supported.features2.features.dualSrcBlend;
    rhi->features.clip_distances           = supported.features2.features.shaderClipDistance;
    rhi->features.indirect_first_instance  = supported.features2.features.drawIndirectFirstInstance;
    rhi->features.timestamp_query          = true;
    rhi->features.bgra8unorm_storage       = true;

    const bool enable_host_query_reset =
        rhi->features.acceleration_structure &&
        supported_extensions.contains(VK_EXT_HOST_QUERY_RESET_EXTENSION_NAME) &&
        supported.host_query_reset.hostQueryReset;
    const bool enable_maintenance5 =
        supported_extensions.contains(VK_KHR_MAINTENANCE_5_EXTENSION_NAME) &&
        supported.maintenance5.maintenance5;

    // add validation layer
    if (rhi->rhiflags.contains(RHIFlag::VALIDATION)) {
        validation_layers.push_back(LUNARG_VALIDATION_LAYER_NAME);
    }

    // add debug utils extension
    if (rhi->rhiflags.contains(RHIFlag::DEBUG)) {
        debugger_extensions.push_back(VK_EXT_DEBUG_MARKER_EXTENSION_NAME);
    }

    // Stage 3: Enable only confirmed supported extensions and feature bits.
    if (has_portability_subset(rhi->adapter)) {
        device_extensions.push_back(KHR_PORTABILITY_EXTENSION_NAME);
    }

    // always loaded extensions
    device_extensions.push_back(VK_KHR_MAINTENANCE1_EXTENSION_NAME);
    if (supported_extensions.contains(VK_KHR_MAINTENANCE_2_EXTENSION_NAME))
        device_extensions.push_back(VK_KHR_MAINTENANCE_2_EXTENSION_NAME);
    if (supported_extensions.contains(VK_KHR_MAINTENANCE_3_EXTENSION_NAME))
        device_extensions.push_back(VK_KHR_MAINTENANCE_3_EXTENSION_NAME);
    device_extensions.push_back(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);

    // load swapchain extensions
    if (rhi->surface) {
        device_extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }

    // load bindless extensions
    if (rhi->features.bindless)
        device_extensions.push_back(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME);

    // load acceleration structure / raytracing extensions
    if (rhi->features.acceleration_structure) {
        device_extensions.push_back(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME);
        device_extensions.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
        if (supported_extensions.contains(VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME))
            device_extensions.push_back(VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME);
        device_extensions.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
    }
    if (rhi->features.ray_query) {
        device_extensions.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
    }
    if (rhi->features.raytracing_pipeline) {
        device_extensions.push_back(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
        device_extensions.push_back(VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME);
    }
    if (rhi->features.depth_clip_control) {
        device_extensions.push_back(VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME);
    }

    // core features intersected with supported physical device features
    VkPhysicalDeviceFeatures2 features           = {};
    features.sType                               = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features.pNext                               = nullptr;
    features.features.shaderInt64                = supported.features2.features.shaderInt64;
    features.features.multiDrawIndirect          = supported.features2.features.multiDrawIndirect;
    features.features.fillModeNonSolid           = supported.features2.features.fillModeNonSolid;
    features.features.imageCubeArray             = supported.features2.features.imageCubeArray;
    features.features.samplerAnisotropy          = supported.features2.features.samplerAnisotropy;
    features.features.textureCompressionBC       = supported.features2.features.textureCompressionBC;
    features.features.textureCompressionASTC_LDR = supported.features2.features.textureCompressionASTC_LDR;
    features.features.textureCompressionETC2     = supported.features2.features.textureCompressionETC2;
    features.features.dualSrcBlend               = supported.features2.features.dualSrcBlend;
    features.features.shaderClipDistance         = supported.features2.features.shaderClipDistance;
    features.features.drawIndirectFirstInstance  = supported.features2.features.drawIndirectFirstInstance;

    // append to features linked list
    auto append_feature = [&](VulkanBase* feature) {
        feature->pNext = features.pNext;
        features.pNext = feature;
    };

    // vulkan 1.1 features: shader draw parameters
    auto vulkan11_features                 = VkPhysicalDeviceVulkan11Features{};
    vulkan11_features.sType                = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    vulkan11_features.shaderDrawParameters = supported.vulkan11.shaderDrawParameters;
    append_feature((VulkanBase*)&vulkan11_features);

    auto scalar_layout              = VkPhysicalDeviceScalarBlockLayoutFeatures{};
    scalar_layout.sType             = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES;
    scalar_layout.scalarBlockLayout = supported.scalar_layout.scalarBlockLayout;
    append_feature((VulkanBase*)&scalar_layout);

    // synchronization2: support vkQueueSubmit2
    auto synchronization2             = VkPhysicalDeviceSynchronization2Features{};
    synchronization2.sType            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES;
    synchronization2.synchronization2 = VK_TRUE;
    append_feature((VulkanBase*)&synchronization2);

    // timeline semaphores (essential: used to support unified GPU/CPU fence)
    auto timeline_semaphore = VkPhysicalDeviceTimelineSemaphoreFeatures{};
    device_extensions.push_back(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
    timeline_semaphore.sType             = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES;
    timeline_semaphore.pNext             = nullptr;
    timeline_semaphore.timelineSemaphore = VK_TRUE;
    append_feature((VulkanBase*)&timeline_semaphore);

    // imageless framebuffer (essential: used to support detached framebuffer)
    auto imageless_framebuffer = VkPhysicalDeviceImagelessFramebufferFeatures{};
    device_extensions.push_back(VK_KHR_IMAGELESS_FRAMEBUFFER_EXTENSION_NAME);
    imageless_framebuffer.sType                = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGELESS_FRAMEBUFFER_FEATURES;
    imageless_framebuffer.pNext                = nullptr;
    imageless_framebuffer.imagelessFramebuffer = VK_TRUE;
    append_feature((VulkanBase*)&imageless_framebuffer);

    // dynamic rendering (essential: used to support rendering without render pass)
    auto dynamic_rendering = VkPhysicalDeviceDynamicRenderingFeatures{};
    device_extensions.push_back(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
    dynamic_rendering.sType            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES;
    dynamic_rendering.pNext            = nullptr;
    dynamic_rendering.dynamicRendering = VK_TRUE;
    append_feature((VulkanBase*)&dynamic_rendering);

    // optional: used to support bindless descriptors
    auto descriptor_indexing = VkPhysicalDeviceDescriptorIndexingFeatures{};
    if (rhi->features.bindless) {
        descriptor_indexing.sType                                         = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES;
        descriptor_indexing.pNext                                         = nullptr;
        descriptor_indexing.shaderSampledImageArrayNonUniformIndexing     = supported.descriptor_indexing.shaderSampledImageArrayNonUniformIndexing;
        descriptor_indexing.runtimeDescriptorArray                        = supported.descriptor_indexing.runtimeDescriptorArray;
        descriptor_indexing.descriptorBindingVariableDescriptorCount      = supported.descriptor_indexing.descriptorBindingVariableDescriptorCount;
        descriptor_indexing.descriptorBindingPartiallyBound               = supported.descriptor_indexing.descriptorBindingPartiallyBound;
        descriptor_indexing.descriptorBindingSampledImageUpdateAfterBind  = supported.descriptor_indexing.descriptorBindingSampledImageUpdateAfterBind;
        descriptor_indexing.descriptorBindingStorageBufferUpdateAfterBind = supported.descriptor_indexing.descriptorBindingStorageBufferUpdateAfterBind;
        descriptor_indexing.descriptorBindingStorageImageUpdateAfterBind  = supported.descriptor_indexing.descriptorBindingStorageImageUpdateAfterBind;
        descriptor_indexing.descriptorBindingUniformBufferUpdateAfterBind = supported.descriptor_indexing.descriptorBindingUniformBufferUpdateAfterBind;
        append_feature((VulkanBase*)&descriptor_indexing);
    }

    // optional: used to get device address for acceleration structure / SBT buffers
    auto buffer_device_address = VkPhysicalDeviceBufferDeviceAddressFeatures{};
    if (rhi->features.acceleration_structure) {
        buffer_device_address.sType               = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES;
        buffer_device_address.pNext               = nullptr;
        buffer_device_address.bufferDeviceAddress = VK_TRUE;
        append_feature((VulkanBase*)&buffer_device_address);
    }

    // optional: used for host query reset in raytracing
    auto host_query_reset = VkPhysicalDeviceHostQueryResetFeatures{};
    if (enable_host_query_reset) {
        device_extensions.push_back(VK_EXT_HOST_QUERY_RESET_EXTENSION_NAME);
        host_query_reset.sType          = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES;
        host_query_reset.pNext          = nullptr;
        host_query_reset.hostQueryReset = VK_TRUE;
        append_feature((VulkanBase*)&host_query_reset);
    }

    // optional: used to support bvh building
    auto acceleration_structure = VkPhysicalDeviceAccelerationStructureFeaturesKHR{};
    if (rhi->features.acceleration_structure) {
        acceleration_structure.sType                 = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
        acceleration_structure.pNext                 = nullptr;
        acceleration_structure.accelerationStructure = VK_TRUE;
        append_feature((VulkanBase*)&acceleration_structure);
    }

    // optional: used to raytracing pipelines
    auto raytracing_pipeline = VkPhysicalDeviceRayTracingPipelineFeaturesKHR{};
    if (rhi->features.raytracing_pipeline) {
        raytracing_pipeline.sType                        = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;
        raytracing_pipeline.pNext                        = nullptr;
        raytracing_pipeline.rayTracingPipeline           = VK_TRUE;
        raytracing_pipeline.rayTraversalPrimitiveCulling = supported.raytracing_pipeline.rayTraversalPrimitiveCulling;
        append_feature((VulkanBase*)&raytracing_pipeline);
    }

    // optional: used to ray query in other shader types.
    auto ray_query = VkPhysicalDeviceRayQueryFeaturesKHR{};
    if (rhi->features.ray_query) {
        ray_query.sType    = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
        ray_query.pNext    = nullptr;
        ray_query.rayQuery = VK_TRUE;
        append_feature((VulkanBase*)&ray_query);
    }

    // optional: used to support depth clip control
    auto depth_clip_control = VkPhysicalDeviceDepthClipControlFeaturesEXT{};
    if (rhi->features.depth_clip_control) {
        depth_clip_control.sType            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT;
        depth_clip_control.pNext            = nullptr;
        depth_clip_control.depthClipControl = VK_TRUE;
        append_feature((VulkanBase*)&depth_clip_control);
    }

    // optional: used to support sized index buffer binding (vkCmdBindIndexBuffer2KHR)
    auto maintenance5 = VkPhysicalDeviceMaintenance5FeaturesKHR{};
    if (enable_maintenance5) {
        device_extensions.push_back(VK_KHR_MAINTENANCE_5_EXTENSION_NAME);
        maintenance5.sType        = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR;
        maintenance5.pNext        = nullptr;
        maintenance5.maintenance5 = VK_TRUE;
        append_feature((VulkanBase*)&maintenance5);
    }

    // logger
    if (!device_extensions.empty()) {
        logger->debug("Create VkDevice with extensions:");
        for (const auto& extension : device_extensions) {
            logger->trace("- {}", extension);
        }
    }
    if (!debugger_extensions.empty()) {
        logger->debug("Create VkDevice with debug extensions:");
        for (const auto& extension : debugger_extensions) {
            logger->debug("- {}", extension);
        }
    }
    if (!validation_layers.empty()) {
        logger->debug("Create VkDevice with validation layers:");
        for (const auto& layer : validation_layers) {
            logger->debug("- {}", layer);
        }
    }

    // check availability of extensions
    uint unsatisfied_extension_count = 0;
    for (auto& extension : device_extensions) {
        auto ext = String(extension);
        if (supported_extensions.find(ext) == supported_extensions.end()) {
            logger->error("VkDevice Extension <" + ext + "> is not supported!");
            unsatisfied_extension_count++;
        }
    }
    if (unsatisfied_extension_count) {
        logger->error("Vulkan Render Backend: Missing required device extensions!");
        return false;
    }

    // update queue family indices
    auto queue_family_indices = find_queue_family_indices(rhi->adapter, rhi->surface);

    // uniquify queue family indices
    HashSet<uint> unique_queue_families;
    if (queue_family_indices.compute.has_value()) unique_queue_families.insert(queue_family_indices.compute.value());
    if (queue_family_indices.graphics.has_value()) unique_queue_families.insert(queue_family_indices.graphics.value());
    if (queue_family_indices.present.has_value()) unique_queue_families.insert(queue_family_indices.present.value());
    if (queue_family_indices.transfer.has_value()) unique_queue_families.insert(queue_family_indices.transfer.value());

    // prepare queue infos
    float queue_priority     = 1.0f;
    auto  queue_create_infos = Vector<VkDeviceQueueCreateInfo>{};
    for (uint index : unique_queue_families) {
        VkDeviceQueueCreateInfo queue_create_info = {};
        queue_create_info.sType                   = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queue_create_info.queueFamilyIndex        = index;
        queue_create_info.queueCount              = 1;
        queue_create_info.pQueuePriorities        = &queue_priority;
        queue_create_infos.push_back(queue_create_info);
    }

    // prepare device info
    VkDeviceCreateInfo create_info      = {};
    create_info.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    create_info.pQueueCreateInfos       = queue_create_infos.data();
    create_info.queueCreateInfoCount    = static_cast<uint>(queue_create_infos.size());
    create_info.pEnabledFeatures        = nullptr;
    create_info.enabledExtensionCount   = static_cast<uint>(device_extensions.size());
    create_info.ppEnabledExtensionNames = device_extensions.data();
    create_info.pNext                   = &features;
    create_info.enabledLayerCount       = 0;

    // enable validation if needed
    if (rhi->rhiflags.contains(RHIFlag::VALIDATION)) {
        create_info.enabledLayerCount   = static_cast<uint>(validation_layers.size());
        create_info.ppEnabledLayerNames = validation_layers.data();
    }

    // create logical device
    vk_check(vkCreateDevice(rhi->adapter, &create_info, nullptr, &rhi->device));
    rhi->queues = queue_family_indices;

    // load necessary functions
    volkLoadDeviceTable(&rhi->vtable, rhi->device);

    // load necessary functions
    VK_LOAD(rhi, vkQueueSubmit2KHR);
    VK_LOAD(rhi, vkCmdPipelineBarrier2KHR);

    // load swapchain functions
    // https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_swapchain.html
    if (is_supported(device_extensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
        VK_LOAD(rhi, vkCreateSwapchainKHR);
        VK_LOAD(rhi, vkDestroySwapchainKHR);
        VK_LOAD(rhi, vkGetSwapchainImagesKHR);
        VK_LOAD(rhi, vkAcquireNextImageKHR);
        VK_LOAD(rhi, vkQueuePresentKHR);
    }

    // load dynamic rendering functions
    // https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_dynamic_rendering.html
    if (is_supported(device_extensions, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME)) {
        VK_LOAD(rhi, vkCmdBeginRenderingKHR);
        VK_LOAD(rhi, vkCmdEndRenderingKHR);
    }

    // load accelertion structures functions
    // https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_acceleration_structure.html
    if (is_supported(device_extensions, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME)) {
        VK_LOAD(rhi, vkBuildAccelerationStructuresKHR);
        VK_LOAD(rhi, vkGetAccelerationStructureBuildSizesKHR);
        VK_LOAD(rhi, vkGetAccelerationStructureDeviceAddressKHR);
        VK_LOAD(rhi, vkCreateAccelerationStructureKHR);
        VK_LOAD(rhi, vkDestroyAccelerationStructureKHR);
        VK_LOAD(rhi, vkCmdCopyAccelerationStructureKHR);
        VK_LOAD(rhi, vkCmdBuildAccelerationStructuresKHR);
        VK_LOAD(rhi, vkCmdBuildAccelerationStructuresIndirectKHR);
    }

    // load raytracing pipelines functions
    // https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_ray_tracing_pipeline.html
    if (is_supported(device_extensions, VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME)) {
        VK_LOAD(rhi, vkCmdTraceRaysKHR);
        VK_LOAD(rhi, vkCmdTraceRaysIndirectKHR);
        VK_LOAD(rhi, vkCreateRayTracingPipelinesKHR);
        VK_LOAD(rhi, vkGetRayTracingShaderGroupHandlesKHR);
    }

    // load ray query functions
    // https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_ray_query.html
    if (is_supported(device_extensions, VK_KHR_RAY_QUERY_EXTENSION_NAME)) {
        // no additional functions
    }

    // create memory allocator
    bool enable_buffer_device_address = rhi->features.acceleration_structure;
    create_allocator(rhi, enable_buffer_device_address);

    // graphics queue
    if (queue_family_indices.graphics.has_value())
        rhi->vtable.vkGetDeviceQueue(rhi->device, queue_family_indices.graphics.value(), 0, &rhi->graphics_queue);

    // compute queue
    if (queue_family_indices.compute.has_value())
        rhi->vtable.vkGetDeviceQueue(rhi->device, queue_family_indices.compute.value(), 0, &rhi->compute_queue);
    else
        rhi->compute_queue = rhi->graphics_queue;

    // transfer queues
    if (queue_family_indices.transfer.has_value())
        rhi->vtable.vkGetDeviceQueue(rhi->device, queue_family_indices.transfer.value(), 0, &rhi->transfer_queue);
    else
        rhi->transfer_queue = rhi->graphics_queue;

    // present queue
    if (queue_family_indices.present.has_value())
        rhi->vtable.vkGetDeviceQueue(rhi->device, queue_family_indices.present.value(), 0, &rhi->present_queue);

    // command pool managers
    if (queue_family_indices.graphics.has_value())
        rhi->graphics_pool_mgr.init(queue_family_indices.graphics.value());
    if (queue_family_indices.compute.has_value())
        rhi->compute_pool_mgr.init(queue_family_indices.compute.value());
    else if (queue_family_indices.graphics.has_value())
        rhi->compute_pool_mgr.init(queue_family_indices.graphics.value());
    if (queue_family_indices.transfer.has_value())
        rhi->transfer_pool_mgr.init(queue_family_indices.transfer.value());
    else if (queue_family_indices.graphics.has_value())
        rhi->transfer_pool_mgr.init(queue_family_indices.graphics.value());

    // create a default frame (for headless cases)
    rhi->frames.emplace_back();
    rhi->frames.back().init();

    if (desc.label)
        rhi->set_debug_label(VK_OBJECT_TYPE_DEVICE, (ulong)rhi->device, desc.label);

    return true;
}

void api::delete_device()
{
    auto rhi = get_rhi();
    if (!rhi || !rhi->device) return;

    wait_idle();

    // clean up remaining swapchains
    // needs to be deleted first, because it contains other handles
    for (auto& swapchain : rhi->swapchains)
        swapchain.destroy();

    // clean up remaining blases
    for (auto& blas : rhi->blases)
        blas.destroy();

    // clean up remaining tlases
    for (auto& tlas : rhi->tlases)
        tlas.destroy();

    // clean up remaining fences
    for (auto& frame : rhi->frames)
        frame.destroy();
    rhi->frames.clear();

    // clean up command pool managers and command buffers
    rhi->graphics_pool_mgr.destroy();
    rhi->compute_pool_mgr.destroy();
    rhi->transfer_pool_mgr.destroy();
    for (auto& cmd : rhi->command_buffers)
        cmd.destroy();

    // clean up remaining fences
    for (auto& fence : rhi->fences)
        fence.destroy();

    // clean up remaining buffers
    for (auto& buffer : rhi->buffers)
        buffer.destroy();

    // clean up remaining texture views
    for (auto& view : rhi->views)
        view.destroy();

    // clean up remaining textures
    for (auto& texture : rhi->textures)
        texture.destroy();

    // clean up remaining samplers
    for (auto& sampler : rhi->samplers)
        sampler.destroy();

    // clean up remaining shaders
    for (auto& shader : rhi->shaders)
        shader.destroy();

    // clean up remaining descriptor pools
    for (auto& heap : rhi->descriptor_pools)
        heap.destroy();

    // clean up remaining bind group layouts
    for (auto& layout : rhi->bind_group_layouts)
        layout.destroy();

    // clean up remaining pipeline layouts
    for (auto& layout : rhi->pipeline_layouts)
        layout.destroy();

    // clean up remaining pipelines
    for (auto& pipeline : rhi->pipelines)
        pipeline.destroy();

    // clean up remaining resource tables (before VMA allocator)
    for (auto& tbl : rhi->resource_tables)
        tbl.destroy();

    if (rhi->bindless_heap_set_layout != VK_NULL_HANDLE && rhi->device) {
        rhi->vtable.vkDestroyDescriptorSetLayout(rhi->device, rhi->bindless_heap_set_layout, nullptr);
        rhi->bindless_heap_set_layout = VK_NULL_HANDLE;
    }

    // destroy vma allocator
    if (rhi->alloc) {
        vmaDestroyAllocator(rhi->alloc);
        rhi->alloc = VK_NULL_HANDLE;
    }

    // destroy device
    if (rhi->device) {
        rhi->vtable.vkDestroyDevice(rhi->device, nullptr);
        rhi->device = VK_NULL_HANDLE;
    }
}
