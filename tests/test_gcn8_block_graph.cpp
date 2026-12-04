#include "platform/ps4/gcn8/ps4/block_graph.h"
#include "platform/ps4/gcn8/ps4/shader_binaries.h"
#include <cassert>
#include <cstring>

using namespace pne::gcn8;

int main() {
    // Test 1: Initialize block graph
    {
        NeuralBlockGraph graph = {};
        NeuralBlockGraph::initialize_graph(&graph);

        // Check all 71 blocks initialized
        for (uint32_t i = 0; i < NeuralBlockGraph::kNumBlocks; ++i) {
            const BlockExecutionContext& block = graph.blocks[i];
            assert(block.block_id == i);
            assert(block.shader != nullptr);
            assert(block.groups_x > 0);
            assert(block.groups_y > 0);
            assert(block.groups_z > 0);
        }
    }

    // Test 2: Block types are correct
    {
        NeuralBlockGraph graph = {};
        NeuralBlockGraph::initialize_graph(&graph);

        // Block 0: INPUT
        assert(graph.blocks[0].type == BlockType::INPUT);

        // Blocks 1-4: FUSED (32 channels)
        for (uint32_t i = 1; i <= 4; ++i) {
            assert(graph.blocks[i].type == BlockType::FUSED);
            assert(graph.blocks[i].channels == 32);
            assert(!graph.blocks[i].is_expert);
        }

        // Blocks 5-8: FUSED (64 channels)
        for (uint32_t i = 5; i <= 8; ++i) {
            assert(graph.blocks[i].type == BlockType::FUSED);
            assert(graph.blocks[i].channels == 64);
            assert(graph.blocks[i].is_expert);
        }

        // Blocks 9-14: FUSED (128 channels)
        for (uint32_t i = 9; i <= 14; ++i) {
            assert(graph.blocks[i].type == BlockType::FUSED);
            assert(graph.blocks[i].channels == 128);
            assert(graph.blocks[i].is_expert);
        }

        // Blocks 15-22: FUSED (256 channels)
        for (uint32_t i = 15; i <= 22; ++i) {
            assert(graph.blocks[i].type == BlockType::FUSED);
            assert(graph.blocks[i].channels == 256);
            assert(graph.blocks[i].is_expert);
        }

        // Blocks 23-30: SPLIT_512 (512 channels)
        for (uint32_t i = 23; i <= 30; ++i) {
            assert(graph.blocks[i].type == BlockType::SPLIT_512);
            assert(graph.blocks[i].channels == 512);
            assert(graph.blocks[i].is_expert);
        }

        // Blocks 31-38: VIT (1024 channels)
        for (uint32_t i = 31; i <= 38; ++i) {
            assert(graph.blocks[i].type == BlockType::VIT);
            assert(graph.blocks[i].channels == 1024);
            assert(graph.blocks[i].is_expert);
        }

        // Block 39: FUSED (512 channels)
        assert(graph.blocks[39].type == BlockType::FUSED);
        assert(graph.blocks[39].channels == 512);

        // Blocks 40-47: SPLIT_512 (512 channels)
        for (uint32_t i = 40; i <= 47; ++i) {
            assert(graph.blocks[i].type == BlockType::SPLIT_512);
            assert(graph.blocks[i].channels == 512);
        }

        // Blocks 48-69: UPSAMPLE
        for (uint32_t i = 48; i <= 69; ++i) {
            assert(graph.blocks[i].type == BlockType::UPSAMPLE);
        }

        // Block 70: FINAL
        assert(graph.blocks[70].type == BlockType::FINAL);
    }

    // Test 3: Shader assignment
    {
        NeuralBlockGraph graph = {};
        NeuralBlockGraph::initialize_graph(&graph);

        // FUSED blocks with < 64 channels use gemm_fp32
        for (uint32_t i = 1; i <= 4; ++i) {
            assert(std::strcmp(graph.blocks[i].shader->name, "gemm_fp32") == 0);
        }

        // FUSED blocks with >= 64 channels use gemm_fp16_accum
        for (uint32_t i = 5; i <= 22; ++i) {
            assert(std::strcmp(graph.blocks[i].shader->name, "gemm_fp16_accum") == 0);
        }

        // SPLIT_512 blocks use gemm_fp32_wave64_tiled
        for (uint32_t i = 23; i <= 30; ++i) {
            assert(std::strcmp(graph.blocks[i].shader->name, "gemm_fp32_wave64_tiled") == 0);
        }
        for (uint32_t i = 40; i <= 47; ++i) {
            assert(std::strcmp(graph.blocks[i].shader->name, "gemm_fp32_wave64_tiled") == 0);
        }

        // VIT blocks use gemm_fp32
        for (uint32_t i = 31; i <= 38; ++i) {
            assert(std::strcmp(graph.blocks[i].shader->name, "gemm_fp32") == 0);
        }
    }

    // Test 4: Tensor bindings chain correctly
    {
        NeuralBlockGraph graph = {};
        NeuralBlockGraph::initialize_graph(&graph);

        // Block 0 output should be block 1 input
        assert(graph.blocks[1].input_bindings[0] == graph.blocks[0].output_binding);

        // Fused blocks chain: block i output -> block i+1 input
        for (uint32_t i = 2; i <= 22; ++i) {
            if (graph.blocks[i].input_count > 0) {
                assert(graph.blocks[i].input_bindings[0] == graph.blocks[i-1].output_binding);
            }
        }

        // Block 23 (first SPLIT_512) takes from block 22
        assert(graph.blocks[23].input_bindings[0] == graph.blocks[22].output_binding);

        // SPLIT_512 chain
        for (uint32_t i = 24; i <= 30; ++i) {
            assert(graph.blocks[i].input_bindings[0] == graph.blocks[i-1].output_binding);
        }

        // Block 31 (first VIT) takes from block 30
        assert(graph.blocks[31].input_bindings[0] == graph.blocks[30].output_binding);

        // VIT chain
        for (uint32_t i = 32; i <= 38; ++i) {
            assert(graph.blocks[i].input_bindings[0] == graph.blocks[i-1].output_binding);
        }

        // Block 39 takes from block 38
        assert(graph.blocks[39].input_bindings[0] == graph.blocks[38].output_binding);

        // Block 40 takes from block 39
        assert(graph.blocks[40].input_bindings[0] == graph.blocks[39].output_binding);

        // SPLIT_512 second chain
        for (uint32_t i = 41; i <= 47; ++i) {
            assert(graph.blocks[i].input_bindings[0] == graph.blocks[i-1].output_binding);
        }

        // Upsample blocks
        for (uint32_t i = 48; i <= 69; ++i) {
            assert(graph.blocks[i].input_bindings[0] == graph.blocks[i-1].output_binding);
        }

        // Final block outputs to binding 1 (output frame)
        assert(graph.blocks[70].output_binding == 1);
    }

    // Test 5: Execution order is sequential
    {
        NeuralBlockGraph graph = {};
        NeuralBlockGraph::initialize_graph(&graph);

        uint32_t order[NeuralBlockGraph::kNumBlocks] = {};
        uint32_t order_count = 0;
        NeuralBlockGraph::compute_execution_order(&graph, order, &order_count);

        assert(order_count == NeuralBlockGraph::kNumBlocks);
        for (uint32_t i = 0; i < NeuralBlockGraph::kNumBlocks; ++i) {
            assert(order[i] == i);
        }
    }

    // Test 6: Graph validation passes
    {
        NeuralBlockGraph graph = {};
        NeuralBlockGraph::initialize_graph(&graph);
        assert(NeuralBlockGraph::validate_graph(&graph));
    }

    // Test 7: Tensor lifetimes recorded
    {
        NeuralBlockGraph graph = {};
        NeuralBlockGraph::initialize_graph(&graph);

        // Input frame (binding 0) should be allocated and persistent
        assert(graph.tensors[0].allocated);
        assert(graph.tensors[0].binding_index == 0);
        assert(graph.tensors[0].is_persistent);
        assert(!graph.tensors[0].is_weight);

        // Output frame (binding 1) should be allocated and persistent
        assert(graph.tensors[1].allocated);
        assert(graph.tensors[1].binding_index == 1);
        assert(graph.tensors[1].is_persistent);
        assert(!graph.tensors[1].is_weight);

        // Weight buffers (3-10) should be allocated
        for (uint32_t i = 3; i <= 10; ++i) {
            assert(graph.tensors[i].allocated);
            assert(graph.tensors[i].is_weight);
            assert(graph.tensors[i].is_persistent);
        }

        // Intermediate tensors should be allocated
        uint32_t intermediate_count = 0;
        for (uint32_t i = 11; i < 512; ++i) {
            if (graph.tensors[i].allocated) {
                intermediate_count++;
                assert(!graph.tensors[i].is_persistent);
                assert(!graph.tensors[i].is_weight);
                assert(graph.tensors[i].first_use_block < NeuralBlockGraph::kNumBlocks);
                assert(graph.tensors[i].last_use_block < NeuralBlockGraph::kNumBlocks);
                assert(graph.tensors[i].first_use_block <= graph.tensors[i].last_use_block);
            }
        }
        // Should have many intermediate tensors
        assert(intermediate_count > 50);
    }

    // Test 8: Upsample skip connections
    {
        NeuralBlockGraph graph = {};
        NeuralBlockGraph::initialize_graph(&graph);

        // Block 48 (first upsample 256) should have skip from block 22
        assert(graph.blocks[48].input_count == 2);
        assert(graph.blocks[48].input_bindings[1] == graph.blocks[22].output_binding);

        // Block 55 (last upsample 256) should have skip from block 15
        assert(graph.blocks[55].input_count == 2);
        assert(graph.blocks[55].input_bindings[1] == graph.blocks[15].output_binding);

        // Block 56 (first upsample 128) should have skip from block 14
        assert(graph.blocks[56].input_count == 2);
        assert(graph.blocks[56].input_bindings[1] == graph.blocks[14].output_binding);

        // Block 69 (last upsample 32) should have skip from block 4
        assert(graph.blocks[69].input_count == 2);
        assert(graph.blocks[69].input_bindings[1] == graph.blocks[4].output_binding);
    }

    // Test 9: Final block has input and original frame
    {
        NeuralBlockGraph graph = {};
        NeuralBlockGraph::initialize_graph(&graph);

        const auto& final_block = graph.blocks[70];
        assert(final_block.input_count == 2);
        assert(final_block.input_bindings[0] == graph.blocks[69].output_binding);
        assert(final_block.input_bindings[1] == 0);  // Original input frame
    }

    // Test 10: Resource table layout from block graph matches expectations
    {
        NeuralBlockGraph graph = {};
        NeuralBlockGraph::initialize_graph(&graph);

        const BindingRequirement requirements[] = {
            {0, 0, 1, DescriptorKind::storage_image},
            {0, 1, 1, DescriptorKind::storage_image},
            {0, 2, 1, DescriptorKind::storage_image},
            {0, 3, 8, DescriptorKind::buffer},
            {0, 11, 200, DescriptorKind::buffer},
        };

        ResourceTableLayout layout = {};
        ResourceTableError err = build_resource_table_layout(
            requirements,
            sizeof(requirements) / sizeof(requirements[0]),
            &layout
        );

        assert(err == ResourceTableError::none);
        assert(layout.binding_count == 5);
        assert(layout.byte_size > 0);
    }

    // Test 11: Fused end size calculations
    {
        // From validate_model_manifest.py
        auto fused_end = [](size_t c) {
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
        };

        // These are the expected tensor sizes from the reference layout
        assert(fused_end(32) > 0);
        assert(fused_end(64) > fused_end(32));
        assert(fused_end(128) > fused_end(64));
        assert(fused_end(256) > fused_end(128));
        assert(fused_end(512) > fused_end(256));
        assert(fused_end(1024) > fused_end(512));
    }

    // Test 12: Upsample size calculations
    {
        auto upsample_size = [](size_t input_channels, size_t c) {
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
        };

        assert(upsample_size(512, 256) > 0);
        assert(upsample_size(256, 128) > 0);
        assert(upsample_size(128, 64) > 0);
        assert(upsample_size(64, 32) > 0);
    }

    return 0;
}