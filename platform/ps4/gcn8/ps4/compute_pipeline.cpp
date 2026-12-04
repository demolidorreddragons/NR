#include "compute_pipeline.h"
#include "resource_table_contract.h"
#include <cstring>
#include <cstdio>

namespace pne::gcn8 {

const char* compute_error_string(ComputeError error) noexcept {
    switch (error) {
        case ComputeError::none: return "none";
        case ComputeError::shader_binary_load_failed: return "shader binary load failed";
        case ComputeError::pipeline_creation_failed: return "pipeline creation failed";
        case ComputeError::buffer_allocation_failed: return "buffer allocation failed";
        case ComputeError::resource_table_build_failed: return "resource table build failed";
        case ComputeError::fence_creation_failed: return "fence creation failed";
        case ComputeError::dispatch_failed: return "dispatch failed";
        case ComputeError::wait_failed: return "wait failed";
        case ComputeError::invalid_shader_binary: return "invalid shader binary";
        case ComputeError::null_argument: return "null argument";
        case ComputeError::out_of_memory: return "out of memory";
        case ComputeError::gnm_error: return "GNM error";
    }
    return "unknown";
}

// GNM descriptor structures (matching PSBC/GNM conventions)
#pragma pack(push, 1)
struct BufferDescriptor {
    uint32_t base_address_lo;
    uint32_t base_address_hi;
    uint32_t size;
    uint32_t stride;
    uint32_t format;
    uint32_t flags;
    uint32_t reserved[2];
};

struct StorageImageDescriptor {
    uint32_t base_address_lo;
    uint32_t base_address_hi;
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t format;
    uint32_t resource_flags;
    uint32_t reserved;
};
#pragma pack(pop)

// Descriptor format constants (GNM kDataFormat)
enum GnmDataFormat : uint32_t {
    kDataFormatR32Float = 0x2C,      // R32_FLOAT
    kDataFormatR32Uint  = 0x4C,      // R32_UINT
    kDataFormatR16Float = 0x2B,      // R16_FLOAT
    kDataFormatR8Unorm  = 0x14,      // R8_UNORM
    kDataFormatRgba8Unorm = 0x87,    // RGBA8_UNORM
};

// Resource table descriptor types
enum DescriptorType : uint32_t {
    kDescriptorTypeBuffer = 0,
    kDescriptorTypeStorageImage = 1,
    kDescriptorTypeSampledImage = 2,
    kDescriptorTypeSampler = 3,
};

struct ResourceTableEntry {
    DescriptorType type;
    union {
        const BufferAllocation* buffer;
        struct {
            const BufferAllocation* allocation;
            uint32_t width;
            uint32_t height;
            uint32_t depth;
            GnmDataFormat format;
        } image;
    };
    uint32_t binding;
    uint32_t array_index;
};

// Write buffer descriptor to resource table
static void write_buffer_descriptor(
    uint32_t* table,
    size_t offset_dwords,
    const BufferAllocation* buffer,
    uint32_t stride = 0,
    GnmDataFormat format = kDataFormatR32Uint,
    uint32_t flags = 0
) noexcept {
    if (!buffer || !buffer->valid) return;

    BufferDescriptor* desc = reinterpret_cast<BufferDescriptor*>(table + offset_dwords);
    uint64_t gpu_addr = reinterpret_cast<uint64_t>(buffer->gpu_address);
    desc->base_address_lo = static_cast<uint32_t>(gpu_addr & 0xFFFFFFFF);
    desc->base_address_hi = static_cast<uint32_t>((gpu_addr >> 32) & 0xFFFFFFFF);
    desc->size = static_cast<uint32_t>(buffer->size);
    desc->stride = stride;
    desc->format = format;
    desc->flags = flags;
    desc->reserved[0] = 0;
    desc->reserved[1] = 0;
}

// Write storage image descriptor to resource table
static void write_storage_image_descriptor(
    uint32_t* table,
    size_t offset_dwords,
    const BufferAllocation* allocation,
    uint32_t width,
    uint32_t height,
    uint32_t depth,
    GnmDataFormat format
) noexcept {
    if (!allocation || !allocation->valid) return;

    StorageImageDescriptor* desc = reinterpret_cast<StorageImageDescriptor*>(table + offset_dwords);
    uint64_t gpu_addr = reinterpret_cast<uint64_t>(allocation->gpu_address);
    desc->base_address_lo = static_cast<uint32_t>(gpu_addr & 0xFFFFFFFF);
    desc->base_address_hi = static_cast<uint32_t>((gpu_addr >> 32) & 0xFFFFFFFF);
    desc->width = width;
    desc->height = height;
    desc->depth = depth;
    desc->format = format;
    desc->resource_flags = 0x00010000;  // RW flag for storage image
    desc->reserved = 0;
}

ComputeError compute_pipeline_init(
    ComputePipeline* pipeline,
    const void* shader_binary,
    size_t shader_binary_size,
    const sce::Gnmx::Toolkit* toolkit
) noexcept {
    if (!pipeline || !shader_binary || !toolkit) {
        return ComputeError::null_argument;
    }
    if (shader_binary_size == 0) {
        return ComputeError::invalid_shader_binary;
    }

    *pipeline = {};

    // Load compute shader from binary
    sce::Gnmx::ComputeShader* shader = toolkit->createComputeShader(shader_binary, shader_binary_size);
    if (!shader) {
        return ComputeError::shader_binary_load_failed;
    }

    // Create compute pipeline
    sce::Gnm::ComputePipeline compute_pipeline = {};
    compute_pipeline.setComputeShader(shader);

    int err = sce::Gnmx::registerComputePipeline(&compute_pipeline, toolkit);
    if (err != sce::Gnm::kSuccess) {
        toolkit->destroyComputeShader(shader);
        return ComputeError::pipeline_creation_failed;
    }

    // Create fence for synchronization
    sce::Gnm::Fence fence = {};
    err = sce::Gnmx::createFence(&fence, toolkit, 0, "PNE_Compute_Fence");
    if (err != sce::Gnm::kSuccess) {
        sce::Gnmx::unregisterComputePipeline(&compute_pipeline, toolkit);
        toolkit->destroyComputeShader(shader);
        return ComputeError::fence_creation_failed;
    }

    pipeline->shader = shader;
    pipeline->shader_binary = const_cast<void*>(shader_binary);
    pipeline->shader_binary_size = shader_binary_size;
    pipeline->pipeline = compute_pipeline;
    pipeline->fence = fence;
    pipeline->initialized = true;

    return ComputeError::none;
}

ComputeError compute_buffer_allocate(
    BufferAllocation* allocation,
    size_t size,
    sce::Gnm::BufferUsage usage,
    const char* name,
    const sce::Gnmx::Toolkit* toolkit
) noexcept {
    if (!allocation || !toolkit) {
        return ComputeError::null_argument;
    }
    if (size == 0) {
        return ComputeError::out_of_memory;
    }

    *allocation = {};

    sce::Gnm::Buffer buffer = {};
    buffer.m_flags = static_cast<sce::Gnm::BufferFlags>(sce::Gnm::BufferFlags::kCoherent | sce::Gnm::BufferFlags::kUncached);
    buffer.m_sizeAlign = size;
    buffer.m_type = sce::Gnm::kBufferTypeBuffer;
    buffer.m_format = sce::Gnm::kDataFormatInvalid;
    buffer.m_usage = usage;
    buffer.m_resourceMemoryType = sce::Gnm::kResourceMemoryTypeSystem;

    int err = sce::Gnmx::createBuffer(&buffer, toolkit);
    if (err != sce::Gnm::kSuccess) {
        return ComputeError::buffer_allocation_failed;
    }

    void* cpu_addr = nullptr;
    err = sce::Gnmx::mapBuffer(&cpu_addr, &buffer);
    if (err != sce::Gnm::kSuccess) {
        sce::Gnmx::destroyBuffer(&buffer, toolkit);
        return ComputeError::buffer_allocation_failed;
    }

    allocation->buffer = buffer;
    allocation->gpu_address = buffer.getGpuAddress();
    allocation->cpu_address = cpu_addr;
    allocation->size = size;
    allocation->valid = true;

    return ComputeError::none;
}

void compute_buffer_free(BufferAllocation* allocation, const sce::Gnmx::Toolkit* toolkit) noexcept {
    if (!allocation || !toolkit || !allocation->valid) {
        return;
    }

    sce::Gnmx::unmapBuffer(&allocation->buffer);
    sce::Gnmx::destroyBuffer(&allocation->buffer, toolkit);
    *allocation = {};
}

ComputeError compute_resource_table_build(
    ComputePipeline* pipeline,
    const BindingRequirement* requirements,
    size_t requirement_count,
    const sce::Gnmx::Toolkit* toolkit
) noexcept {
    if (!pipeline || !toolkit) {
        return ComputeError::null_argument;
    }

    // Build layout using host contract
    ResourceTableLayout layout = {};
    ResourceTableError layout_err = build_resource_table_layout(requirements, requirement_count, &layout);
    if (layout_err != ResourceTableError::none) {
        return ComputeError::resource_table_build_failed;
    }

    // Allocate resource table buffer
    BufferAllocation table_alloc = {};
    ComputeError alloc_err = compute_buffer_allocate(
        &table_alloc,
        layout.byte_size,
        sce::Gnm::BufferUsage::kBufferUsageResourceTable,
        "PNE_Resource_Table",
        toolkit
    );
    if (alloc_err != ComputeError::none) {
        return alloc_err;
    }

    // Fill resource table with descriptors
    uint32_t* table = static_cast<uint32_t*>(table_alloc.cpu_address);
    std::memset(table, 0, layout.byte_size);

    for (size_t i = 0; i < layout.binding_count; ++i) {
        const BindingLayout& binding = layout.bindings[i];
        // Descriptor type is determined by the requirement kind
        // The actual buffer/image pointers need to be provided externally
        // This function sets up the layout; populate_descriptors() fills in the GPU addresses
    }

    pipeline->resource_table_buffer = table_alloc.buffer;
    pipeline->resource_table = table;
    pipeline->resource_table_size = layout.byte_size;

    return ComputeError::none;
}

ComputeError compute_dispatch(
    const ComputePipeline* pipeline,
    sce::Gnm::CommandBuffer* cmd_buffer,
    uint32_t thread_groups_x,
    uint32_t thread_groups_y,
    uint32_t thread_groups_z
) noexcept {
    if (!pipeline || !cmd_buffer || !pipeline->initialized) {
        return ComputeError::null_argument;
    }

    // Bind compute pipeline
    sce::Gnmx::bindComputePipeline(cmd_buffer, &pipeline->pipeline);

    // Set resource table if available
    if (pipeline->resource_table_size > 0) {
        sce::Gnmx::setComputeUserDataBuffer(
            cmd_buffer,
            0,  // user SGPR index
            sce::Gnm::kComputeUserDataBufferBuffer
        );
        // Note: actual resource table GPU address binding would be set here
    }

    // Dispatch
    int err = sce::Gnmx::dispatchCompute(cmd_buffer, thread_groups_x, thread_groups_y, thread_groups_z);
    if (err != sce::Gnm::kSuccess) {
        return ComputeError::dispatch_failed;
    }

    return ComputeError::none;
}

ComputeError compute_wait_fence(
    const ComputePipeline* pipeline,
    sce::Gnm::CommandBuffer* cmd_buffer
) noexcept {
    if (!pipeline || !cmd_buffer || !pipeline->initialized) {
        return ComputeError::null_argument;
    }

    // Wait on fence after dispatch
    int err = sce::Gnmx::waitOnFence(cmd_buffer, &pipeline->fence);
    if (err != sce::Gnm::kSuccess) {
        return ComputeError::wait_failed;
    }

    return ComputeError::none;
}

ComputeError compute_readback_buffer(
    const BufferAllocation* allocation,
    const sce::Gnmx::Toolkit* toolkit
) noexcept {
    if (!allocation || !toolkit || !allocation->valid) {
        return ComputeError::null_argument;
    }

    // Flush CPU cache to ensure we read back GPU-written data
    int err = sce::Gnmx::invalidateBufferCache(allocation->cpu_address, allocation->size);
    if (err != sce::Gnm::kSuccess) {
        return ComputeError::gnm_error;
    }

    return ComputeError::none;
}

// Populate resource table with actual buffer/image GPU addresses
// This should be called after all buffers are allocated
ComputeError compute_resource_table_populate(
    ComputePipeline* pipeline,
    const ResourceTableEntry* entries,
    size_t entry_count
) noexcept {
    if (!pipeline || !pipeline->initialized || !pipeline->resource_table) {
        return ComputeError::null_argument;
    }

    uint32_t* table = pipeline->resource_table;

    for (size_t i = 0; i < entry_count; ++i) {
        const ResourceTableEntry& entry = entries[i];

        // Find the binding layout for this binding index
        bool found = false;
        for (size_t j = 0; j < pipeline->resource_table_size / sizeof(BindingLayout); ++j) {
            // We'd need to store the layout... for now use a simplified approach
        }

        // For now, use a direct offset calculation based on binding * 64 (binding stride)
        if (entry.binding > 31) continue;  // Max 32 bindings

        size_t offset_dwords = entry.binding * 16;  // 64 bytes / 4 = 16 dwords per binding

        if (entry.type == DescriptorType::kDescriptorTypeBuffer && entry.buffer) {
            write_buffer_descriptor(table, offset_dwords, entry.buffer);
            found = true;
        } else if (entry.type == DescriptorType::kDescriptorTypeStorageImage && entry.image.allocation) {
            write_storage_image_descriptor(
                table, offset_dwords,
                entry.image.allocation,
                entry.image.width,
                entry.image.height,
                entry.image.depth,
                entry.image.format
            );
            found = true;
        }

        if (!found) {
            // Could return error or skip
        }
    }

    return ComputeError::none;
}

void compute_pipeline_cleanup(ComputePipeline* pipeline, const sce::Gnmx::Toolkit* toolkit) noexcept {
    if (!pipeline || !toolkit) {
        return;
    }

    if (pipeline->resource_table_size > 0) {
        BufferAllocation table_alloc = {};
        table_alloc.buffer = pipeline->resource_table_buffer;
        table_alloc.valid = true;
        compute_buffer_free(&table_alloc, toolkit);
    }

    if (pipeline->initialized) {
        sce::Gnmx::unregisterComputePipeline(&pipeline->pipeline, toolkit);
        toolkit->destroyComputeShader(pipeline->shader);
    }

    *pipeline = {};
}

} // namespace pne::gcn8