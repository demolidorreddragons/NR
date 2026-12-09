#pragma once

#include <stddef.h>
#include <stdint.h>

// Embedded shader binaries for PS4 deployment
// These are the GFX8 code objects compiled by PSBC from the validated GLSL sources

namespace pne::gcn8 {

// Shader binary metadata
struct ShaderBinary {
    const char* name;
    const uint8_t* data;
    size_t size;
    uint32_t crc32;
    // GNM register state decoded from PSBC output
    uint32_t vgpr_count;
    uint32_t sgpr_count;
    uint32_t lds_size_bytes;
    uint32_t scratch_bytes_per_thread;
    uint32_t wavefront_size;  // 64 for wave64
    uint32_t threadgroup_x;
    uint32_t threadgroup_y;
    uint32_t threadgroup_z;
};

// Shader binary declarations (definitions in shader_binaries.cpp, generated from CI artifact)
// gemm_fp32_wave64_tiled
extern const ShaderBinary kShaderGemmFp32Wave64Tiled;
// gemm_fp32
extern const ShaderBinary kShaderGemmFp32;
// gemm_fp16_accum
extern const ShaderBinary kShaderGemmFp16Accum;
// e4m3_decode
extern const ShaderBinary kShaderE4m3Decode;
// e4m3_encode
extern const ShaderBinary kShaderE4m3Encode;

// DLSS-NR 310.8.3 block stage shaders (docs/GCN8_SHADER_STAGES.md).
// The five monolithic block shaders were replaced by these 13 stage
// kernels; dispatch order, ping-pong bindings (11 <-> 12), plane
// counts and final bindings live in host/stage_sequence.{h,cpp}.
// Entries are embedded from validated PSBC .sb blobs by
// tools/embed_shader_binaries.py; regenerate from a green
// build-gcn8-compute-shaders artifact and audit the manifest hashes.
// Embedding proves format validity only, not hardware execution.
extern const ShaderBinary kShaderBlockInputS1;
extern const ShaderBinary kShaderBlockInputS2;
extern const ShaderBinary kShaderBlockFusedS1;
extern const ShaderBinary kShaderBlockFusedS2;
extern const ShaderBinary kShaderBlockFusedS3;
extern const ShaderBinary kShaderBlockSplit512S1;
extern const ShaderBinary kShaderBlockSplit512S2;
extern const ShaderBinary kShaderBlockSplit512S3;
extern const ShaderBinary kShaderBlockVitS1;
extern const ShaderBinary kShaderBlockVitS2;
extern const ShaderBinary kShaderBlockVitS3;
extern const ShaderBinary kShaderBlockFinalS1;
extern const ShaderBinary kShaderBlockFinalS2;
// block_upsample (Blocks 48-69): single kernel, not split.
extern const ShaderBinary kShaderBlockUpsample;
// image_enhance: GPU pointwise display enhance (8x8x1, no LDS,
// no scratch); appended after the original 19 registry entries.
extern const ShaderBinary kShaderImageEnhance;

// Get all available shader binaries
const ShaderBinary* const* get_shader_binaries(size_t* count) noexcept;

// Find shader by name
const ShaderBinary* find_shader_binary(const char* name) noexcept;

} // namespace pne::gcn8