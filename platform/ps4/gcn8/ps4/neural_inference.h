#pragma once

#include <stddef.h>
#include <stdint.h>
#include "compute_pipeline.h"
#include "shader_binaries.h"
#include "block_graph.h"
#include "weight_loader.h"

namespace pne::gcn8 {

// Neural inference configuration
struct InferenceConfig {
    // Input frame dimensions
    uint32_t input_width = 0;
    uint32_t input_height = 0;
    uint32_t output_width = 0;
    uint32_t output_height = 0;

    // Precision mode
    enum class Precision { FP32, FP16_ACCUM } precision = Precision::FP16_ACCUM;

    // Temporal integration
    bool use_temporal = false;
    uint32_t frame_index = 0;

    // Resource table bindings per DLSS-NR 310.8.3 graph
    // 105 execution nodes, 153 tensors
    static constexpr uint32_t kMaxNodes = 105;
    static constexpr uint32_t kMaxTensors = 153;
};

// Block execution context (uses BlockExecutionContext from block_graph.h)
using BlockContext = BlockExecutionContext;

// Neural inference engine state
struct NeuralInferenceEngine {
    // Compute pipelines for each shader type
    ComputePipeline gemm_fp32_pipeline = {};
    ComputePipeline gemm_fp16_pipeline = {};
    ComputePipeline e4m3_decode_pipeline = {};
    ComputePipeline e4m3_encode_pipeline = {};
    ComputePipeline gemm_tiled_pipeline = {};
    // One pipeline per stage kernel (13), indexed by the order in
    // all_stage_infos() (host/stage_sequence.h). block_upsample is a
    // single-kernel block and keeps its own pipeline.
    ComputePipeline stage_pipelines[kStageKernelCount] = {};
    ComputePipeline block_upsample_pipeline = {};

    // Resource table
    sce::Gnm::Buffer resource_table_buffer = {};
    uint32_t* resource_table = nullptr;
    size_t resource_table_size = 0;

    // Block graph
    NeuralBlockGraph block_graph = {};

    // Tensor buffers (pooled, indexed by binding)
    struct TensorBuffer {
        BufferAllocation allocation = {};
        uint32_t binding_index = 0;
        bool in_use = false;
    };
    TensorBuffer tensor_buffers[512] = {};  // Match block graph tensor array
    uint32_t tensor_buffer_count = 0;

    // Frame buffers
    BufferAllocation input_frame = {};
    BufferAllocation output_frame = {};
    BufferAllocation prev_frame = {};  // For temporal

    // Fence for synchronization
    sce::Gnm::Fence frame_fence = {};

    // Execution order (105 nodes from manifest topo_order)
    uint32_t execution_order[NeuralBlockGraph::kMaxNodes] = {};
    uint32_t execution_order_count = 0;

    // State
    InferenceConfig config = {};
    bool initialized = false;
    uint32_t frame_counter = 0;

    // Manifest reference for weight loading
    const ParsedManifest* manifest = nullptr;
    const uint8_t* weights_data = nullptr;
    size_t weights_size = 0;
};

// Error codes for inference
enum class InferenceError {
    none,
    not_initialized,
    shader_not_found,
    pipeline_init_failed,
    buffer_allocation_failed,
    resource_table_failed,
    dispatch_failed,
    synchronization_failed,
    invalid_config,
    tensor_binding_failed,
    out_of_tensor_buffers,
    weight_load_failed,
    manifest_parse_failed
};

const char* inference_error_string(InferenceError error) noexcept;

// Initialize neural inference engine with manifest and weights
InferenceError neural_inference_init(
    NeuralInferenceEngine* engine,
    const InferenceConfig* config,
    const ParsedManifest* manifest,
    const uint8_t* weights_data,
    size_t weights_size,
    const sce::Gnmx::Toolkit* toolkit
) noexcept;

// Execute one inference frame (full 105-node graph from manifest)
InferenceError neural_inference_execute(
    NeuralInferenceEngine* engine,
    const void* input_rgba8,
    size_t input_pitch,
    void* output_rgba8,
    size_t output_pitch,
    sce::Gnm::CommandBuffer* cmd_buffer,
    const sce::Gnmx::Toolkit* toolkit
) noexcept;

// Allocate tensor buffer from pool
InferenceError neural_inference_allocate_tensor(
    NeuralInferenceEngine* engine,
    size_t size,
    uint32_t* out_binding_index,
    const sce::Gnmx::Toolkit* toolkit
) noexcept;

// Release tensor buffer back to pool
void neural_inference_release_tensor(
    NeuralInferenceEngine* engine,
    uint32_t binding_index
) noexcept;

// Wait for frame completion
InferenceError neural_inference_wait_frame(
    NeuralInferenceEngine* engine,
    sce::Gnm::CommandBuffer* cmd_buffer
) noexcept;

// Cleanup
void neural_inference_cleanup(
    NeuralInferenceEngine* engine,
    const sce::Gnmx::Toolkit* toolkit
) noexcept;

// Block execution helpers (called from execute)
InferenceError execute_block(
    const NeuralInferenceEngine* engine,
    const BlockExecutionContext* block,
    sce::Gnm::CommandBuffer* cmd_buffer
) noexcept;

// Populate resource table with frame and tensor bindings
InferenceError neural_inference_populate_resources(
    NeuralInferenceEngine* engine
) noexcept;

// Load weights from manifest into engine's tensor buffers
InferenceError neural_inference_load_weights(
    NeuralInferenceEngine* engine,
    const sce::Gnmx::Toolkit* toolkit
) noexcept;

} // namespace pne::gcn8