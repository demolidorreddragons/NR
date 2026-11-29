#pragma once

/**
 * @file compute_backend.hpp
 * @brief GNM Compute Backend for PS4 Neural Engine
 *
 * Async compute pipeline infrastructure for neural inference.
 * Manages compute queues, pipelines, descriptors, and synchronization.
 */

#include <gnm.h>
#include <gnmx.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Configuration
// ============================================================================

#define PNE_MAX_COMPUTE_PIPELINES 32
#define PNE_MAX_DESCRIPTOR_SETS 16
#define PNE_MAX_BINDINGS_PER_SET 32
#define PNE_MAX_CONSTANT_BUFFERS 8
#define PNE_MAX_SHADER_RESOURCES 64
#define PNE_MAX_UNORDERED_ACCESS 16
#define PNE_COMPUTE_QUEUE_SIZE 64

// ============================================================================
// Types
// ============================================================================

/** Compute shader stage (single stage for compute) */
typedef struct PneComputeShader {
    const uint8_t* bytecode;      // Compiled .sb binary
    uint32_t bytecode_size;
    const char* entry_point;      // Entry function name
} PneComputeShader;

/** Pipeline description */
typedef struct PneComputePipelineDesc {
    PneComputeShader shader;
    // Root signature / descriptor set layout
    struct {
        uint32_t num_sets;
        struct {
            uint32_t num_bindings;
            struct {
                uint32_t binding;
                uint32_t type;        // 0=SRV, 1=UAV, 2=CBV, 3=Sampler
                uint32_t count;       // Array size
                uint32_t register_space;
            } bindings[PNE_MAX_BINDINGS_PER_SET];
        } sets[PNE_MAX_DESCRIPTOR_SETS];
    } layout;

    // Push constants (root constants)
    uint32_t push_constant_size;
    uint32_t push_constant_register_space;
} PneComputePipelineDesc;

/** Opaque pipeline handle */
typedef struct PneComputePipeline* PneComputePipelineHandle;

/** Descriptor set handle */
typedef struct PneDescriptorSet* PneDescriptorSetHandle;

/** Buffer handle (unified for vertex/index/constant/structured) */
typedef struct PneBuffer {
    Gnm::Buffer gnm_buffer;
    void* cpu_mapped_ptr;       // If CPU visible
    uint64_t gpu_va;            // GPU virtual address
    uint32_t size;
    uint32_t stride;            // For structured buffers
    uint32_t flags;             // CPU_VISIBLE, GPU_ONLY, etc.
} PneBuffer;

/** Texture handle */
typedef struct PneTexture {
    Gnm::Texture gnm_texture;
    Gnm::TextureView view;      // For SRV/UAV
    uint32_t width, height, depth;
    uint32_t mip_levels;
    uint32_t array_size;
    uint32_t format;
    uint32_t flags;
} PneTexture;

/** Descriptor set update */
typedef struct PneDescriptorWrite {
    PneDescriptorSetHandle set;
    uint32_t binding;
    uint32_t array_index;
    uint32_t type;              // 0=SRV, 1=UAV, 2=CBV, 3=Sampler
    union {
        struct { PneBuffer* buffer; uint32_t offset; uint32_t range; } buffer;
        struct { PneTexture* texture; uint32_t mip_level; uint32_t array_slice; } texture;
        struct { Gnm::Sampler* sampler; } sampler;
    };
} PneDescriptorWrite;

/** Dispatch parameters */
typedef struct PneDispatchParams {
    PneComputePipelineHandle pipeline;
    PneDescriptorSetHandle descriptor_sets[PNE_MAX_DESCRIPTOR_SETS];
    uint32_t num_descriptor_sets;
    void* push_constants;
    uint32_t push_constant_size;
    uint32_t group_x, group_y, group_z;
} PneDispatchParams;

/** Synchronization primitives */
typedef struct PneFence {
    Gnm::Fence gnm_fence;
    uint64_t cpu_value;         // For timeline semaphores (emulated)
} PneFence;

typedef struct PneSemaphore {
    Gnm::Semaphore gnm_sema;
} PneSemaphore;

// ============================================================================
// Context & Initialization
// ============================================================================

/** Compute context - one per PRX */
typedef struct PneComputeContext PneComputeContext;

/**
 * Create compute context.
 * @param device GNM device (from game context or created)
 * @param max_frames_in_flight Frames to buffer (2-3)
 * @return Context handle or NULL
 */
PneComputeContext* pne_compute_create(Gnm::Device* device, uint32_t max_frames_in_flight);

/**
 * Destroy compute context and all resources.
 */
void pne_compute_destroy(PneComputeContext* ctx);

/**
 * Get GNM device from context.
 */
Gnm::Device* pne_compute_get_device(PneComputeContext* ctx);

// ============================================================================
// Pipeline Management
// ============================================================================

/**
 * Create compute pipeline from .sb binary.
 * @param ctx Compute context
 * @param desc Pipeline description
 * @param out_pipeline Output pipeline handle
 * @return true on success
 */
bool pne_compute_create_pipeline(PneComputeContext* ctx,
                                  const PneComputePipelineDesc* desc,
                                  PneComputePipelineHandle* out_pipeline);

/**
 * Destroy compute pipeline.
 */
void pne_compute_destroy_pipeline(PneComputeContext* ctx, PneComputePipelineHandle pipeline);

/**
 * Get pipeline info (VGPR, SGPR, LDS usage, etc.)
 */
bool pne_compute_get_pipeline_info(PneComputePipelineHandle pipeline,
                                    uint32_t* out_vgpr,
                                    uint32_t* out_sgpr,
                                    uint32_t* out_lds_bytes);

// ============================================================================
// Resource Management
// ============================================================================

/** Buffer creation flags */
enum PneBufferFlags {
    PNE_BUFFER_FLAG_NONE = 0,
    PNE_BUFFER_FLAG_CPU_VISIBLE = 1 << 0,
    PNE_BUFFER_FLAG_GPU_ONLY = 1 << 1,
    PNE_BUFFER_FLAG_STRUCTURED = 1 << 2,
    PNE_BUFFER_FLAG_RAW = 1 << 3,
    PNE_BUFFER_FLAG_CONSTANT = 1 << 4,
    PNE_BUFFER_FLAG_INDIRECT_ARGS = 1 << 5,
};

/**
 * Create buffer.
 */
bool pne_compute_create_buffer(PneComputeContext* ctx,
                                uint32_t size,
                                uint32_t stride,
                                uint32_t flags,
                                PneBuffer** out_buffer);

/**
 * Destroy buffer.
 */
void pne_compute_destroy_buffer(PneComputeContext* ctx, PneBuffer* buffer);

/**
 * Map buffer for CPU access (if CPU_VISIBLE).
 */
void* pne_compute_map_buffer(PneComputeContext* ctx, PneBuffer* buffer);

/**
 * Unmap buffer.
 */
void pne_compute_unmap_buffer(PneComputeContext* ctx, PneBuffer* buffer);

/**
 * Create texture (2D).
 */
bool pne_compute_create_texture2d(PneComputeContext* ctx,
                                   uint32_t width, uint32_t height,
                                   uint32_t format,  // Gnm::DataFormat
                                   uint32_t mip_levels,
                                   uint32_t flags,
                                   PneTexture** out_texture);

/**
 * Destroy texture.
 */
void pne_compute_destroy_texture(PneComputeContext* ctx, PneTexture* texture);

// ============================================================================
// Descriptor Sets
// ============================================================================

/**
 * Create descriptor set from pipeline layout.
 */
bool pne_compute_create_descriptor_set(PneComputeContext* ctx,
                                        PneComputePipelineHandle pipeline,
                                        uint32_t set_index,
                                        PneDescriptorSetHandle* out_set);

/**
 * Update descriptor set.
 */
void pne_compute_update_descriptor_sets(PneComputeContext* ctx,
                                         const PneDescriptorWrite* writes,
                                         uint32_t num_writes);

/**
 * Destroy descriptor set.
 */
void pne_compute_destroy_descriptor_set(PneComputeContext* ctx, PneDescriptorSetHandle set);

// ============================================================================
// Command Recording & Dispatch
// ============================================================================

/** Frame command context (per-frame recording) */
typedef struct PneCommandContext PneCommandContext;

/**
 * Begin frame command recording.
 * Returns a command context for this frame.
 */
PneCommandContext* pne_compute_begin_frame(PneComputeContext* ctx);

/**
 * End frame command recording and submit to compute queue.
 * @param cmd_ctx Command context from begin_frame
 * @param wait_fences Fences to wait on before execute
 * @param num_wait_fences
 * @param signal_fences Fences to signal after execute
 * @param num_signal_fences
 * @return Submitted fence
 */
PneFence* pne_compute_end_frame(PneCommandContext* cmd_ctx,
                                 PneFence** wait_fences, uint32_t num_wait_fences,
                                 PneFence** signal_fences, uint32_t num_signal_fences);

/**
 * Dispatch compute work.
 * Records dispatch into current frame's command buffer.
 */
void pne_compute_dispatch(PneCommandContext* cmd_ctx, const PneDispatchParams* params);

/**
 * Insert barrier (resource transitions, cache flushes).
 */
void pne_compute_barrier(PneCommandContext* cmd_ctx,
                          uint32_t num_buffer_barriers, const Gnm::BufferBarrier* buffer_barriers,
                          uint32_t num_texture_barriers, const Gnm::TextureBarrier* texture_barriers,
                          uint32_t num_global_barriers, const Gnm::GlobalBarrier* global_barriers);

/**
 * Copy texture to buffer (readback).
 */
void pne_compute_copy_texture_to_buffer(PneCommandContext* cmd_ctx,
                                         PneTexture* src_texture,
                                         PneBuffer* dst_buffer,
                                         uint32_t mip_level, uint32_t array_slice);

/**
 * Copy buffer to texture (upload).
 */
void pne_compute_copy_buffer_to_texture(PneCommandContext* cmd_ctx,
                                         PneBuffer* src_buffer,
                                         PneTexture* dst_texture,
                                         uint32_t mip_level, uint32_t array_slice);

// ============================================================================
// Synchronization
// ============================================================================

/**
 * Create fence.
 */
bool pne_compute_create_fence(PneComputeContext* ctx, PneFence** out_fence);

/**
 * Destroy fence.
 */
void pne_compute_destroy_fence(PneComputeContext* ctx, PneFence* fence);

/**
 * Wait for fence on CPU (blocking).
 */
bool pne_compute_wait_fence(PneComputeContext* ctx, PneFence* fence, uint32_t timeout_us);

/**
 * Check fence status (non-blocking).
 */
bool pne_compute_check_fence(PneFence* fence);

/**
 * Signal fence from CPU (for timeline emulation).
 */
void pne_compute_signal_fence(PneFence* fence, uint64_t value);

/**
 * Create semaphore.
 */
bool pne_compute_create_semaphore(PneComputeContext* ctx, PneSemaphore** out_sema);

/**
 * Destroy semaphore.
 */
void pne_compute_destroy_semaphore(PneComputeContext* ctx, PneSemaphore* sema);

// ============================================================================
// Shader Loading (from .sb binaries)
// ============================================================================

/**
 * Load compiled shader binary (.sb file).
 * @param path Path to .sb file
 * @param out_bytecode Output bytecode pointer (owned by caller, free with pne_shader_free)
 * @param out_size Output bytecode size
 * @return true on success
 */
bool pne_shader_load_sb(const char* path, uint8_t** out_bytecode, uint32_t* out_size);

/**
 * Free shader bytecode.
 */
void pne_shader_free(uint8_t* bytecode);

/**
 * Validate shader binary (check CRC, ISA, etc.)
 */
bool pne_shader_validate(const uint8_t* bytecode, uint32_t size);

// ============================================================================
// Performance / Debug
// ============================================================================

/** GPU timestamp query */
typedef struct PneTimestampQuery {
    Gnm::TimestampQuery gnm_query;
    uint64_t start_value;
    uint64_t end_value;
    bool resolved;
} PneTimestampQuery;

/**
 * Begin timestamp query.
 */
void pne_compute_timestamp_begin(PneCommandContext* cmd_ctx, PneTimestampQuery* query);

/**
 * End timestamp query.
 */
void pne_compute_timestamp_end(PneCommandContext* cmd_ctx, PneTimestampQuery* query);

/**
 * Resolve timestamp (blocking).
 */
uint64_t pne_compute_timestamp_resolve(PneComputeContext* ctx, PneTimestampQuery* query);

/**
 * Get compute queue stats.
 */
void pne_compute_get_stats(PneComputeContext* ctx,
                            uint64_t* out_total_dispatches,
                            uint64_t* out_total_cycles,
                            uint64_t* out_avg_cycles_per_dispatch);

#ifdef __cplusplus
}
#endif