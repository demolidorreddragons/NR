#include "shader_binaries.h"
#include <cstring>

namespace pne::gcn8 {

// No real .sb blobs are embedded yet: the previous placeholder arrays
// faked the invented CPBS header and zero-filled code, which the real
// PSBC format (tools/validate_psbc_sb.py) rejects. Until the GFX8 CI
// artifact is downloaded and embedded (tools/download_shader_artifacts.py,
// refresh pending for the stage kernels), every entry has
// data == nullptr / size == 0 and pipeline creation fails closed.
// Register counts below are therefore 0 (unknown), not estimates.

const ShaderBinary kShaderGemmFp32Wave64Tiled = {
    "gemm_fp32_wave64_tiled",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderGemmFp32 = {
    "gemm_fp32",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderGemmFp16Accum = {
    "gemm_fp16_accum",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderE4m3Decode = {
    "e4m3_decode",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderE4m3Encode = {
    "e4m3_encode",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderBlockInputS1 = {
    "block_input_s1",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderBlockInputS2 = {
    "block_input_s2",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderBlockFusedS1 = {
    "block_fused_s1",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderBlockFusedS2 = {
    "block_fused_s2",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderBlockFusedS3 = {
    "block_fused_s3",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderBlockSplit512S1 = {
    "block_split_512_s1",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderBlockSplit512S2 = {
    "block_split_512_s2",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderBlockSplit512S3 = {
    "block_split_512_s3",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderBlockVitS1 = {
    "block_vit_s1",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderBlockVitS2 = {
    "block_vit_s2",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderBlockVitS3 = {
    "block_vit_s3",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderBlockFinalS1 = {
    "block_final_s1",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderBlockFinalS2 = {
    "block_final_s2",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};
const ShaderBinary kShaderBlockUpsample = {
    "block_upsample",
    nullptr,  // .sb blob pending CI artifact embedding
    0,        // size
    0,        // crc32 (PSBC OrbShdr CRC, set when embedded)
    0, 0, 0, 0,
    64,       // wavefront (wave64)
    8, 8, 1   // threadgroup (all .comp sources are 8x8x1)
};

static const ShaderBinary* kShaderBinaries[] = {
    &kShaderGemmFp32Wave64Tiled,
    &kShaderGemmFp32,
    &kShaderGemmFp16Accum,
    &kShaderE4m3Decode,
    &kShaderE4m3Encode,
    &kShaderBlockInputS1,
    &kShaderBlockInputS2,
    &kShaderBlockFusedS1,
    &kShaderBlockFusedS2,
    &kShaderBlockFusedS3,
    &kShaderBlockSplit512S1,
    &kShaderBlockSplit512S2,
    &kShaderBlockSplit512S3,
    &kShaderBlockVitS1,
    &kShaderBlockVitS2,
    &kShaderBlockVitS3,
    &kShaderBlockFinalS1,
    &kShaderBlockFinalS2,
    &kShaderBlockUpsample,
};

constexpr size_t kShaderBinaryCount = 19;

const ShaderBinary* get_shader_binaries(size_t* count) noexcept {
    if (count) *count = kShaderBinaryCount;
    return kShaderBinaries[0];
}

const ShaderBinary* find_shader_binary(const char* name) noexcept {
    if (!name) return nullptr;
    for (size_t i = 0; i < kShaderBinaryCount; ++i) {
        if (std::strcmp(kShaderBinaries[i]->name, name) == 0) {
            return kShaderBinaries[i];
        }
    }
    return nullptr;
}

} // namespace pne::gcn8
