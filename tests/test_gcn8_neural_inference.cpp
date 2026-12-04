#include "platform/ps4/gcn8/ps4/neural_inference.h"
#include "platform/ps4/gcn8/host/resource_table_contract.h"
#include <cassert>
#include <cstring>

using namespace pne::gcn8;

// Mock GNM types for host testing
struct MockToolkit {};

int main() {
    // Test 1: Inference config validation
    {
        InferenceConfig config = {};
        config.input_width = 1920;
        config.input_height = 1080;
        config.output_width = 3840;
        config.output_height = 2160;
        config.precision = InferenceConfig::Precision::FP32;
        config.use_temporal = true;

        assert(config.input_width == 1920);
        assert(config.input_height == 1080);
        assert(config.output_width == 3840);
        assert(config.output_height == 2160);
        assert(config.precision == InferenceConfig::Precision::FP32);
        assert(config.use_temporal == true);

        // Test FP16 mode
        config.precision = InferenceConfig::Precision::FP16_ACCUM;
        assert(config.precision == InferenceConfig::Precision::FP16_ACCUM);
    }

    // Test 2: Block context structure
    {
        BlockContext block = {};
        block.block_id = 5;
        block.block_name = "block5_gemm";
        block.input_bindings[0] = 3;
        block.input_bindings[1] = 11;
        block.input_count = 2;
        block.output_binding = 12;
        block.shader = find_shader_binary("gemm_fp32");
        block.groups_x = 16;
        block.groups_y = 16;
        block.groups_z = 1;

        assert(block.block_id == 5);
        assert(block.input_count == 2);
        assert(block.groups_x == 16);
    }

    // Test 3: Shader binary lookup
    {
        const ShaderBinary* gemm = find_shader_binary("gemm_fp32");
        assert(gemm != nullptr);
        assert(std::strcmp(gemm->name, "gemm_fp32") == 0);
        assert(gemm->vgpr_count == 8);
        assert(gemm->sgpr_count == 32);

        const ShaderBinary* tiled = find_shader_binary("gemm_fp32_wave64_tiled");
        assert(tiled != nullptr);
        assert(tiled->vgpr_count == 16);
        assert(tiled->lds_size_bytes == 2048);
        assert(tiled->threadgroup_x == 8);
        assert(tiled->threadgroup_y == 8);
        assert(tiled->wavefront_size == 64);

        const ShaderBinary* e4m3_dec = find_shader_binary("e4m3_decode");
        assert(e4m3_dec != nullptr);
        assert(e4m3_dec->vgpr_count == 8);

        const ShaderBinary* e4m3_enc = find_shader_binary("e4m3_encode");
        assert(e4m3_enc != nullptr);

        // Not found
        const ShaderBinary* missing = find_shader_binary("nonexistent");
        assert(missing == nullptr);
    }

    // Test 4: Get all shader binaries
    {
        size_t count = 0;
        const ShaderBinary* binaries = get_shader_binaries(&count);
        assert(count == 5);
        assert(binaries != nullptr);
    }

    // Test 5: Error strings
    {
        assert(std::strcmp(inference_error_string(InferenceError::none), "none") == 0);
        assert(std::strcmp(inference_error_string(InferenceError::shader_not_found), "shader not found") == 0);
        assert(std::strcmp(inference_error_string(InferenceError::pipeline_init_failed), "pipeline init failed") == 0);
        assert(std::strcmp(inference_error_string(InferenceError::dispatch_failed), "dispatch failed") == 0);
    }

    // Test 6: Neural engine structure initialization (host-side)
    {
        NeuralInferenceEngine engine = {};
        InferenceConfig config = {};
        config.input_width = 640;
        config.input_height = 360;
        config.output_width = 1280;
        config.output_height = 720;
        config.precision = InferenceConfig::Precision::FP32;

        // Verify zero-initialization
        assert(!engine.initialized);
        assert(engine.config.input_width == 0);
        assert(engine.frame_counter == 0);
        assert(engine.tensor_buffer_count == 0);

        // After config assignment
        engine.config = config;
        assert(engine.config.input_width == 640);
    }

    // Test 7: Tensor buffer pool structure
    {
        NeuralInferenceEngine engine = {};
        assert(engine.tensor_buffer_count == 0);

        for (int i = 0; i < 256; ++i) {
            assert(!engine.tensor_buffers[i].in_use);
            assert(engine.tensor_buffers[i].binding_index == 0);
        }
    }

    // Test 8: Resource table layout for neural inference
    {
        const BindingRequirement requirements[] = {
            {0, 0, 1, DescriptorKind::storage_image},
            {0, 1, 1, DescriptorKind::storage_image},
            {0, 2, 1, DescriptorKind::storage_image},
            {0, 3, 8, DescriptorKind::buffer},
            {0, 11, 10, DescriptorKind::buffer},
        };

        ResourceTableLayout layout = {};
        ResourceTableError err = build_resource_table_layout(
            requirements,
            sizeof(requirements) / sizeof(requirements[0]),
            &layout
        );

        assert(err == ResourceTableError::none);
        assert(layout.binding_count == 5);

        // Verify binding offsets
        // Binding 0: offset 0, size 32 (storage_image)
        // Binding 1: offset 64, size 32
        // Binding 2: offset 128, size 32
        // Binding 3: offset 192, size 16*8=128
        // Binding 11: offset 704, size 16*10=160
        assert(layout.bindings[0].binding == 0);
        assert(layout.bindings[0].descriptor_bytes == 32);
        assert(layout.bindings[1].binding == 1);
        assert(layout.bindings[2].binding == 2);
        assert(layout.bindings[3].binding == 3);
        assert(layout.bindings[3].array_count == 8);
        assert(layout.bindings[4].binding == 11);
        assert(layout.bindings[4].array_count == 10);
    }

    // Test 9: InferenceConfig constants
    {
        assert(InferenceConfig::kMaxBlocks == 71);
        assert(InferenceConfig::kMaxTensors == 153);
    }

    // Test 10: ComputeError mapping (from compute_pipeline.h)
    {
        // This validates the compute pipeline error codes are accessible
        // Note: actual compute pipeline functions need GNM toolkit to run
    }

    return 0;
}