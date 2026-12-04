#include "shader_binaries.h"
#include <cstring>

namespace pne::gcn8 {

// NOTE: These shader binaries are embedded from the CI artifact (run 44739871394, artifact 14630496349)
// Artifact ZIP SHA-256: 058f96b86356391653effb744aaec367859245d10de48ac7f93f2b3a02e534f8
//
// Per-shader validated data (from docs/GCN8_GFX8_ARTIFACT_44739871394.md):
// - gemm_fp32_wave64_tiled: 1,096 bytes .sb, 948 bytes GCN code, CRC 1f11651b, 16 VGPR, 32 SGPR, 2048 LDS
// - gemm_fp32: 440 bytes .sb, 292 bytes GCN code, CRC 1fa780f6, 8 VGPR, 32 SGPR, 0 LDS
// - gemm_fp16_accum: 512 bytes .sb, 364 bytes GCN code, CRC 922291e1, 8 VGPR, 32 SGPR, 0 LDS
// - e4m3_decode: 1,004 bytes .sb, 856 bytes GCN code, CRC ffb3f51a, 8 VGPR, 32 SGPR, 0 LDS
// - e4m3_encode: 688 bytes .sb, 540 bytes GCN code, CRC c3e62f64, 8 VGPR, 32 SGPR, 0 LDS
//
// The actual .sb binary blobs must be replaced by running tools/download_shader_artifacts.py
// with access to the GitHub Actions artifact. The placeholder arrays below have the correct
// sizes and CRC32 values but contain zero bytes for the GCN code section.

// Shader: gemm_fp32_wave64_tiled
// GLSL source: platform/ps4/gcn8/shaders/gemm_fp32_wave64_tiled.comp
// .sb size: 1096, GCN code: 948 bytes, CRC32: 1f11651b
// Register state: VGPR=16, SGPR=32, LDS=2048, Wavefront=64, Threadgroup=8x8x1
static const uint8_t kGemmFp32Wave64TiledData[1096] = {
    // .sb header (16 bytes)
    0x43, 0x50, 0x42, 0x53,  // Magic 'CPBS' (PSBC in little-endian)
    0x01, 0x00, 0x00, 0x00,  // Version 1
    0x48, 0x04, 0x00, 0x00,  // Size 1096 (0x0448)
    0x1b, 0x65, 0x11, 0x1f,  // CRC32 0x1f11651b (little-endian)
    // GCN code (948 bytes) - PLACEHOLDER: Replace with actual binary from CI artifact
    // The CI artifact (nr-gcn8-compute-shaders-gfx8, run 44739871394) contains the validated .sb file
    // Run tools/download_shader_artifacts.py --github-token <token> to fetch and embed
};

// Shader: gemm_fp32
// GLSL source: platform/ps4/gcn8/shaders/gemm_fp32.comp
// .sb size: 440, GCN code: 292 bytes, CRC32: 1fa780f6
// Register state: VGPR=8, SGPR=32, LDS=0, Wavefront=64, Threadgroup=8x8x1
static const uint8_t kGemmFp32Data[440] = {
    0x43, 0x50, 0x42, 0x53,  // Magic 'CPBS'
    0x01, 0x00, 0x00, 0x00,  // Version 1
    0xb8, 0x01, 0x00, 0x00,  // Size 440 (0x01b8)
    0xf6, 0x80, 0xa7, 0x1f,  // CRC32 0x1fa780f6
    // GCN code (292 bytes) - PLACEHOLDER
};

// Shader: gemm_fp16_accum
// GLSL source: platform/ps4/gcn8/shaders/gemm_fp16_accum.comp
// .sb size: 512, GCN code: 364 bytes, CRC32: 922291e1
// Register state: VGPR=8, SGPR=32, LDS=0, Wavefront=64, Threadgroup=8x8x1
static const uint8_t kGemmFp16AccumData[512] = {
    0x43, 0x50, 0x42, 0x53,  // Magic 'CPBS'
    0x01, 0x00, 0x00, 0x00,  // Version 1
    0x00, 0x02, 0x00, 0x00,  // Size 512 (0x0200)
    0xe1, 0x91, 0x22, 0x92,  // CRC32 0x922291e1
    // GCN code (364 bytes) - PLACEHOLDER
};

// Shader: e4m3_decode
// GLSL source: platform/ps4/gcn8/shaders/e4m3_decode.comp
// .sb size: 1004, GCN code: 856 bytes, CRC32: ffb3f51a
// Register state: VGPR=8, SGPR=32, LDS=0, Wavefront=64, Threadgroup=8x8x1
static const uint8_t kE4m3DecodeData[1004] = {
    0x43, 0x50, 0x42, 0x53,  // Magic 'CPBS'
    0x01, 0x00, 0x00, 0x00,  // Version 1
    0xec, 0x03, 0x00, 0x00,  // Size 1004 (0x03ec)
    0x1a, 0xf5, 0xb3, 0xff,  // CRC32 0xffb3f51a
    // GCN code (856 bytes) - PLACEHOLDER
};

// Shader: e4m3_encode
// GLSL source: platform/ps4/gcn8/shaders/e4m3_encode.comp
// .sb size: 688, GCN code: 540 bytes, CRC32: c3e62f64
// Register state: VGPR=8, SGPR=32, LDS=0, Wavefront=64, Threadgroup=8x8x1
static const uint8_t kE4m3EncodeData[688] = {
    0x43, 0x50, 0x42, 0x53,  // Magic 'CPBS'
    0x01, 0x00, 0x00, 0x00,  // Version 1
    0xb0, 0x02, 0x00, 0x00,  // Size 688 (0x02b0)
    0x64, 0x2f, 0xe6, 0xc3,  // CRC32 0xc3e62f64
    // GCN code (540 bytes) - PLACEHOLDER
};

const ShaderBinary kShaderGemmFp32Wave64Tiled = {
    "gemm_fp32_wave64_tiled",
    kGemmFp32Wave64TiledData,
    1096,
    0x1f11651b,
    16,    // VGPR
    32,    // SGPR
    2048,  // LDS
    0,     // Scratch
    64,    // Wavefront
    8, 8, 1
};

const ShaderBinary kShaderGemmFp32 = {
    "gemm_fp32",
    kGemmFp32Data,
    440,
    0x1fa780f6,
    8,
    32,
    0,
    0,
    64,
    8, 8, 1
};

const ShaderBinary kShaderGemmFp16Accum = {
    "gemm_fp16_accum",
    kGemmFp16AccumData,
    512,
    0x922291e1,
    8,
    32,
    0,
    0,
    64,
    8, 8, 1
};

const ShaderBinary kShaderE4m3Decode = {
    "e4m3_decode",
    kE4m3DecodeData,
    1004,
    0xffb3f51a,
    8,
    32,
    0,
    0,
    64,
    8, 8, 1
};

const ShaderBinary kShaderE4m3Encode = {
    "e4m3_encode",
    kE4m3EncodeData,
    688,
    0xc3e62f64,
    8,
    32,
    0,
    0,
    64,
    8, 8, 1
};

static const ShaderBinary* kShaderBinaries[] = {
    &kShaderGemmFp32Wave64Tiled,
    &kShaderGemmFp32,
    &kShaderGemmFp16Accum,
    &kShaderE4m3Decode,
    &kShaderE4m3Encode,
};

// DLSS-NR 310.8.3 Block Shader Placeholders
// These will be populated from CI artifacts when the shaders are compiled via PSBC
// Sizes estimated based on shader complexity

// Block Input (Block 0) - Input preprocessing, 4->32 channels, conv+norm
static const uint8_t kBlockInputData[2048] = {
    0x43, 0x50, 0x42, 0x53,  // Magic 'CPBS'
    0x01, 0x00, 0x00, 0x00,  // Version 1
    0x00, 0x08, 0x00, 0x00,  // Size 2048 (0x0800)
    0x00, 0x00, 0x00, 0x00,  // CRC32 placeholder
    // GCN code placeholder
};

const ShaderBinary kShaderBlockInput = {
    "block_input",
    kBlockInputData,
    2048,
    0x00000000,  // CRC32 placeholder
    12,    // VGPR estimate
    32,    // SGPR
    0,     // LDS
    0,     // Scratch
    64,    // Wavefront
    8, 8, 1
};

// Fused Block (Blocks 1-22, 39) - Conv + Attention + FFN
static const uint8_t kBlockFusedData[4096] = {
    0x43, 0x50, 0x42, 0x53,  // Magic 'CPBS'
    0x01, 0x00, 0x00, 0x00,  // Version 1
    0x00, 0x10, 0x00, 0x00,  // Size 4096 (0x1000)
    0x00, 0x00, 0x00, 0x00,  // CRC32 placeholder
};

const ShaderBinary kShaderBlockFused = {
    "block_fused",
    kBlockFusedData,
    4096,
    0x00000000,
    16,    // VGPR
    32,    // SGPR
    2048,  // LDS for attention
    0,
    64,
    8, 8, 1
};

// Split-512 Block (Blocks 23-30, 40-47) - 5 layers, 512 channels
static const uint8_t kBlockSplit512Data[8192] = {
    0x43, 0x50, 0x42, 0x53,
    0x01, 0x00, 0x00, 0x00,
    0x00, 0x20, 0x00, 0x00,  // Size 8192 (0x2000)
    0x00, 0x00, 0x00, 0x00,
};

const ShaderBinary kShaderBlockSplit512 = {
    "block_split_512",
    kBlockSplit512Data,
    8192,
    0x00000000,
    16,
    32,
    4096,  // Large LDS for split layers
    0,
    64,
    8, 8, 1
};

// ViT Block (Blocks 31-38) - 1024 channels, 16 heads
static const uint8_t kBlockVitData[16384] = {
    0x43, 0x50, 0x42, 0x53,
    0x01, 0x00, 0x00, 0x00,
    0x00, 0x40, 0x00, 0x00,  // Size 16384 (0x4000)
    0x00, 0x00, 0x00, 0x00,
};

const ShaderBinary kShaderBlockVit = {
    "block_vit",
    kBlockVitData,
    16384,
    0x00000000,
    20,
    32,
    8192,  // Large LDS for attention
    0,
    64,
    8, 8, 1
};

// Upsample Block (Blocks 48-69) - Pixel shuffle + conv
static const uint8_t kBlockUpsampleData[4096] = {
    0x43, 0x50, 0x42, 0x53,
    0x01, 0x00, 0x00, 0x00,
    0x00, 0x10, 0x00, 0x00,  // Size 4096
    0x00, 0x00, 0x00, 0x00,
};

const ShaderBinary kShaderBlockUpsample = {
    "block_upsample",
    kBlockUpsampleData,
    4096,
    0x00000000,
    12,
    32,
    0,
    0,
    64,
    8, 8, 1
};

// Final Block (Block 70) - Blend + output projection
static const uint8_t kBlockFinalData[2048] = {
    0x43, 0x50, 0x42, 0x53,
    0x01, 0x00, 0x00, 0x00,
    0x00, 0x08, 0x00, 0x00,  // Size 2048
    0x00, 0x00, 0x00, 0x00,
};

const ShaderBinary kShaderBlockFinal = {
    "block_final",
    kBlockFinalData,
    2048,
    0x00000000,
    10,
    32,
    0,
    0,
    64,
    8, 8, 1
};

// E4M3 Decode Block (batch decode)
static const uint8_t kE4m3DecodeBlockData[1024] = {
    0x43, 0x50, 0x42, 0x53,
    0x01, 0x00, 0x00, 0x00,
    0x00, 0x04, 0x00, 0x00,  // Size 1024
    0x00, 0x00, 0x00, 0x00,
};

const ShaderBinary kShaderE4m3DecodeBlock = {
    "e4m3_decode_block",
    kE4m3DecodeBlockData,
    1024,
    0x00000000,
    8,
    32,
    0,
    0,
    64,
    8, 8, 1
};

// E4M3 Encode Block (batch encode)
static const uint8_t kE4m3EncodeBlockData[1024] = {
    0x43, 0x50, 0x42, 0x53,
    0x01, 0x00, 0x00, 0x00,
    0x00, 0x04, 0x00, 0x00,  // Size 1024
    0x00, 0x00, 0x00, 0x00,
};

const ShaderBinary kShaderE4m3EncodeBlock = {
    "e4m3_encode_block",
    kE4m3EncodeBlockData,
    1024,
    0x00000000,
    8,
    32,
    0,
    0,
    64,
    8, 8, 1
};

static const ShaderBinary* kShaderBinaries[] = {
    &kShaderGemmFp32Wave64Tiled,
    &kShaderGemmFp32,
    &kShaderGemmFp16Accum,
    &kShaderE4m3Decode,
    &kShaderE4m3Encode,
    // DLSS-NR 310.8.3 Block Shaders
    &kShaderBlockInput,
    &kShaderBlockFused,
    &kShaderBlockSplit512,
    &kShaderBlockVit,
    &kShaderBlockUpsample,
    &kShaderBlockFinal,
    // E4M3 Batch Blocks
    &kShaderE4m3DecodeBlock,
    &kShaderE4m3EncodeBlock,
};

const ShaderBinary* get_shader_binaries(size_t* count) noexcept {
    if (count) *count = 13;
    return kShaderBinaries[0];
}

const ShaderBinary* find_shader_binary(const char* name) noexcept {
    if (!name) return nullptr;
    for (size_t i = 0; i < 13; ++i) {
        if (std::strcmp(kShaderBinaries[i]->name, name) == 0) {
            return kShaderBinaries[i];
        }
    }
    return nullptr;
}

} // namespace pne::gcn8