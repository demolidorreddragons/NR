#pragma once

/**
 * @file neural_inference.hpp
 * @brief Neural Inference Engine for PS4 Neural Engine
 *
 * Loads and executes OpenDLSS-NR 310.8.3 model (71 blocks, 153 tensors)
 * on PS4 Pro GCN 4.0 via GNM compute shaders.
 *
 * Format-agnostic: parses manifest.json + weights.bin provided by user.
 */

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Configuration (from audit: 71 blocks, 153 tensors, 147MB)
// ============================================================================

#define PNE_MAX_BLOCKS 128
#define PNE_MAX_TENSORS 256
#define PNE_MAX_TENSOR_NAME 128
#define PNE_MAX_BLOCK_NAME 64
#define PNE_MAX_OP_NAME 32
#define PNE_MAX_INPUTS_PER_BLOCK 8
#define PNE_MAX_OUTPUTS_PER_BLOCK 8
#define PNE_MAX_ATTRS_PER_BLOCK 16
#define PNE_WEIGHTS_ALIGNMENT 4096

// ============================================================================
// Data Types (matching OpenDLSS-NR / ONNX)
// ============================================================================

typedef enum PneDataType {
    PNE_DTYPE_UNKNOWN = 0,
    PNE_DTYPE_FLOAT32 = 1,    // FP32
    PNE_DTYPE_FLOAT16 = 2,    // FP16 (primary for inference)
    PNE_DTYPE_INT32 = 3,
    PNE_DTYPE_INT16 = 4,
    PNE_DTYPE_INT8 = 5,
    PNE_DTYPE_UINT8 = 6,
    PNE_DTYPE_BOOL = 7,
    PNE_DTYPE_E4M3 = 8,       // FP8 E4M3 (validated in GCN8 artifact)
    PNE_DTYPE_E5M2 = 9,       // FP8 E5M2
} PneDataType;

typedef enum PneTensorLayout {
    PNE_LAYOUT_UNKNOWN = 0,
    PNE_LAYOUT_NCHW = 1,      // Batch, Channel, Height, Width
    PNE_LAYOUT_NHWC = 2,      // Batch, Height, Width, Channel
    PNE_LAYOUT_OIHW = 3,      // Out, In, Height, Width (conv weights)
    PNE_LAYOUT_HWOI = 4,      // Height, Width, Out, In
    PNE_LAYOUT_SCALAR = 5,    // Single value
    PNE_LAYOUT_VECTOR = 6,    // 1D
} PneTensorLayout;

// ============================================================================
// Manifest Structures (parsed from manifest.json)
// ============================================================================

typedef struct PneTensorShape {
    uint32_t rank;            // Number of dimensions (0-8)
    uint32_t dims[8];         // Dimension sizes
} PneTensorShape;

typedef struct PneTensorRecord {
    char name[PNE_MAX_TENSOR_NAME];
    uint64_t offset;          // Byte offset in weights.bin
    uint64_t size;            // Size in bytes
    PneDataType dtype;
    PneTensorLayout layout;
    PneTensorShape shape;
    uint32_t block_id;        // Which block produces/consumes this
    bool is_input;            // Model input
    bool is_output;           // Model output
    bool is_weight;           // Persistent weight (stays in VRAM)
    bool is_intermediate;     // Temporary (ping-pong buffer)
} PneTensorRecord;

typedef struct PneBlockAttr {
    char key[PNE_MAX_OP_NAME];
    // Value can be int, float, string, or array
    union {
        int64_t i64;
        double f64;
        const char* str;
        struct { const int64_t* data; uint32_t count; } arr_i64;
        struct { const double* data; uint32_t count; } arr_f64;
    } value;
    uint8_t type;  // 0=int, 1=float, 2=string, 3=array_int, 4=array_float
} PneBlockAttr;

typedef struct PneBlockRecord {
    char name[PNE_MAX_BLOCK_NAME];
    char op_type[PNE_MAX_OP_NAME];    // "Conv", "Add", "Relu", "Concat", "Upsample", "LayerNorm", "Attention", etc.
    uint32_t block_id;                // 0-70

    // Input/output tensor names (references to tensor records)
    uint32_t num_inputs;
    char input_names[PNE_MAX_INPUTS_PER_BLOCK][PNE_MAX_TENSOR_NAME];

    uint32_t num_outputs;
    char output_names[PNE_MAX_OUTPUTS_PER_BLOCK][PNE_MAX_TENSOR_NAME];

    // Attributes (kernel parameters: stride, padding, groups, etc.)
    uint32_t num_attrs;
    PneBlockAttr attrs[PNE_MAX_ATTRS_PER_BLOCK];

    // Execution info (filled at runtime)
    uint32_t kernel_index;            // Which compute pipeline to use
    uint32_t dispatch_x, dispatch_y, dispatch_z;
    uint32_t shared_mem_bytes;        // LDS requirement
} PneBlockRecord;

typedef struct PneModelManifest {
    // Header
    uint32_t version_major;
    uint32_t version_minor;
    uint32_t version_patch;
    char model_name[64];
    char source_commit[64];           // e.g., "9d08f41"
    uint64_t weights_sha256[4];       // SHA-256 of weights.bin

    // Counts
    uint32_t block_count;             // 71
    uint32_t tensor_count;            // 153
    uint32_t input_count;
    uint32_t output_count;

    // Records (variable length arrays)
    PneBlockRecord blocks[PNE_MAX_BLOCKS];
    PneTensorRecord tensors[PNE_MAX_TENSORS];

    // Topological order (block execution sequence)
    uint32_t topo_order[PNE_MAX_BLOCKS];
    uint32_t topo_count;

    // Memory requirements
    uint64_t total_weights_size;      // Persistent VRAM for weights
    uint64_t max_intermediate_size;   // Peak scratch VRAM
    uint32_t max_dispatch_threads;    // Max threadgroups
} PneModelManifest;

// ============================================================================
// Runtime Structures
// ============================================================================

typedef struct PneNeuralContext PneNeuralContext;

typedef struct PneTensorBinding {
    // Maps tensor name → actual GPU resource
    PneTensorRecord* record;
    void* gpu_ptr;              // VRAM address (buffer or texture)
    uint64_t gpu_va;            // GPU virtual address
    bool is_bound;
} PneTensorBinding;

typedef struct PneExecutionPlan {
    // Pre-compiled dispatch sequence
    struct PneDispatchStep {
        uint32_t block_id;
        PneComputePipelineHandle pipeline;  // From compute_backend
        PneDescriptorSetHandle desc_set;
        uint32_t group_x, group_y, group_z;
        uint32_t push_constant_size;
        // Input/output tensor bindings for this step
        uint32_t num_input_bindings;
        uint32_t input_binding_indices[PNE_MAX_INPUTS_PER_BLOCK];
        uint32_t num_output_bindings;
        uint32_t output_binding_indices[PNE_MAX_OUTPUTS_PER_BLOCK];
    } steps[PNE_MAX_BLOCKS];
    uint32_t step_count;

    // Memory planning
    uint64_t persistent_vram_size;    // Weights + constants
    uint64_t scratch_vram_size;       // Ping-pong intermediates
    uint32_t num_ping_pong_buffers;   // 2 or 3
} PneExecutionPlan;

// ============================================================================
// Model Loading API
// ============================================================================

/**
 * Load model manifest from JSON file.
 * @param path Path to manifest.json
 * @param out_manifest Output manifest (caller owns, free with pne_manifest_free)
 * @return true on success
 */
bool pne_manifest_load_json(const char* path, PneModelManifest** out_manifest);

/**
 * Load weights binary blob.
 * @param path Path to weights.bin
 * @param manifest Manifest (for validation)
 * @param out_weights_ptr Output pointer to mapped weights (caller unmaps)
 * @param out_weights_size Output size in bytes
 * @return true on success
 */
bool pne_weights_load_bin(const char* path,
                           const PneModelManifest* manifest,
                           void** out_weights_ptr,
                           uint64_t* out_weights_size);

/**
 * Validate weights against manifest (SHA-256, size, tensor bounds).
 */
bool pne_weights_validate(const void* weights_ptr, uint64_t weights_size,
                           const PneModelManifest* manifest);

/**
 * Free manifest.
 */
void pne_manifest_free(PneModelManifest* manifest);

/**
 * Free weights mapping.
 */
void pne_weights_unmap(void* weights_ptr, uint64_t size);

// ============================================================================
// Neural Context (Runtime)
// ============================================================================

/**
 * Create neural inference context.
 * @param compute_ctx Compute backend context
 * @param manifest Loaded manifest
 * @param weights_ptr Mapped weights binary
 * @param weights_size Weights size
 * @return Context handle or NULL
 */
PneNeuralContext* pne_neural_create(void* compute_ctx,
                                     const PneModelManifest* manifest,
                                     const void* weights_ptr,
                                     uint64_t weights_size);

/**
 * Destroy neural context and all resources.
 */
void pne_neural_destroy(PneNeuralContext* ctx);

/**
 * Build execution plan (compile manifest → dispatch sequence).
 * Must be called after create, before first inference.
 */
bool pne_neural_build_plan(PneNeuralContext* ctx);

/**
 * Get execution plan (read-only).
 */
const PneExecutionPlan* pne_neural_get_plan(PneNeuralContext* ctx);

// ============================================================================
// Inference API
// ============================================================================

typedef struct PneInferenceInput {
    // Model inputs (typically: low-res color, motion vectors, depth, jitter, exposure)
    struct {
        const char* tensor_name;
        void* gpu_ptr;          // VRAM pointer to input texture/buffer
        uint64_t gpu_va;
        uint32_t width, height;
        PneDataType dtype;
    } inputs[8];
    uint32_t input_count;

    // Frame metadata
    uint32_t frame_index;
    float jitter_x, jitter_y;
    float exposure_scale;
    float mv_scale;
} PneInferenceInput;

typedef struct PneInferenceOutput {
    // Model outputs (typically: high-res color)
    struct {
        const char* tensor_name;
        void* gpu_ptr;          // VRAM pointer to output texture
        uint64_t gpu_va;
    } outputs[4];
    uint32_t output_count;

    // Timing
    uint64_t gpu_cycles;
    float gpu_ms;
} PneInferenceOutput;

/**
 * Run inference for one frame.
 * Records commands into compute context's current frame command buffer.
 * @param ctx Neural context
 * @param compute_cmd_ctx Compute command context (from pne_compute_begin_frame)
 * @param input Input tensors (must be bound before call)
 * @param output Output tensors (filled on return)
 * @return true on success
 */
bool pne_neural_infer(PneNeuralContext* ctx,
                       void* compute_cmd_ctx,
                       const PneInferenceInput* input,
                       PneInferenceOutput* output);

/**
 * Bind input tensor for current frame.
 * Call before pne_neural_infer for each input.
 */
bool pne_neural_bind_input(PneNeuralContext* ctx,
                            const char* tensor_name,
                            void* gpu_ptr,
                            uint64_t gpu_va,
                            uint32_t width, uint32_t height,
                            PneDataType dtype);

/**
 * Bind output tensor for current frame.
 */
bool pne_neural_bind_output(PneNeuralContext* ctx,
                             const char* tensor_name,
                             void* gpu_ptr,
                             uint64_t gpu_va);

// ============================================================================
// Kernel Registry (Maps op_type → compute pipeline)
// ============================================================================

typedef struct PneKernelRegistry PneKernelRegistry;

/**
 * Create kernel registry.
 * Registers built-in kernels for common ops.
 */
PneKernelRegistry* pne_kernel_registry_create(void* compute_ctx);

/**
 * Destroy kernel registry.
 */
void pne_kernel_registry_destroy(PneKernelRegistry* registry);

/**
 * Register custom kernel for an op_type.
 * @param registry Kernel registry
 * @param op_type Operation name (e.g., "Conv", "Add", "Attention")
 * @param pipeline Compute pipeline handle
 * @param dispatch_func Optional custom dispatch function
 * @return true on success
 */
bool pne_kernel_registry_register(PneKernelRegistry* registry,
                                   const char* op_type,
                                   PneComputePipelineHandle pipeline,
                                   void (*dispatch_func)(void* cmd_ctx, const PneDispatchParams*));

/**
 * Get pipeline for op_type.
 */
PneComputePipelineHandle pne_kernel_registry_get(PneKernelRegistry* registry, const char* op_type);

/**
 * Built-in kernel implementations (defined in neural_kernels.cpp)
 * These map to the 5 validated .sb shaders + generated variants.
 */

// Convolution (im2col + GEMM, or direct)
extern PneComputePipelineHandle pne_kernel_conv2d;
extern PneComputePipelineHandle pne_kernel_depthwise_conv2d;
extern PneComputePipelineHandle pne_kernel_conv_transpose;

// Pointwise ops (fused: Add, Mul, ReLU, Sigmoid, Tanh, etc.)
extern PneComputePipelineHandle pne_kernel_add;
extern PneComputePipelineHandle pne_kernel_mul;
extern PneComputePipelineHandle pne_kernel_relu;
extern PneComputePipelineHandle pne_kernel_sigmoid;
extern PneComputePipelineHandle pne_kernel_tanh;
extern PneComputePipelineHandle pne_kernel_gelu;
extern PneComputePipelineHandle pne_kernel_silu;

// Normalization
extern PneComputePipelineHandle pne_kernel_layernorm;
extern PneComputePipelineHandle pne_kernel_groupnorm;
extern PneComputePipelineHandle pne_kernel_instancenorm;

// Pooling / Upsampling
extern PneComputePipelineHandle pne_kernel_upsample_bilinear;
extern PneComputePipelineHandle pne_kernel_upsample_nearest;
extern PneComputePipelineHandle pne_kernel_pixel_shuffle;
extern PneComputePipelineHandle pne_kernel_avg_pool;
extern PneComputePipelineHandle pne_kernel_max_pool;

// Tensor manipulation
extern PneComputePipelineHandle pne_kernel_concat;
extern PneComputePipelineHandle pne_kernel_split;
extern PneComputePipelineHandle pne_kernel_reshape;
extern PneComputePipelineHandle pne_kernel_transpose;

// Attention (ViT blocks 31-38)
extern PneComputePipelineHandle pne_kernel_attention_qkv;
extern PneComputePipelineHandle pne_kernel_attention_scores;
extern PneComputePipelineHandle pne_kernel_attention_output;

// Quantization (FP8 E4M3 validated)
extern PneComputePipelineHandle pne_kernel_fp8_quantize;
extern PneComputePipelineHandle pne_kernel_fp8_dequantize;

// ============================================================================
// Performance / Debug
// ============================================================================

typedef struct PneNeuralStats {
    uint64_t total_inferences;
    uint64_t total_gpu_cycles;
    uint64_t total_gpu_ms;
    uint64_t peak_vram_used;
    uint64_t current_vram_used;

    // Per-block timing (last inference)
    struct {
        uint32_t block_id;
        uint64_t cycles;
        float ms;
    } block_times[PNE_MAX_BLOCKS];
    uint32_t block_time_count;
} PneNeuralStats;

/**
 * Get neural inference stats.
 */
void pne_neural_get_stats(PneNeuralContext* ctx, PneNeuralStats* out_stats);

/**
 * Reset stats.
 */
void pne_neural_reset_stats(PneNeuralContext* ctx);

/**
 * Dump execution plan (for debugging).
 */
void pne_neural_dump_plan(PneNeuralContext* ctx, const char* output_path);

#ifdef __cplusplus
}
#endif