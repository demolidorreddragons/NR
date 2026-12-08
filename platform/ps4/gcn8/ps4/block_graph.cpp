#include "block_graph.h"
#include "shader_binaries.h"
#include "weight_loader.h"
#include <cstring>
#include <algorithm>

namespace pne::gcn8 {

// Helper: Calculate fused block end size (from validate_model_manifest.py)
static size_t fused_end(size_t c) {
    auto align_up = [](size_t v, size_t a) { return (v + a - 1) / a * a; };
    size_t heads = c / 32;
    bool expert = c >= 64;
    size_t count = expert ? c / 32 : 0;
    size_t expand = expert ? count * c * 128 : c * 128;
    size_t weights = expand + (expert ? (count * 128 * 32 + count * 32 * c) : 128 * c);
    size_t ffn_skip = weights + 16;
    size_t qkv = ffn_skip + c * 2 + 16;
    size_t relative = qkv + 3 * c * c;
    size_t scale = relative + heads * 8192;
    size_t projection = scale + align_up(heads * 4, 16);
    size_t attention_skip = projection + c * c;
    return attention_skip + c * 2;
}

// Helper: Calculate upsample size
static size_t upsample_size(size_t input_channels, size_t c) {
    auto align_up = [](size_t v, size_t a) { return (v + a - 1) / a * a; };
    size_t heads = c / 32;
    bool expert = c >= 64;
    size_t count = expert ? c / 32 : 0;
    size_t expand = expert ? count * c * 128 : c * 128;
    size_t weights = expand + (expert ? (count * 128 * 32 + count * 32 * c) : 128 * c);
    size_t narrow_padding = (c == 32) ? 16 : 0;
    size_t ffn_skip = weights + input_channels * c + narrow_padding;
    size_t transition_scale = ffn_skip + c * 2 + narrow_padding;
    size_t qkv = transition_scale + c * 2;
    size_t relative = qkv + 3 * c * c;
    size_t scale = relative + heads * 8192;
    size_t projection = scale + align_up(heads * 4, 16);
    size_t attention_skip = projection + c * c;
    return attention_skip + c * 2 + 16;
}

BlockType manifest_op_type_to_block_type(const char* op_type, int32_t block_id, int layer) {
    if (!op_type) return BlockType::UNKNOWN;

    if (std::strcmp(op_type, "Input") == 0) {
        return BlockType::INPUT;
    }
    if (std::strcmp(op_type, "Output") == 0) {
        return BlockType::UNKNOWN;  // Handled separately
    }
    if (std::strcmp(op_type, "Conv") == 0) {
        // Check if it's a ViT block (31-38)
        if (block_id >= 31 && block_id <= 38) {
            if (layer == 0 || layer == 1) return BlockType::VIT_ATTENTION;
            if (layer == 2 || layer == 3) return BlockType::VIT_LINEAR;
            if (layer == 4) return BlockType::VIT_LAYERNORM;
        }
        // Check if it's split-512 (blocks 23-30, 40-47)
        if ((block_id >= 23 && block_id <= 30) || (block_id >= 40 && block_id <= 47)) {
            return BlockType::SPLIT_512;
        }
        // Check if it's upsample (blocks 48-49, 50-70 are Conv but actually upsample)
        if (block_id >= 48 && block_id <= 69) {
            return BlockType::UPSAMPLE;
        }
        return BlockType::CONV;
    }
    if (std::strcmp(op_type, "Attention") == 0) {
        return BlockType::VIT_ATTENTION;
    }
    if (std::strcmp(op_type, "Linear") == 0) {
        return BlockType::VIT_LINEAR;
    }
    if (std::strcmp(op_type, "LayerNorm") == 0) {
        return BlockType::VIT_LAYERNORM;
    }
    return BlockType::UNKNOWN;
}

uint32_t get_block_channels_from_manifest(const ParsedManifest* manifest, int32_t block_id) {
    // Channel configuration from DLSS-NR 310.8.3
    if (block_id == 0) return 32;
    if (block_id >= 1 && block_id <= 4) return 32;
    if (block_id >= 5 && block_id <= 8) return 64;
    if (block_id >= 9 && block_id <= 14) return 128;
    if (block_id >= 15 && block_id <= 22) return 256;
    if (block_id >= 23 && block_id <= 30) return 512;
    if (block_id >= 31 && block_id <= 38) return 1024;
    if (block_id == 39) return 512;
    if (block_id >= 40 && block_id <= 47) return 512;
    if (block_id >= 48 && block_id <= 55) return 256;
    if (block_id >= 56 && block_id <= 61) return 128;
    if (block_id >= 62 && block_id <= 65) return 64;
    if (block_id >= 66 && block_id <= 69) return 32;
    if (block_id == 70) return 32;
    return 32;
}

const StageSequence* get_stage_sequence_for_block_type(BlockType type) {
    switch (type) {
        case BlockType::INPUT: return stage_sequence_for(StageBlock::input);
        case BlockType::SPLIT_512: return stage_sequence_for(StageBlock::split_512);
        case BlockType::VIT_ATTENTION:
        case BlockType::VIT_LINEAR:
        case BlockType::VIT_LAYERNORM: return stage_sequence_for(StageBlock::vit);
        case BlockType::UPSAMPLE: return stage_sequence_for(StageBlock::upsample);
        case BlockType::OUTPUT: return stage_sequence_for(StageBlock::final);
        case BlockType::CONV:
        case BlockType::UNKNOWN:
        default: return nullptr;
    }
}

const ShaderBinary* get_shader_for_manifest_block(BlockType type, bool expert) {
    // Staged blocks dispatch their stage sequence (see
    // get_stage_sequence_for_block_type); node->shader keeps the
    // first stage for threadgroup defaults and validation.
    if (const StageSequence* seq = get_stage_sequence_for_block_type(type)) {
        return find_shader_binary(seq->stages[0].shader_name);
    }
    switch (type) {
        case BlockType::CONV:
            return expert ? find_shader_binary("gemm_fp16_accum") : find_shader_binary("gemm_fp32");
        case BlockType::UNKNOWN:
        default:
            return find_shader_binary("gemm_fp32");
    }
    return find_shader_binary("gemm_fp32");
}

// Helper to extract layer number from tensor name (e.g., "block31.layer0.layer" -> 0)
static int extract_layer_from_name(const char* name) {
    const char* layer_str = std::strstr(name, ".layer");
    if (!layer_str) return -1;
    layer_str += 6;  // Skip ".layer"
    return std::atoi(layer_str);
}

// Helper to get tensor size from manifest
static size_t get_tensor_size_from_manifest(const ParsedManifest* manifest, const char* tensor_name) {
    const ManifestTensor* tensor = find_tensor_by_name(manifest, tensor_name);
    if (tensor) return tensor->size;
    return 0;
}

// Helper to get tensor binding for a tensor name
static uint32_t get_tensor_binding_internal(const NeuralBlockGraph* graph, const char* tensor_name) {
    for (uint32_t i = 0; i < graph->tensor_count; ++i) {
        if (std::strcmp(graph->tensors[i].name, tensor_name) == 0) {
            return graph->tensors[i].binding_index;
        }
    }
    return UINT32_MAX;
}

void NeuralBlockGraph::initialize_graph(NeuralBlockGraph* graph, const ParsedManifest* manifest) {
    if (!graph || !manifest) return;

    std::memset(graph, 0, sizeof(NeuralBlockGraph));
    graph->manifest = manifest;

    // Initialize block_to_first_node and block_to_last_node
    for (uint32_t i = 0; i < kMaxBlocks; ++i) {
        graph->block_to_first_node[i] = -1;
        graph->block_to_last_node[i] = -1;
    }

    // Pre-allocate tensor bindings for persistent resources
    uint32_t next_binding = kBindingIntermediateStart;

    // Persistent frame buffers
    graph->allocate_tensor_binding("input_frame", 1024*1024*4, false, true);  // Binding 0
    graph->allocate_tensor_binding("output_frame", 1024*1024*4, false, true);  // Binding 1
    graph->allocate_tensor_binding("prev_frame", 1024*1024*4, false, true);    // Binding 2

    // Weight buffers (8 bindings: 3-10)
    for (uint32_t i = 0; i < kBindingWeightCount; ++i) {
        graph->allocate_tensor_binding("weight", 1024*1024, true, true);  // ~1MB each
    }

    // Initialize execution nodes from manifest topo_order
    graph->node_count = manifest->topo_count;

    for (uint32_t node_idx = 0; node_idx < manifest->topo_count; ++node_idx) {
        int32_t node_id = manifest->topo_order[node_idx];
        BlockExecutionContext* node = &graph->nodes[node_idx];

        // Find the manifest block for this node
        const ManifestBlock* block = find_block_by_id(manifest, node_id);
        if (!block) continue;

        node->node_id = node_id;
        node->block_id = block->block_id;
        std::strncpy(node->name, block->name, 63);
        std::strncpy(node->op_type, block->op_type, 31);

        // Determine layer from node name (e.g., "block31.layer0" -> layer 0)
        int layer = -1;
        const char* layer_str = std::strstr(block->name, ".layer");
        if (layer_str) {
            layer = std::atoi(layer_str + 6);
        }

        node->type = manifest_op_type_to_block_type(block->op_type, block->block_id, layer);
        node->channels = get_block_channels_from_manifest(manifest, block->block_id);
        node->is_expert = (node->channels >= 64);
        node->shader = get_shader_for_manifest_block(node->type, node->is_expert);
        node->stages = get_stage_sequence_for_block_type(node->type);
        node->final_output_binding = node->stages
            ? node->stages->final_output_binding
            : node->output_binding;

        // Set thread group dimensions
        if (node->shader) {
            node->groups_x = node->shader->threadgroup_x;
            node->groups_y = node->shader->threadgroup_y;
            node->groups_z = node->shader->threadgroup_z;
        } else {
            node->groups_x = 8;
            node->groups_y = 8;
            node->groups_z = 1;
        }

        // Map input tensors to bindings
        node->input_count = 0;
        for (uint32_t i = 0; i < block->input_count && i < 16; ++i) {
            const char* input_name = block->input_names[i];
            uint32_t binding = graph->get_tensor_binding(input_name);
            if (binding != UINT32_MAX) {
                node->input_bindings[i] = binding;
            } else {
                // Allocate new binding for this tensor
                size_t tensor_size = 0;
                const ManifestTensor* tensor = find_tensor_by_name(&manifest, input_name);
                if (tensor) tensor_size = tensor->size;
                binding = graph->allocate_tensor_binding(input_name, tensor_size, false, false);
            }
            node->input_bindings[node->input_count++] = binding;
        }

        // Map output tensor to binding
        if (block->output_count > 0) {
            const char* output_name = block->output_names[0];
            uint32_t binding = graph->get_tensor_binding(output_name);
            if (binding == UINT32_MAX) {
                size_t tensor_size = 0;
                const ManifestTensor* tensor = find_tensor_by_name(&manifest, output_name);
                if (tensor) tensor_size = tensor->size;
                binding = graph->allocate_tensor_binding(output_name, tensor_size, false, false);
            }
            node->output_binding = binding;
        }

        // Weight bindings (3-10)
        node->weight_count = 0;
        // Weights are assigned per-block, not per-node
        // For now, assign sequential weight bindings
        // Real implementation would map specific weight tensors

        // Update block_to_first_node and block_to_last_node
        int32_t block_id = block->block_id;
        if (block_id >= 0 && block_id < (int)kMaxBlocks) {
            if (graph->block_to_first_node[block_id] == -1) {
                graph->block_to_first_node[block_id] = node_idx;
            }
            graph->block_to_last_node[block_id] = node_idx;
        }
    }

    // Second pass: update tensor lifetimes
    for (uint32_t node_idx = 0; node_idx < manifest->topo_count; ++node_idx) {
        const BlockExecutionContext* node = &graph->nodes[node_idx];

        // Update first/last use for input tensors
        for (uint32_t i = 0; i < node->input_count; ++i) {
            uint32_t binding = node->input_bindings[i];
            if (binding < 512 && graph->tensors[binding].allocated) {
                if (graph->tensors[binding].first_use_node == 0 && node_idx > 0) {
                    graph->tensors[binding].first_use_node = node_idx;
                }
                graph->tensors[binding].last_use_node = node_idx;
            }
        }

        // Update for output tensor
        if (node->output_binding < 512 && graph->tensors[node->output_binding].allocated) {
            graph->tensors[node->output_binding].first_use_node = node_idx;
            graph->tensors[node->output_binding].last_use_node = node_idx;
        }
    }

    // Compute execution order
    compute_execution_order(graph, graph->nodes[0].input_bindings, &graph->node_count);
}

void NeuralBlockGraph::compute_execution_order(const NeuralBlockGraph* graph, uint32_t* order_out, uint32_t* order_count) {
    if (!graph || !order_out || !order_count) return;

    // Execution order is simply the topo_order from manifest
    if (graph->manifest && graph->manifest->topo_count > 0) {
        for (uint32_t i = 0; i < graph->manifest->topo_count && i < kMaxNodes; ++i) {
            order_out[i] = i;  // Nodes are already in topological order
        }
        *order_count = graph->manifest->topo_count;
    } else {
        // Fallback: sequential 0 to node_count-1
        for (uint32_t i = 0; i < graph->node_count; ++i) {
            order_out[i] = i;
        }
        *order_count = graph->node_count;
    }
}

bool NeuralBlockGraph::validate_graph(const NeuralBlockGraph* graph) {
    if (!graph) return false;

    // Check all nodes have valid shaders
    for (uint32_t i = 0; i < graph->node_count; ++i) {
        const BlockExecutionContext& node = graph->nodes[i];
        if (!node.shader) return false;
        if (node.node_id != (int32_t)i) return false;  // Should match topo order
    }

    // Check tensor bindings are valid
    for (uint32_t i = 0; i < 512; ++i) {
        const TensorLifetime& tensor = graph->tensors[i];
        if (tensor.allocated) {
            if (tensor.binding_index != i) return false;
            if (tensor.first_use_node >= graph->node_count) return false;
            if (tensor.last_use_node >= graph->node_count) return false;
            if (tensor.first_use_node > tensor.last_use_node) return false;
        }
    }

    // Check output frame is bound
    bool output_bound = false;
    for (uint32_t i = 0; i < graph->node_count; ++i) {
        if (graph->nodes[i].output_binding == kBindingOutputFrame) {
            output_bound = true;
            break;
        }
    }
    if (!output_bound) return false;

    // Check input frame is bound
    bool input_bound = false;
    for (uint32_t i = 0; i < graph->node_count; ++i) {
        for (uint32_t j = 0; j < graph->nodes[i].input_count; ++j) {
            if (graph->nodes[i].input_bindings[j] == kBindingInputFrame) {
                input_bound = true;
                break;
            }
        }
    }
    if (!input_bound) return false;

    return true;
}

const ManifestTensor* NeuralBlockGraph::find_tensor(const char* name) const {
    if (!manifest || !name) return nullptr;
    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        if (std::strcmp(manifest->tensors[i].name, name) == 0) {
            return &manifest->tensors[i];
        }
    }
    return nullptr;
}

const ManifestBlock* NeuralBlockGraph::find_block(int32_t block_id) const {
    if (!manifest) return nullptr;
    for (uint32_t i = 0; i < manifest->block_count; ++i) {
        if (manifest->blocks[i].block_id == block_id) {
            return &manifest->blocks[i];
        }
    }
    return nullptr;
}

uint32_t NeuralBlockGraph::get_tensor_binding(const char* tensor_name) const {
    return get_tensor_binding_internal(this, tensor_name);
}

uint32_t NeuralBlockGraph::allocate_tensor_binding(const char* name, size_t size, bool is_weight, bool is_persistent) {
    if (!name) return UINT32_MAX;

    // Check if already allocated
    for (uint32_t i = 0; i < tensor_count; ++i) {
        if (std::strcmp(tensors[i].name, name) == 0) {
            return tensors[i].binding_index;
        }
    }

    if (tensor_count >= 512) return UINT32_MAX;

    uint32_t binding = tensor_count;
    TensorLifetime* tensor = &tensors[tensor_count++];
    tensor->binding_index = binding;
    tensor->size = size;
    tensor->is_weight = is_weight;
    tensor->is_persistent = is_persistent;
    tensor->allocated = true;
    std::strncpy(tensor->name, name, sizeof(tensor->name) - 1);

    return binding;
}

void NeuralBlockGraph::release_tensor_binding(uint32_t binding) {
    if (binding >= 512) return;
    if (tensors[binding].allocated) {
        tensors[binding].allocated = false;
        tensors[binding].name[0] = '\0';
        if (tensor_count > 0) tensor_count--;
    }
}

} // namespace pne::gcn8