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

// DLSS-NR 310.8.3 Block Shaders
// block_input (Block 0)
extern const ShaderBinary kShaderBlockInput;
// block_fused (Blocks 1-22, 39)
extern const ShaderBinary kShaderBlockFused;
// block_split_512 (Blocks 23-30, 40-47)
extern const ShaderBinary kShaderBlockSplit512;
// block_vit (Blocks 31-38)
extern const ShaderBinary kShaderBlockVit;
// block_upsample (Blocks 48-69)
extern const ShaderBinary kShaderBlockUpsample;
// block_final (Block 70)
extern const ShaderBinary kShaderBlockFinal;

// E4M3 Decode/Encode
extern const ShaderBinary kShaderE4m3DecodeBlock;
extern const ShaderBinary kShaderE4m3EncodeBlock;

// Get all available shader binaries
const ShaderBinary* get_shader_binaries(size_t* count) noexcept;

// Find shader by name
const ShaderBinary* find_shader_binary(const char* name) noexcept;

} // namespace pne::gcn8