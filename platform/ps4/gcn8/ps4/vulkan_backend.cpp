#include "vulkan_backend.h"
#include <vector>
#include <string>
#include <cstring>
#include <iostream>
#include <algorithm>
#include <stdexcept>

namespace pne::gcn8::vulkan {

struct VulkanBackend {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue compute_queue = VK_NULL_HANDLE;
    uint32_t compute_queue_family = UINT32_MAX;
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore semaphore = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT debug_messenger = VK_NULL_HANDLE;
    bool validation_enabled = false;
    VulkanBackendProperties properties;
    uint32_t current_frame = 0;
    uint32_t max_frames_in_flight = 2;
    std::vector<VkCommandBuffer> command_buffers;
    std::vector<VkFence> frame_fences;
    std::vector<VkSemaphore> image_available_semaphores;
    std::vector<VkSemaphore> render_finished_semaphores;
};

// Validation layer callback
static VKAPI_ATTR VkBool32 VKAPI_CALL debug_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT message_severity,
    VkDebugUtilsMessageTypeFlagsEXT message_type,
    const VkDebugUtilsMessengerCallbackDataEXT* callback_data,
    void* user_data) {
    std::cerr << "Vulkan Validation: " << callback_data->pMessage << std::endl;
    return VK_FALSE;
}

const char* vulkan_error_string(VulkanError error) noexcept {
    switch (error) {
        case VulkanError::none: return "none";
        case VulkanError::instance_creation_failed: return "instance creation failed";
        case VulkanError::device_creation_failed: return "device creation failed";
        case VulkanError::shader_module_failed: return "shader module failed";
        case VulkanError::pipeline_creation_failed: return "pipeline creation failed";
        case VulkanError::buffer_creation_failed: return "buffer creation failed";
        case VulkanError::memory_allocation_failed: return "memory allocation failed";
        case VulkanError::descriptor_pool_failed: return "descriptor pool failed";
        case VulkanError::descriptor_set_failed: return "descriptor set failed";
        case VulkanError::command_buffer_failed: return "command buffer failed";
        case VulkanError::dispatch_failed: return "dispatch failed";
        case VulkanError::synchronization_failed: return "synchronization failed";
        case VulkanError::invalid_shader_binary: return "invalid shader binary";
        case VulkanError::null_argument: return "null argument";
        case VulkanError::out_of_memory: return "out of memory";
        case VulkanError::validation_failed: return "validation failed";
    }
    return "unknown";
}

// Check validation layer support
static bool check_validation_layer_support() {
    uint32_t layer_count;
    vkEnumerateInstanceLayerProperties(&layer_count, nullptr);
    std::vector<VkLayerProperties> available_layers(layer_count);
    vkEnumerateInstanceLayerProperties(&layer_count, available_layers.data());

    const char* required_layer = "VK_LAYER_KHRONOS_validation";
    for (const auto& layer : available_layers) {
        if (std::strcmp(layer.layerName, required_layer) == 0) {
            return true;
        }
    }
    return false;
}

// Create Vulkan instance
static VkResult create_instance(VulkanBackend* backend, bool enable_validation) {
    VkApplicationInfo app_info = {};
    app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName = "PNE Neural Inference Vulkan Backend";
    app_info.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    app_info.pEngineName = "PNE";
    app_info.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    app_info.apiVersion = VK_API_VERSION_1_2;

    std::vector<const char*> extensions = {
        VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
    };

    // Add debug utils if validation enabled
    if (enable_validation) {
        extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    }

    std::vector<const char*> layers;
    if (enable_validation) {
        if (!check_validation_layer_support()) {
            std::cerr << "Validation layer VK_LAYER_KHRONOS_validation not available" << std::endl;
            return VK_ERROR_LAYER_NOT_PRESENT;
        }
        layers.push_back("VK_LAYER_KHRONOS_validation");
        backend->validation_enabled = true;
    }

    VkInstanceCreateInfo create_info = {};
    create_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    create_info.pApplicationInfo = &app_info;
    create_info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    create_info.ppEnabledExtensionNames = extensions.data();
    create_info.enabledLayerCount = static_cast<uint32_t>(layers.size());
    create_info.ppEnabledLayerNames = layers.data();

    VkDebugUtilsMessengerCreateInfoEXT debug_create_info = {};
    if (enable_validation) {
        debug_create_info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        debug_create_info.messageSeverity =
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debug_create_info.messageType =
            VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        debug_create_info.pfnUserCallback = debug_callback;
        create_info.pNext = &debug_create_info;
    }

    VkResult result = vkCreateInstance(&create_info, nullptr, &backend->instance);
    return result;
}

// Setup debug messenger
static VkResult setup_debug_messenger(VulkanBackend* backend) {
    if (!backend->validation_enabled) return VK_SUCCESS;

    auto func = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
        backend->instance, "vkCreateDebugUtilsMessengerEXT");
    if (!func) return VK_ERROR_EXTENSION_NOT_PRESENT;

    VkDebugUtilsMessengerCreateInfoEXT create_info = {};
    create_info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    create_info.messageSeverity =
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT |
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    create_info.messageType =
        VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
        VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
        VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    create_info.pfnUserCallback = debug_callback;

    return func(backend->instance, &create_info, nullptr, &backend->debug_messenger);
}

// Pick physical device with compute support
static VkResult pick_physical_device(VulkanBackend* backend) {
    uint32_t device_count = 0;
    vkEnumeratePhysicalDevices(backend->instance, &device_count, nullptr);
    if (device_count == 0) return VK_ERROR_INITIALIZATION_FAILED;

    std::vector<VkPhysicalDevice> devices(device_count);
    vkEnumeratePhysicalDevices(backend->instance, &device_count, devices.data());

    for (const auto& device : devices) {
        VkPhysicalDeviceProperties props;
        VkPhysicalDeviceFeatures features;
        vkGetPhysicalDeviceProperties(device, &props);
        vkGetPhysicalDeviceFeatures(device, &features);

        // Check for compute queue
        uint32_t queue_family_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(device, &queue_family_count, nullptr);
        std::vector<VkQueueFamilyProperties> queue_families(queue_family_count);
        vkGetPhysicalDeviceQueueFamilyProperties(device, &queue_family_count, queue_families.data());

        uint32_t compute_family = UINT32_MAX;
        for (uint32_t i = 0; i < queue_family_count; ++i) {
            if (queue_families[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
                compute_family = i;
                break;
            }
        }

        if (compute_family != UINT32_MAX) {
            backend->physical_device = device;
            backend->compute_queue_family = compute_family;
            backend->properties.device_props = props;
            backend->properties.device_features = features;
            backend->properties.compute_queue_family = compute_family;
            backend->properties.max_workgroup_x = props.limits.maxComputeWorkGroupSize[0];
            backend->properties.max_workgroup_y = props.limits.maxComputeWorkGroupSize[1];
            backend->properties.max_workgroup_z = props.limits.maxComputeWorkGroupSize[2];
            backend->properties.max_workgroup_invocations = props.limits.maxComputeWorkGroupInvocations;
            backend->properties.max_shared_memory = props.limits.maxComputeSharedMemorySize;
            backend->properties.min_uniform_buffer_offset_alignment = props.limits.minUniformBufferOffsetAlignment;
            backend->properties.min_storage_buffer_offset_alignment = props.limits.minStorageBufferOffsetAlignment;
            return VK_SUCCESS;
        }
    }

    return VK_ERROR_INITIALIZATION_FAILED;
}

// Create logical device
static VkResult create_device(VulkanBackend* backend) {
    float queue_priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {};
    queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue_info.queueFamilyIndex = backend->compute_queue_family;
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &queue_priority;

    VkPhysicalDeviceFeatures features = {};
    features.shaderInt64 = VK_TRUE;
    features.shaderFloat16 = VK_TRUE;
    features.shaderInt16 = VK_TRUE;

    VkDeviceCreateInfo create_info = {};
    create_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    create_info.queueCreateInfoCount = 1;
    create_info.pQueueCreateInfos = &queue_info;
    create_info.pEnabledFeatures = &features;

    // Enable required extensions
    const char* device_extensions[] = {
        VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME,
        VK_KHR_16BIT_STORAGE_EXTENSION_NAME,
        VK_KHR_STORAGE_BUFFER_STORAGE_CLASS_EXTENSION_NAME,
    };
    create_info.enabledExtensionCount = 3;
    create_info.ppEnabledExtensionNames = device_extensions;

    VkResult result = vkCreateDevice(backend->physical_device, &create_info, nullptr, &backend->device);
    if (result != VK_SUCCESS) return result;

    vkGetDeviceQueue(backend->device, backend->compute_queue_family, 0, &backend->compute_queue);
    return VK_SUCCESS;
}

// Create command pool
static VkResult create_command_pool(VulkanBackend* backend) {
    VkCommandPoolCreateInfo pool_info = {};
    pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool_info.queueFamilyIndex = backend->compute_queue_family;
    pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;

    return vkCreateCommandPool(backend->device, &pool_info, nullptr, &backend->command_pool);
}

// Create descriptor pool
static VkResult create_descriptor_pool(VulkanBackend* backend) {
    std::vector<VkDescriptorPoolSize> pool_sizes = {
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1000},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1000},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1000},
        {VK_DESCRIPTOR_TYPE_SAMPLER, 100},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 100},
    };

    VkDescriptorPoolCreateInfo pool_info = {};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.poolSizeCount = static_cast<uint32_t>(pool_sizes.size());
    pool_info.pPoolSizes = pool_sizes.data();
    pool_info.maxSets = 1000;
    pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;

    return vkCreateDescriptorPool(backend->device, &pool_info, nullptr, &backend->descriptor_pool);
}

// Create sync objects
static VkResult create_sync_objects(VulkanBackend* backend) {
    VkFenceCreateInfo fence_info = {};
    fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;

    VkSemaphoreCreateInfo semaphore_info = {};
    semaphore_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    backend->frame_fences.resize(backend->max_frames_in_flight);
    backend->image_available_semaphores.resize(backend->max_frames_in_flight);
    backend->render_finished_semaphores.resize(backend->max_frames_in_flight);

    for (uint32_t i = 0; i < backend->max_frames_in_flight; ++i) {
        VkResult result = vkCreateFence(backend->device, &fence_info, nullptr, &backend->frame_fences[i]);
        if (result != VK_SUCCESS) return result;

        result = vkCreateSemaphore(backend->device, &semaphore_info, nullptr, &backend->image_available_semaphores[i]);
        if (result != VK_SUCCESS) return result;

        result = vkCreateSemaphore(backend->device, &semaphore_info, nullptr, &backend->render_finished_semaphores[i]);
        if (result != VK_SUCCESS) return result;
    }

    // Main fence
    VkFenceCreateInfo main_fence_info = {};
    main_fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    main_fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    return vkCreateFence(backend->device, &main_fence_info, nullptr, &backend->fence);
}

// Create command buffers
static VkResult create_command_buffers(VulkanBackend* backend) {
    backend->command_buffers.resize(backend->max_frames_in_flight);

    VkCommandBufferAllocateInfo alloc_info = {};
    alloc_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    alloc_info.commandPool = backend->command_pool;
    alloc_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc_info.commandBufferCount = backend->max_frames_in_flight;

    return vkAllocateCommandBuffers(backend->device, &alloc_info, backend->command_buffers.data());
}

VulkanError vulkan_backend_init(VulkanBackend** out_backend, const VulkanBackendConfig* config) {
    if (!out_backend) return VulkanError::null_argument;

    VulkanBackend* backend = new VulkanBackend();
    if (config) {
        backend->validation_enabled = config->enable_validation_layers;
        backend->max_frames_in_flight = config->max_frames_in_flight > 0 ? config->max_frames_in_flight : 2;
    }

    VkResult result;

    // Create instance
    result = create_instance(backend, config ? config->enable_validation_layers : true);
    if (result != VK_SUCCESS) {
        delete backend;
        return VulkanError::instance_creation_failed;
    }

    // Setup debug messenger
    result = setup_debug_messenger(backend);
    if (result != VK_SUCCESS) {
        vkDestroyInstance(backend->instance, nullptr);
        delete backend;
        return VulkanError::instance_creation_failed;
    }

    // Pick physical device
    result = pick_physical_device(backend);
    if (result != VK_SUCCESS) {
        vulkan_backend_cleanup(backend);
        return VulkanError::device_creation_failed;
    }

    // Create logical device
    result = create_device(backend);
    if (result != VK_SUCCESS) {
        vulkan_backend_cleanup(backend);
        return VulkanError::device_creation_failed;
    }

    // Create command pool
    result = create_command_pool(backend);
    if (result != VK_SUCCESS) {
        vulkan_backend_cleanup(backend);
        return VulkanError::command_buffer_failed;
    }

    // Create descriptor pool
    result = create_descriptor_pool(backend);
    if (result != VK_SUCCESS) {
        vulkan_backend_cleanup(backend);
        return VulkanError::descriptor_pool_failed;
    }

    // Create sync objects
    result = create_sync_objects(backend);
    if (result != VK_SUCCESS) {
        vulkan_backend_cleanup(backend);
        return VulkanError::synchronization_failed;
    }

    // Create command buffers
    result = create_command_buffers(backend);
    if (result != VK_SUCCESS) {
        vulkan_backend_cleanup(backend);
        return VulkanError::command_buffer_failed;
    }

    *out_backend = backend;
    return VulkanError::none;
}

void vulkan_backend_cleanup(VulkanBackend* backend) {
    if (!backend) return;

    if (backend->device) {
        vkDeviceWaitIdle(backend->device);

        // Cleanup command buffers
        if (!backend->command_buffers.empty() && backend->command_pool) {
            vkFreeCommandBuffers(backend->device, backend->command_pool,
                                static_cast<uint32_t>(backend->command_buffers.size()),
                                backend->command_buffers.data());
        }

        // Cleanup sync objects
        for (uint32_t i = 0; i < backend->max_frames_in_flight; ++i) {
            if (backend->frame_fences[i]) vkDestroyFence(backend->device, backend->frame_fences[i], nullptr);
            if (backend->image_available_semaphores[i]) vkDestroySemaphore(backend->device, backend->image_available_semaphores[i], nullptr);
            if (backend->render_finished_semaphores[i]) vkDestroySemaphore(backend->device, backend->render_finished_semaphores[i], nullptr);
        }
        if (backend->fence) vkDestroyFence(backend->device, backend->fence, nullptr);
        if (backend->semaphore) vkDestroySemaphore(backend->device, backend->semaphore, nullptr);

        // Cleanup descriptor pool
        if (backend->descriptor_pool) vkDestroyDescriptorPool(backend->device, backend->descriptor_pool, nullptr);

        // Cleanup command pool
        if (backend->command_pool) vkDestroyCommandPool(backend->device, backend->command_pool, nullptr);

        vkDestroyDevice(backend->device, nullptr);
    }

    // Cleanup debug messenger
    if (backend->debug_messenger && backend->instance) {
        auto func = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
            backend->instance, "vkDestroyDebugUtilsMessengerEXT");
        if (func) func(backend->instance, backend->debug_messenger, nullptr);
    }

    if (backend->instance) vkDestroyInstance(backend->instance, nullptr);

    delete backend;
}

VulkanError vulkan_buffer_create(VulkanBackend* backend, VulkanBuffer* buffer,
                                 size_t size, VkBufferUsageFlags usage,
                                 bool host_visible) {
    if (!backend || !buffer) return VulkanError::null_argument;
    if (size == 0) return VulkanError::out_of_memory;

    *buffer = {};
    buffer->size = size;
    buffer->usage = usage;
    buffer->host_visible = host_visible;

    VkBufferCreateInfo buffer_info = {};
    buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buffer_info.size = size;
    buffer_info.usage = usage;
    buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VkResult result = vkCreateBuffer(backend->device, &buffer_info, nullptr, &buffer->buffer);
    if (result != VK_SUCCESS) return VulkanError::buffer_creation_failed;

    VkMemoryRequirements mem_reqs;
    vkGetBufferMemoryRequirements(backend->device, buffer->buffer, &mem_reqs);

    VkMemoryPropertyFlags properties = host_visible ?
        (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) :
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

    VkMemoryAllocateInfo alloc_info = {};
    alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc_info.allocationSize = mem_reqs.size;

    // Find memory type
    VkPhysicalDeviceMemoryProperties mem_props;
    vkGetPhysicalDeviceMemoryProperties(backend->physical_device, &mem_props);

    uint32_t memory_type = UINT32_MAX;
    for (uint32_t i = 0; i < mem_props.memoryTypeCount; ++i) {
        if ((mem_reqs.memoryTypeBits & (1 << i)) &&
            (mem_props.memoryTypes[i].propertyFlags & properties) == properties) {
            memory_type = i;
            break;
        }
    }

    if (memory_type == UINT32_MAX) {
        vkDestroyBuffer(backend->device, buffer->buffer, nullptr);
        return VulkanError::memory_allocation_failed;
    }

    alloc_info.memoryTypeIndex = memory_type;
    result = vkAllocateMemory(backend->device, &alloc_info, nullptr, &buffer->memory);
    if (result != VK_SUCCESS) {
        vkDestroyBuffer(backend->device, buffer->buffer, nullptr);
        return VulkanError::memory_allocation_failed;
    }

    result = vkBindBufferMemory(backend->device, buffer->buffer, buffer->memory, 0);
    if (result != VK_SUCCESS) {
        vkFreeMemory(backend->device, buffer->memory, nullptr);
        vkDestroyBuffer(backend->device, buffer->buffer, nullptr);
        return VulkanError::memory_allocation_failed;
    }

    if (host_visible) {
        result = vkMapMemory(backend->device, buffer->memory, 0, size, 0, &buffer->mapped_ptr);
        if (result != VK_SUCCESS) {
            vkUnmapMemory(backend->device, buffer->memory);
            vkFreeMemory(backend->device, buffer->memory, nullptr);
            vkDestroyBuffer(backend->device, buffer->buffer, nullptr);
            return VulkanError::memory_allocation_failed;
        }
    }

    return VulkanError::none;
}

void vulkan_buffer_destroy(VulkanBackend* backend, VulkanBuffer* buffer) {
    if (!backend || !buffer) return;

    if (buffer->mapped_ptr) {
        vkUnmapMemory(backend->device, buffer->memory);
        buffer->mapped_ptr = nullptr;
    }
    if (buffer->memory) {
        vkFreeMemory(backend->device, buffer->memory, nullptr);
        buffer->memory = VK_NULL_HANDLE;
    }
    if (buffer->buffer) {
        vkDestroyBuffer(backend->device, buffer->buffer, nullptr);
        buffer->buffer = VK_NULL_HANDLE;
    }
    buffer->size = 0;
}

VulkanError vulkan_buffer_upload(VulkanBackend* backend, VulkanBuffer* buffer,
                                 const void* data, size_t offset, size_t size) {
    if (!backend || !buffer || !data) return VulkanError::null_argument;
    if (!buffer->host_visible) return VulkanError::validation_failed;
    if (offset + size > buffer->size) return VulkanError::out_of_memory;

    std::memcpy(static_cast<uint8_t*>(buffer->mapped_ptr) + offset, data, size);

    // Flush if not coherent (though we requested coherent)
    VkMappedMemoryRange range = {};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = buffer->memory;
    range.offset = offset;
    range.size = size;
    vkFlushMappedMemoryRanges(backend->device, 1, &range);

    return VulkanError::none;
}

VulkanError vulkan_buffer_download(VulkanBackend* backend, VulkanBuffer* buffer,
                                   void* data, size_t offset, size_t size) {
    if (!backend || !buffer || !data) return VulkanError::null_argument;
    if (!buffer->host_visible) return VulkanError::validation_failed;
    if (offset + size > buffer->size) return VulkanError::out_of_memory;

    // Invalidate to ensure we read GPU-written data
    VkMappedMemoryRange range = {};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = buffer->memory;
    range.offset = offset;
    range.size = size;
    vkInvalidateMappedMemoryRanges(backend->device, 1, &range);

    std::memcpy(data, static_cast<uint8_t*>(buffer->mapped_ptr) + offset, size);
    return VulkanError::none;
}

VulkanError vulkan_pipeline_create_compute(VulkanBackend* backend, VulkanPipeline* pipeline,
                                           const char* shader_name,
                                           const uint8_t* spirv_code, size_t spirv_size,
                                           const std::vector<VkDescriptorSetLayoutBinding>& bindings) {
    if (!backend || !pipeline || !spirv_code || spirv_size == 0) return VulkanError::null_argument;

    *pipeline = {};
    pipeline->shader_name = shader_name ? shader_name : "unknown";

    // Create shader module
    VkShaderModuleCreateInfo module_info = {};
    module_info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    module_info.codeSize = spirv_size;
    module_info.pCode = reinterpret_cast<const uint32_t*>(spirv_code);

    VkResult result = vkCreateShaderModule(backend->device, &module_info, nullptr, &pipeline->shader_module);
    if (result != VK_SUCCESS) return VulkanError::shader_module_failed;

    // Create descriptor set layout
    VkDescriptorSetLayoutCreateInfo layout_info = {};
    layout_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layout_info.bindingCount = static_cast<uint32_t>(bindings.size());
    layout_info.pBindings = bindings.data();

    result = vkCreateDescriptorSetLayout(backend->device, &layout_info, nullptr, &pipeline->descriptor_set_layout);
    if (result != VK_SUCCESS) {
        vkDestroyShaderModule(backend->device, pipeline->shader_module, nullptr);
        return VulkanError::pipeline_creation_failed;
    }

    // Create pipeline layout
    VkPipelineLayoutCreateInfo pipeline_layout_info = {};
    pipeline_layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipeline_layout_info.setLayoutCount = 1;
    pipeline_layout_info.pSetLayouts = &pipeline->descriptor_set_layout;

    // Add push constant range for constants
    VkPushConstantRange push_range = {};
    push_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    push_range.offset = 0;
    push_range.size = 128;  // 128 bytes for constants
    pipeline_layout_info.pushConstantRangeCount = 1;
    pipeline_layout_info.pPushConstantRanges = &push_range;

    result = vkCreatePipelineLayout(backend->device, &pipeline_layout_info, nullptr, &pipeline->layout);
    if (result != VK_SUCCESS) {
        vkDestroyDescriptorSetLayout(backend->device, pipeline->descriptor_set_layout, nullptr);
        vkDestroyShaderModule(backend->device, pipeline->shader_module, nullptr);
        return VulkanError::pipeline_creation_failed;
    }

    // Create compute pipeline
    VkComputePipelineCreateInfo pipeline_info = {};
    pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pipeline_info.stage.module = pipeline->shader_module;
    pipeline_info.stage.pName = "main";
    pipeline_info.layout = pipeline->layout;

    result = vkCreateComputePipelines(backend->device, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline->pipeline);
    if (result != VK_SUCCESS) {
        vkDestroyPipelineLayout(backend->device, pipeline->layout, nullptr);
        vkDestroyDescriptorSetLayout(backend->device, pipeline->descriptor_set_layout, nullptr);
        vkDestroyShaderModule(backend->device, pipeline->shader_module, nullptr);
        return VulkanError::pipeline_creation_failed;
    }

    return VulkanError::none;
}

void vulkan_pipeline_destroy(VulkanBackend* backend, VulkanPipeline* pipeline) {
    if (!backend || !pipeline) return;

    if (pipeline->pipeline) {
        vkDestroyPipeline(backend->device, pipeline->pipeline, nullptr);
        pipeline->pipeline = VK_NULL_HANDLE;
    }
    if (pipeline->layout) {
        vkDestroyPipelineLayout(backend->device, pipeline->layout, nullptr);
        pipeline->layout = VK_NULL_HANDLE;
    }
    if (pipeline->descriptor_set_layout) {
        vkDestroyDescriptorSetLayout(backend->device, pipeline->descriptor_set_layout, nullptr);
        pipeline->descriptor_set_layout = VK_NULL_HANDLE;
    }
    if (pipeline->shader_module) {
        vkDestroyShaderModule(backend->device, pipeline->shader_module, nullptr);
        pipeline->shader_module = VK_NULL_HANDLE;
    }
}

VulkanError vulkan_descriptor_pool_create(VulkanBackend* backend, VkDescriptorPool* pool,
                                          const std::vector<VkDescriptorPoolSize>& pool_sizes,
                                          uint32_t max_sets) {
    if (!backend || !pool) return VulkanError::null_argument;

    VkDescriptorPoolCreateInfo pool_info = {};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.poolSizeCount = static_cast<uint32_t>(pool_sizes.size());
    pool_info.pPoolSizes = pool_sizes.data();
    pool_info.maxSets = max_sets;
    pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;

    VkResult result = vkCreateDescriptorPool(backend->device, &pool_info, nullptr, pool);
    return result == VK_SUCCESS ? VulkanError::none : VulkanError::descriptor_pool_failed;
}

VulkanError vulkan_descriptor_sets_allocate(VulkanBackend* backend,
                                            VkDescriptorPool pool,
                                            VkDescriptorSetLayout layout,
                                            uint32_t count,
                                            VkDescriptorSet* sets) {
    if (!backend || !sets) return VulkanError::null_argument;

    VkDescriptorSetAllocateInfo alloc_info = {};
    alloc_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    alloc_info.descriptorPool = pool;
    alloc_info.descriptorSetCount = count;
    alloc_info.pSetLayouts = &layout;

    VkResult result = vkAllocateDescriptorSets(backend->device, &alloc_info, sets);
    return result == VK_SUCCESS ? VulkanError::none : VulkanError::descriptor_set_failed;
}

VulkanError vulkan_descriptor_sets_write(VulkanBackend* backend,
                                         const std::vector<VkWriteDescriptorSet>& writes) {
    if (!backend) return VulkanError::null_argument;

    vkUpdateDescriptorSets(backend->device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
    return VulkanError::none;
}

VulkanError vulkan_command_buffer_begin(VulkanBackend* backend, VkCommandBuffer cmd) {
    if (!backend || cmd == VK_NULL_HANDLE) return VulkanError::null_argument;

    VkCommandBufferBeginInfo begin_info = {};
    begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

    VkResult result = vkBeginCommandBuffer(cmd, &begin_info);
    return result == VK_SUCCESS ? VulkanError::none : VulkanError::command_buffer_failed;
}

VulkanError vulkan_command_buffer_end(VulkanBackend* backend, VkCommandBuffer cmd) {
    if (!backend || cmd == VK_NULL_HANDLE) return VulkanError::null_argument;

    VkResult result = vkEndCommandBuffer(cmd);
    return result == VK_SUCCESS ? VulkanError::none : VulkanError::command_buffer_failed;
}

VulkanError vulkan_dispatch_compute(VulkanBackend* backend,
                                    VkCommandBuffer cmd,
                                    const VulkanPipeline* pipeline,
                                    const VkDescriptorSet* descriptor_sets, uint32_t set_count,
                                    uint32_t group_x, uint32_t group_y, uint32_t group_z) {
    if (!backend || cmd == VK_NULL_HANDLE || !pipeline) return VulkanError::null_argument;

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline->pipeline);

    if (descriptor_sets && set_count > 0) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline->layout,
                                0, set_count, descriptor_sets, 0, nullptr);
    }

    vkCmdDispatch(cmd, group_x, group_y, group_z);
    return VulkanError::none;
}

VulkanError vulkan_fence_wait(VulkanBackend* backend, VkFence fence, uint64_t timeout_ns) {
    if (!backend || fence == VK_NULL_HANDLE) return VulkanError::null_argument;

    VkResult result = vkWaitForFences(backend->device, 1, &fence, VK_TRUE, timeout_ns);
    if (result == VK_TIMEOUT) return VulkanError::synchronization_failed;
    return result == VK_SUCCESS ? VulkanError::none : VulkanError::synchronization_failed;
}

VulkanError vulkan_fence_reset(VulkanBackend* backend, VkFence fence) {
    if (!backend || fence == VK_NULL_HANDLE) return VulkanError::null_argument;

    VkResult result = vkResetFences(backend->device, 1, &fence);
    return result == VK_SUCCESS ? VulkanError::none : VulkanError::synchronization_failed;
}

VulkanError vulkan_submit(VulkanBackend* backend, VkCommandBuffer cmd,
                          VkSemaphore wait_semaphore, VkPipelineStageFlags wait_stage,
                          VkSemaphore signal_semaphore, VkFence fence) {
    if (!backend || cmd == VK_NULL_HANDLE) return VulkanError::null_argument;

    VkSubmitInfo submit_info = {};
    submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &cmd;

    if (wait_semaphore) {
        submit_info.waitSemaphoreCount = 1;
        submit_info.pWaitSemaphores = &wait_semaphore;
        submit_info.pWaitDstStageMask = &wait_stage;
    }

    if (signal_semaphore) {
        submit_info.signalSemaphoreCount = 1;
        submit_info.pSignalSemaphores = &signal_semaphore;
    }

    VkResult result = vkQueueSubmit(backend->compute_queue, 1, &submit_info, fence);
    return result == VK_SUCCESS ? VulkanError::none : VulkanError::dispatch_failed;
}

VulkanError vulkan_compile_glsl_to_spirv(const char* glsl_source, const char* entry_point,
                                         const char* shader_stage,
                                         std::vector<uint32_t>* out_spirv) {
    // This would use glslangValidator or shaderc
    // For now, return not implemented - actual compilation happens in CI
    (void)glsl_source;
    (void)entry_point;
    (void)shader_stage;
    (void)out_spirv;
    return VulkanError::validation_failed;
}

VulkanError vulkan_backend_get_properties(VulkanBackend* backend, VulkanBackendProperties* props) {
    if (!backend || !props) return VulkanError::null_argument;
    *props = backend->properties;
    return VulkanError::none;
}

} // namespace pne::gcn8::vulkan