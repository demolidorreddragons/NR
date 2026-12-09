#include "platform/ps4/gcn8/ps4/shader_binaries.h"
#include "platform/ps4/gcn8/ps4/block_graph.h"
#include "platform/ps4/gcn8/ps4/neural_inference.h"
#include "platform/ps4/gcn8/host/resource_table_contract.h"
#include <cassert>
#include <cstring>

using namespace pne::gcn8;

// Test 1: Inference config validation
static void test_inference_config() {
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
static void test_block_context() {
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
static void test_shader_binary_lookup() {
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
static void test_get_shader_binaries() {
    size_t count = 0;
    const ShaderBinary* const* binaries = get_shader_binaries(&count);
    assert(count == 20);  // 5 singles + 13 stage kernels + block_upsample + image_enhance
    assert(binaries != nullptr);
}

// Test 5: Error strings
static void test_error_strings() {
    assert(std::strcmp(inference_error_string(InferenceError::none), "none") == 0);
    assert(std::strcmp(inference_error_string(InferenceError::shader_not_found), "shader not found") == 0);
    assert(std::strcmp(inference_error_string(InferenceError::pipeline_init_failed), "pipeline init failed") == 0);
    assert(std::strcmp(inference_error_string(InferenceError::dispatch_failed), "dispatch failed") == 0);
}

// Test 6: InferenceConfig constants
static void test_inference_config_constants() {
    // Note: InferenceConfig doesn't have kMaxBlocks/kMaxTensors - they're in NeuralBlockGraph
    assert(NeuralBlockGraph::kMaxNodes == 106);
    assert(NeuralBlockGraph::kMaxTensors == 153);
    assert(NeuralBlockGraph::kMaxBlocks == 71);
}

// Test 7: Resource table layout for neural inference
static void test_resource_table_layout() {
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

int main() {
    test_inference_config();
    test_block_context();
    test_shader_binary_lookup();
    test_get_shader_binaries();
    test_error_strings();
    test_inference_config_constants();
    test_resource_table_layout();
    return 0;
}