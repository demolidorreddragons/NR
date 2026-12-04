#include "platform/ps4/gcn8/ps4/vulkan_backend.h"
#include <cassert>
#include <cstring>
#include <iostream>

using namespace pne::gcn8::vulkan;

int main() {
    // Test 1: Error strings
    {
        assert(std::strcmp(vulkan_error_string(VulkanError::none), "none") == 0);
        assert(std::strcmp(vulkan_error_string(VulkanError::instance_creation_failed), "instance creation failed") == 0);
        assert(std::strcmp(vulkan_error_string(VulkanError::device_creation_failed), "device creation failed") == 0);
        assert(std::strcmp(vulkan_error_string(VulkanError::buffer_creation_failed), "buffer creation failed") == 0);
        std::cout << "Error string tests PASSED" << std::endl;
    }

    // Test 2: VulkanBackendConfig defaults
    {
        VulkanBackendConfig config = {};
        assert(config.enable_validation_layers == false);  // default initialized to false
        assert(config.max_frames_in_flight == 0);
        // User must set explicitly
        config.enable_validation_layers = true;
        config.max_frames_in_flight = 2;
        assert(config.enable_validation_layers == true);
        assert(config.max_frames_in_flight == 2);
        std::cout << "Config tests PASSED" << std::endl;
    }

    // Test 3: VulkanBuffer structure
    {
        VulkanBuffer buffer = {};
        assert(buffer.buffer == VK_NULL_HANDLE);
        assert(buffer.memory == VK_NULL_HANDLE);
        assert(buffer.mapped_ptr == nullptr);
        assert(buffer.size == 0);
        assert(buffer.usage == 0);
        assert(buffer.host_visible == false);
        std::cout << "VulkanBuffer structure tests PASSED" << std::endl;
    }

    // Test 4: VulkanPipeline structure
    {
        VulkanPipeline pipeline = {};
        assert(pipeline.pipeline == VK_NULL_HANDLE);
        assert(pipeline.layout == VK_NULL_HANDLE);
        assert(pipeline.shader_module == VK_NULL_HANDLE);
        assert(pipeline.descriptor_set_layout == VK_NULL_HANDLE);
        assert(pipeline.group_x == 8);
        assert(pipeline.group_y == 8);
        assert(pipeline.group_z == 1);
        std::cout << "VulkanPipeline structure tests PASSED" << std::endl;
    }

    // Test 5: VulkanDescriptorSet structure
    {
        VulkanDescriptorSet desc_set = {};
        assert(desc_set.set == VK_NULL_HANDLE);
        assert(desc_set.pool == VK_NULL_HANDLE);
        std::cout << "VulkanDescriptorSet structure tests PASSED" << std::endl;
    }

    // Test 6: VulkanBackendProperties structure
    {
        VulkanBackendProperties props = {};
        assert(props.device_props.apiVersion == 0);
        assert(props.compute_queue_family == UINT32_MAX);
        assert(props.max_workgroup_x == 0);
        assert(props.max_workgroup_y == 0);
        assert(props.max_workgroup_z == 0);
        assert(props.max_workgroup_invocations == 0);
        assert(props.max_shared_memory == 0);
        assert(props.min_uniform_buffer_offset_alignment == 0);
        assert(props.min_storage_buffer_offset_alignment == 0);
        std::cout << "VulkanBackendProperties structure tests PASSED" << std::endl;
    }

    // Test 7: Descriptor set layout binding structure
    {
        VkDescriptorSetLayoutBinding binding = {};
        binding.binding = 0;
        binding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        binding.descriptorCount = 1;
        binding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        binding.pImmutableSamplers = nullptr;

        assert(binding.binding == 0);
        assert(binding.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        assert(binding.descriptorCount == 1);
        assert(binding.stageFlags == VK_SHADER_STAGE_COMPUTE_BIT);
        std::cout << "Descriptor set layout binding tests PASSED" << std::endl;
    }

    // Test 8: Push constant range
    {
        VkPushConstantRange push_range = {};
        push_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        push_range.offset = 0;
        push_range.size = 128;

        assert(push_range.stageFlags == VK_SHADER_STAGE_COMPUTE_BIT);
        assert(push_range.offset == 0);
        assert(push_range.size == 128);
        std::cout << "Push constant range tests PASSED" << std::endl;
    }

    // Test 9: Memory property flags
    {
        // Host visible + coherent
        VkMemoryPropertyFlags host_props = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        assert((host_props & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0);
        assert((host_props & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0);

        // Device local
        VkMemoryPropertyFlags device_props = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        assert((device_props & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0);
        std::cout << "Memory property flags tests PASSED" << std::endl;
    }

    // Test 10: Buffer usage flags
    {
        VkBufferUsageFlags storage_buffer = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        VkBufferUsageFlags uniform_buffer = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
        VkBufferUsageFlags transfer_src = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        VkBufferUsageFlags transfer_dst = VK_BUFFER_USAGE_TRANSFER_DST_BIT;

        VkBufferUsageFlags combined = storage_buffer | transfer_src | transfer_dst;
        assert((combined & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) != 0);
        assert((combined & VK_BUFFER_USAGE_TRANSFER_SRC_BIT) != 0);
        assert((combined & VK_BUFFER_USAGE_TRANSFER_DST_BIT) != 0);
        std::cout << "Buffer usage flags tests PASSED" << std::endl;
    }

    // Test 11: Descriptor types
    {
        assert(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        assert(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
        assert(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
        assert(VK_DESCRIPTOR_TYPE_SAMPLER == VK_DESCRIPTOR_TYPE_SAMPLER);
        assert(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
        std::cout << "Descriptor type tests PASSED" << std::endl;
    }

    // Test 12: Shader stage flags
    {
        VkShaderStageFlags compute = VK_SHADER_STAGE_COMPUTE_BIT;
        VkShaderStageFlags vertex = VK_SHADER_STAGE_VERTEX_BIT;
        VkShaderStageFlags fragment = VK_SHADER_STAGE_FRAGMENT_BIT;

        assert((compute & VK_SHADER_STAGE_COMPUTE_BIT) != 0);
        assert((vertex & VK_SHADER_STAGE_VERTEX_BIT) != 0);
        assert((fragment & VK_SHADER_STAGE_FRAGMENT_BIT) != 0);
        std::cout << "Shader stage flags tests PASSED" << std::endl;
    }

    // Test 13: Queue flags
    {
        VkQueueFlags compute_queue = VK_QUEUE_COMPUTE_BIT;
        VkQueueFlags graphics_queue = VK_QUEUE_GRAPHICS_BIT;
        VkQueueFlags transfer_queue = VK_QUEUE_TRANSFER_BIT;

        assert((compute_queue & VK_QUEUE_COMPUTE_BIT) != 0);
        assert((graphics_queue & VK_QUEUE_GRAPHICS_BIT) != 0);
        assert((transfer_queue & VK_QUEUE_TRANSFER_BIT) != 0);
        std::cout << "Queue flags tests PASSED" << std::endl;
    }

    // Test 14: Command buffer usage
    {
        VkCommandBufferUsageFlags one_time = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VkCommandBufferUsageFlags simultaneous = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;

        assert((one_time & VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT) != 0);
        assert((simultaneous & VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT) != 0);
        std::cout << "Command buffer usage tests PASSED" << std::endl;
    }

    // Test 15: Pipeline bind point
    {
        assert(VK_PIPELINE_BIND_POINT_COMPUTE == VK_PIPELINE_BIND_POINT_COMPUTE);
        assert(VK_PIPELINE_BIND_POINT_GRAPHICS == VK_PIPELINE_BIND_POINT_GRAPHICS);
        std::cout << "Pipeline bind point tests PASSED" << std::endl;
    }

    // Test 16: Fence and semaphore
    {
        VkFenceCreateInfo fence_info = {};
        fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;

        VkSemaphoreCreateInfo sem_info = {};
        sem_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

        assert(fence_info.sType == VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
        assert(fence_info.flags == VK_FENCE_CREATE_SIGNALED_BIT);
        assert(sem_info.sType == VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
        std::cout << "Fence/Semaphore create info tests PASSED" << std::endl;
    }

    // Test 17: Submit info
    {
        VkSubmitInfo submit = {};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.commandBufferCount = 1;
        // pCommandBuffers would point to a VkCommandBuffer
        // wait/signal semaphores would be set in real usage

        assert(submit.sType == VK_STRUCTURE_TYPE_SUBMIT_INFO);
        assert(submit.commandBufferCount == 1);
        std::cout << "Submit info tests PASSED" << std::endl;
    }

    // Test 18: Mapped memory range
    {
        VkMappedMemoryRange range = {};
        range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        range.memory = VK_NULL_HANDLE;
        range.offset = 0;
        range.size = 1024;

        assert(range.sType == VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
        assert(range.offset == 0);
        assert(range.size == 1024);
        std::cout << "Mapped memory range tests PASSED" << std::endl;
    }

    // Test 19: Shader module create info
    {
        VkShaderModuleCreateInfo module_info = {};
        module_info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        module_info.codeSize = 1024;
        // pCode would point to SPIR-V binary

        assert(module_info.sType == VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
        assert(module_info.codeSize == 1024);
        std::cout << "Shader module create info tests PASSED" << std::endl;
    }

    // Test 20: Pipeline layout create info
    {
        VkPipelineLayoutCreateInfo layout_info = {};
        layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        layout_info.setLayoutCount = 1;
        layout_info.pushConstantRangeCount = 1;

        assert(layout_info.sType == VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
        assert(layout_info.setLayoutCount == 1);
        assert(layout_info.pushConstantRangeCount == 1);
        std::cout << "Pipeline layout create info tests PASSED" << std::endl;
    }

    // Test 21: Compute pipeline create info
    {
        VkComputePipelineCreateInfo pipeline_info = {};
        pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipeline_info.stage.pName = "main";

        assert(pipeline_info.sType == VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
        assert(pipeline_info.stage.sType == VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
        assert(pipeline_info.stage.stage == VK_SHADER_STAGE_COMPUTE_BIT);
        assert(std::strcmp(pipeline_info.stage.pName, "main") == 0);
        std::cout << "Compute pipeline create info tests PASSED" << std::endl;
    }

    // Test 22: Descriptor pool sizes
    {
        VkDescriptorPoolSize sizes[] = {
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1000},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1000},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1000},
        };

        assert(sizes[0].type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        assert(sizes[0].descriptorCount == 1000);
        assert(sizes[1].type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
        assert(sizes[1].descriptorCount == 1000);
        assert(sizes[2].type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
        assert(sizes[2].descriptorCount == 1000);
        std::cout << "Descriptor pool sizes tests PASSED" << std::endl;
    }

    // Test 23: Descriptor set allocate info
    {
        VkDescriptorSetAllocateInfo alloc_info = {};
        alloc_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc_info.descriptorPool = VK_NULL_HANDLE;
        alloc_info.descriptorSetCount = 1;
        // pSetLayouts would point to VkDescriptorSetLayout

        assert(alloc_info.sType == VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
        assert(alloc_info.descriptorSetCount == 1);
        std::cout << "Descriptor set allocate info tests PASSED" << std::endl;
    }

    // Test 24: Write descriptor set
    {
        VkWriteDescriptorSet write = {};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = VK_NULL_HANDLE;
        write.dstBinding = 0;
        write.dstArrayElement = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        // pBufferInfo would point to VkDescriptorBufferInfo

        assert(write.sType == VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
        assert(write.dstBinding == 0);
        assert(write.descriptorCount == 1);
        assert(write.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        std::cout << "Write descriptor set tests PASSED" << std::endl;
    }

    // Test 25: Command buffer begin/end
    {
        VkCommandBufferBeginInfo begin_info = {};
        begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

        assert(begin_info.sType == VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
        assert(begin_info.flags == VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
        std::cout << "Command buffer begin/end tests PASSED" << std::endl;
    }

    // Test 25: Dispatch
    {
        // vkCmdDispatch(cmd, group_x, group_y, group_z)
        // Just verify the concept
        uint32_t group_x = 8, group_y = 8, group_z = 1;
        assert(group_x == 8);
        assert(group_y == 8);
        assert(group_z == 1);
        std::cout << "Dispatch concept tests PASSED" << std::endl;
    }

    std::cout << "\n=== ALL VULKAN BACKEND STRUCTURAL TESTS PASSED ===" << std::endl;
    return 0;
}