#pragma once

#include <stddef.h>
#include <stdint.h>
#include "shader_binaries.h"
#include "weight_loader.h"
#include "../host/stage_sequence.h"

namespace pne::gcn8 {

// Block types in the DLSS-NR 310.8.3 graph (from manifest op_type)
enum class BlockType {
    INPUT,          // Input preprocessing (block 0)
    CONV,           // Convolution (blocks 1-22, 39-47, 49-70)
    SPLIT_512,      // Split-512 blocks with 4 layers (blocks 23-30, 40-47)
    VIT_ATTENTION,  // ViT attention layers (blocks 31-38, layer0/layer1)
    VIT_LINEAR,     // ViT linear layers (blocks 31-38, layer2/layer3)
    VIT_LAYERNORM,  // ViT layer norm (blocks 31-38, layer4)
    UPSAMPLE,       // Upsample blocks (blocks 48-49)
    OUTPUT,         // Output block (block 70)
    UNKNOWN
};

// Block execution context with full tensor binding info
struct BlockExecutionContext {
    int32_t node_id = -1;           // Execution node ID (0-105 from topo_order)
    int32_t block_id = -1;          // Block ID from manifest (0-70)
    BlockType type = BlockType::UNKNOWN;
    const char* name = nullptr;     // Block name from manifest

    // Shader to use (first stage of the block sequence, when staged)
    const ShaderBinary* shader = nullptr;

    // Stage sequence for staged blocks (host/stage_sequence.h):
    // pipelines are created per stage and dispatched in order with a
    // barrier between stages. Null for single-kernel blocks.
    const StageSequence* stages = nullptr;
    // Binding holding this block's final output after its last stage
    // (block_final lands in 11, not the monolithic 12).
    uint32_t final_output_binding = 0;

    // Input tensor binding indices (into resource table)
    uint32_t input_bindings[16] = {0};
    uint32_t input_count = 0;

    // Output tensor binding index
    uint32_t output_binding = 0;

    // Weight buffer bindings (for this block)
    uint32_t weight_bindings[16] = {0};
    uint32_t weight_count = 0;

    // Thread group dimensions
    uint32_t groups_x = 8;
    uint32_t groups_y = 8;
    uint32_t groups_z = 1;

    // Tensor sizes (for validation)
    size_t input_sizes[16] = {0};
    size_t output_size = 0;
    size_t weight_sizes[16] = {0};

    // Block-specific parameters
    uint32_t channels = 0;
    bool is_expert = false;

    // Op type from manifest
    char op_type[32] = {0};
};

// Tensor lifetime management
struct TensorLifetime {
    uint32_t binding_index = 0;
    size_t size = 0;
    uint32_t first_use_node = 0;      // First node in topo_order
    uint32_t last_use_node = 0;       // Last node in topo_order
    bool is_weight = false;
    bool is_persistent = false;       // Input/output/prev frames
    bool allocated = false;
    char name[128] = {0};             // Tensor name for debugging
};

// Neural inference block graph (105 execution nodes from manifest)
struct NeuralBlockGraph {
    // Maximum sizes based on manifest
    static constexpr uint32_t kMaxNodes = 106;      // 105 execution nodes (0-105)
    static constexpr uint32_t kMaxTensors = 153;
    static constexpr uint32_t kMaxBlocks = 71;      // Distinct block IDs (0-70)

    // Execution nodes in topological order
    BlockExecutionContext nodes[kMaxNodes] = {};
    uint32_t node_count = 0;

    // Tensor lifetime management (indexed by binding)
    TensorLifetime tensors[512] = {};
    uint32_t tensor_count = 0;

    // Block ID to node mapping (one block can have multiple execution nodes)
    int32_t block_to_first_node[kMaxBlocks] = {};  // First node index for each block
    int32_t block_to_last_node[kMaxBlocks] = {};   // Last node index for each block

    // Resource table binding assignments
    // 0: input frame (storage image)
    // 1: output frame (storage image)
    // 2: prev frame (storage image, for temporal)
    // 3-10: weight buffers (8)
    // 11+: intermediate tensors
    static constexpr uint32_t kBindingInputFrame = 0;
    static constexpr uint32_t kBindingOutputFrame = 1;
    static constexpr uint32_t kBindingPrevFrame = 2;
    static constexpr uint32_t kBindingWeightBase = 3;
    static constexpr uint32_t kBindingWeightCount = 8;
    static constexpr uint32_t kBindingIntermediateStart = 11;

    // Manifest reference for weight loading
    const ParsedManifest* manifest = nullptr;

    // Initialize graph from manifest
    static void initialize_graph(NeuralBlockGraph* graph, const ParsedManifest* manifest);

    // Get execution order (from manifest topo_order)
    static void compute_execution_order(const NeuralBlockGraph* graph, uint32_t* order_out, uint32_t* order_count);

    // Validate graph consistency
    static bool validate_graph(const NeuralBlockGraph* graph);

    // Find tensor by name
    const ManifestTensor* find_tensor(const char* name) const;

    // Find block by ID
    const ManifestBlock* find_block(int32_t block_id) const;

    // Get tensor binding for a tensor name
    uint32_t get_tensor_binding(const char* tensor_name) const;

    // Allocate tensor binding
    uint32_t allocate_tensor_binding(const char* name, size_t size, bool is_weight, bool is_persistent);

    // Release tensor binding
    void release_tensor_binding(uint32_t binding);
};

// Convert manifest op_type to BlockType
BlockType manifest_op_type_to_block_type(const char* op_type, int32_t block_id, int layer);

// Get channels for a block
uint32_t get_block_channels_from_manifest(const ParsedManifest* manifest, int32_t block_id);

// Get shader for block type
const ShaderBinary* get_shader_for_manifest_block(BlockType type, bool expert);

// Stage sequence for a block type, or nullptr for single-kernel blocks
const StageSequence* get_stage_sequence_for_block_type(BlockType type);

} // namespace pne::gcn8