#pragma once

#include <stddef.h>
#include <stdint.h>

// PS4-specific headers are only available on PS4 SDK
// For host-side testing, we use mock types
#ifndef PNE_HOST_TEST
#include <orbis/libkernel.h>
#include <gnm.h>
#include <gnmx.h>
#else
// Mock GNM types for host testing
namespace sce {
namespace Gnm {
    struct Buffer {};
    struct ComputePipeline {};
    struct CommandBuffer {};
    struct Fence {};
    enum BufferFlags : uint32_t { kCoherent = 1, kUncached = 2 };
    enum BufferType : uint32_t { kBufferTypeBuffer = 0 };
    enum DataFormat : uint32_t { kDataFormatInvalid = 0 };
    enum ResourceMemoryType : uint32_t { kResourceMemoryTypeSystem = 0 };
    enum BufferUsage : uint32_t { kBufferUsageBuffer = 0, kBufferUsageResourceTable = 1, kBufferUsageStorageImage = 2 };
    enum Result : int32_t { kSuccess = 0 };
}
namespace Gnmx {
    struct ComputeShader {};
    struct Toolkit {
        ComputeShader* createComputeShader(const void*, size_t) { return nullptr; }
        void destroyComputeShader(ComputeShader*) {}
        int32_t registerComputePipeline(Gnm::ComputePipeline*, Toolkit*) { return Gnm::kSuccess; }
        int32_t unregisterComputePipeline(Gnm::ComputePipeline*, Toolkit*) { return Gnm::kSuccess; }
        int32_t createBuffer(Gnm::Buffer*, Toolkit*) { return Gnm::kSuccess; }
        int32_t mapBuffer(void**, Gnm::Buffer*) { return Gnm::kSuccess; }
        int32_t unmapBuffer(Gnm::Buffer*) { return Gnm::kSuccess; }
        int32_t destroyBuffer(Gnm::Buffer*, Toolkit*) { return Gnm::kSuccess; }
        int32_t createFence(Gnm::Fence*, Toolkit*, uint32_t, const char*) { return Gnm::kSuccess; }
        int32_t destroyFence(Gnm::Fence*, Toolkit*) { return Gnm::kSuccess; }
        int32_t waitOnFence(Gnm::CommandBuffer*, Gnm::Fence*) { return Gnm::kSuccess; }
        int32_t bindComputePipeline(Gnm::CommandBuffer*, Gnm::ComputePipeline*) { return Gnm::kSuccess; }
        int32_t setComputeUserDataBuffer(Gnm::CommandBuffer*, uint32_t, Gnm::BufferUsage) { return Gnm::kSuccess; }
        int32_t dispatchCompute(Gnm::CommandBuffer*, uint32_t, uint32_t, uint32_t) { return Gnm::kSuccess; }
        int32_t flushBufferCache(void*, size_t) { return Gnm::kSuccess; }
        int32_t invalidateBufferCache(void*, size_t) { return Gnm::kSuccess; }
    };
}
}
#endif

namespace pne::gcn8 {

// Forward declarations
struct BufferAllocation;

// GNM compute pipeline state for neural inference dispatch
struct ComputePipeline {
    sce::Gnmx::ComputeShader* shader = nullptr;
    void* shader_binary = nullptr;
    size_t shader_binary_size = 0;
    sce::Gnm::ComputePipeline pipeline = {};

    // Resource table for descriptor bindings
    sce::Gnm::Buffer resource_table_buffer = {};
    uint32_t* resource_table = nullptr;
    size_t resource_table_size = 0;

    // Input/output buffers
    sce::Gnm::Buffer input_buffer = {};
    sce::Gnm::Buffer output_buffer = {};
    sce::Gnm::Buffer weights_buffer = {};

    // Fence for synchronization
    sce::Gnm::Fence fence = {};

    // Pipeline initialization state
    bool initialized = false;
};

// Buffer allocation result
struct BufferAllocation {
    sce::Gnm::Buffer buffer = {};
    void* gpu_address = nullptr;
    void* cpu_address = nullptr;
    size_t size = 0;
    bool valid = false;
};

// GNM descriptor format constants
enum GnmDataFormat : uint32_t {
    kDataFormatR32Float = 0x2C,
    kDataFormatR32Uint  = 0x4C,
    kDataFormatR16Float = 0x2B,
    kDataFormatR8Unorm  = 0x14,
    kDataFormatRgba8Unorm = 0x87,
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

// Error codes
enum class ComputeError {
    none,
    shader_binary_load_failed,
    pipeline_creation_failed,
    buffer_allocation_failed,
    resource_table_build_failed,
    fence_creation_failed,
    dispatch_failed,
    wait_failed,
    invalid_shader_binary,
    null_argument,
    out_of_memory,
    gnm_error
};

const char* compute_error_string(ComputeError error) noexcept;

// Initialize compute pipeline with shader binary
ComputeError compute_pipeline_init(
    ComputePipeline* pipeline,
    const void* shader_binary,
    size_t shader_binary_size,
    const sce::Gnmx::Toolkit* toolkit
) noexcept;

// Allocate a GPU buffer with CPU mapping for readback
ComputeError compute_buffer_allocate(
    BufferAllocation* allocation,
    size_t size,
    sce::Gnm::BufferUsage usage,
    const char* name,
    const sce::Gnmx::Toolkit* toolkit
) noexcept;

// Free allocated buffer
void compute_buffer_free(BufferAllocation* allocation, const sce::Gnmx::Toolkit* toolkit) noexcept;

// Build resource table from requirements (allocates buffer, sets up layout)
ComputeError compute_resource_table_build(
    ComputePipeline* pipeline,
    const struct BindingRequirement* requirements,
    size_t requirement_count,
    const sce::Gnmx::Toolkit* toolkit
) noexcept;

// Populate resource table with actual buffer/image GPU addresses
ComputeError compute_resource_table_populate(
    ComputePipeline* pipeline,
    const ResourceTableEntry* entries,
    size_t entry_count
) noexcept;

// Dispatch compute shader
ComputeError compute_dispatch(
    const ComputePipeline* pipeline,
    sce::Gnm::CommandBuffer* cmd_buffer,
    uint32_t thread_groups_x,
    uint32_t thread_groups_y,
    uint32_t thread_groups_z
) noexcept;

// Wait for fence completion
ComputeError compute_wait_fence(
    const ComputePipeline* pipeline,
    sce::Gnm::CommandBuffer* cmd_buffer
) noexcept;

// Read back buffer from GPU to CPU
ComputeError compute_readback_buffer(
    const BufferAllocation* allocation,
    const sce::Gnmx::Toolkit* toolkit
) noexcept;

// Cleanup pipeline
void compute_pipeline_cleanup(ComputePipeline* pipeline, const sce::Gnmx::Toolkit* toolkit) noexcept;

} // namespace pne::gcn8