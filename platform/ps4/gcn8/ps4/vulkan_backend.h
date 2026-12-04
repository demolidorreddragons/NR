#pragma once

#include <stddef.h>
#include <stdint.h>
#include <vector>
#include <string>
#include <memory>
#include <vulkan/vulkan.h>

namespace pne::gcn8::vulkan {

// Forward declarations
struct VulkanBackend;
struct VulkanBuffer;
struct VulkanPipeline;
struct VulkanDescriptorSet;

// Error codes
enum class VulkanError {
    none,
    instance_creation_failed,
    device_creation_failed,
    shader_module_failed,
    pipeline_creation_failed,
    buffer_creation_failed,
    memory_allocation_failed,
    descriptor_pool_failed,
    descriptor_set_failed,
    command_buffer_failed,
    dispatch_failed,
    synchronization_failed,
    invalid_shader_binary,
    null_argument,
    out_of_memory,
    validation_failed
};

const char* vulkan_error_string(VulkanError error) noexcept;

// Vulkan buffer wrapper
struct VulkanBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped_ptr = nullptr;
    size_t size = 0;
    VkBufferUsageFlags usage = 0;
    bool host_visible = false;
};

// Vulkan compute pipeline
struct VulkanPipeline {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkShaderModule shader_module = VK_NULL_HANDLE;
    std::string shader_name;
    uint32_t group_x = 8, group_y = 8, group_z = 1;
    // Descriptor set layout
    VkDescriptorSetLayout descriptor_set_layout = VK_NULL_HANDLE;
};

// Vulkan descriptor set
struct VulkanDescriptorSet {
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
};

// Backend configuration
struct VulkanBackendConfig {
    bool enable_validation_layers = true;
    bool enable_debug_utils = true;
    std::vector<const char*> required_extensions;
    uint32_t max_frames_in_flight = 2;
};

// Initialize Vulkan backend
VulkanError vulkan_backend_init(VulkanBackend** out_backend, const VulkanBackendConfig* config);

// Cleanup
void vulkan_backend_cleanup(VulkanBackend* backend);

// Buffer management
VulkanError vulkan_buffer_create(VulkanBackend* backend, VulkanBuffer* buffer,
                                 size_t size, VkBufferUsageFlags usage,
                                 bool host_visible);

void vulkan_buffer_destroy(VulkanBackend* backend, VulkanBuffer* buffer);

VulkanError vulkan_buffer_upload(VulkanBackend* backend, VulkanBuffer* buffer,
                                 const void* data, size_t offset, size_t size);

VulkanError vulkan_buffer_download(VulkanBackend* backend, VulkanBuffer* buffer,
                                   void* data, size_t offset, size_t size);

// Pipeline management
VulkanError vulkan_pipeline_create_compute(VulkanBackend* backend, VulkanPipeline* pipeline,
                                           const char* shader_name,
                                           const uint8_t* spirv_code, size_t spirv_size,
                                           const std::vector<VkDescriptorSetLayoutBinding>& bindings);

void vulkan_pipeline_destroy(VulkanBackend* backend, VulkanPipeline* pipeline);

// Descriptor set management
VulkanError vulkan_descriptor_pool_create(VulkanBackend* backend, VkDescriptorPool* pool,
                                          const std::vector<VkDescriptorPoolSize>& pool_sizes,
                                          uint32_t max_sets);

VulkanError vulkan_descriptor_sets_allocate(VulkanBackend* backend,
                                            VkDescriptorPool pool,
                                            VkDescriptorSetLayout layout,
                                            uint32_t count,
                                            VkDescriptorSet* sets);

VulkanError vulkan_descriptor_sets_write(VulkanBackend* backend,
                                         const std::vector<VkWriteDescriptorSet>& writes);

// Command buffer management
VulkanError vulkan_command_buffer_begin(VulkanBackend* backend, VkCommandBuffer cmd);
VulkanError vulkan_command_buffer_end(VulkanBackend* backend, VkCommandBuffer cmd);

// Dispatch
VulkanError vulkan_dispatch_compute(VulkanBackend* backend,
                                    VkCommandBuffer cmd,
                                    const VulkanPipeline* pipeline,
                                    const VkDescriptorSet* descriptor_sets, uint32_t set_count,
                                    uint32_t group_x, uint32_t group_y, uint32_t group_z);

// Synchronization
VulkanError vulkan_fence_wait(VulkanBackend* backend, VkFence fence, uint64_t timeout_ns);
VulkanError vulkan_fence_reset(VulkanBackend* backend, VkFence fence);

// Submit command buffer
VulkanError vulkan_submit(VulkanBackend* backend, VkCommandBuffer cmd,
                          VkSemaphore wait_semaphore, VkPipelineStageFlags wait_stage,
                          VkSemaphore signal_semaphore, VkFence fence);

// Shader compilation helper (host-side)
VulkanError vulkan_compile_glsl_to_spirv(const char* glsl_source, const char* entry_point,
                                         const char* shader_stage,
                                         std::vector<uint32_t>* out_spirv);

// Get backend properties
struct VulkanBackendProperties {
    VkPhysicalDeviceProperties device_props;
    VkPhysicalDeviceFeatures device_features;
    uint32_t compute_queue_family = UINT32_MAX;
    uint32_t max_workgroup_x = 0, max_workgroup_y = 0, max_workgroup_z = 0;
    uint32_t max_workgroup_invocations = 0;
    size_t max_shared_memory = 0;
    size_t min_uniform_buffer_offset_alignment = 0;
    size_t min_storage_buffer_offset_alignment = 0;
};

VulkanError vulkan_backend_get_properties(VulkanBackend* backend, VulkanBackendProperties* props);

} // namespace pne::gcn8::vulkan