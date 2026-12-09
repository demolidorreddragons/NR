// Shader binary registry contract after the stage redesign
// (docs/GCN8_SHADER_STAGES.md): 5 single kernels + 13 stage kernels
// + block_upsample + image_enhance = 20 entries, embedded from
// validated PSBC .sb
// blobs by tools/embed_shader_binaries.py (hashes in the manifest
// next to shader_binaries.cpp). Every entry must carry real data.
#include "platform/ps4/gcn8/ps4/shader_binaries.h"
#include <cassert>
#include <cstring>
#include <initializer_list>

using namespace pne::gcn8;

int main() {
    size_t count = 0;
    const ShaderBinary* const* binaries = get_shader_binaries(&count);
    assert(binaries != nullptr);
    assert(count == 20);
    assert(get_shader_binaries(nullptr) != nullptr);

    const char* names[] = {
        "gemm_fp32_wave64_tiled", "gemm_fp32", "gemm_fp16_accum",
        "e4m3_decode", "e4m3_encode",
        "block_input_s1", "block_input_s2",
        "block_fused_s1", "block_fused_s2", "block_fused_s3",
        "block_split_512_s1", "block_split_512_s2", "block_split_512_s3",
        "block_vit_s1", "block_vit_s2", "block_vit_s3",
        "block_final_s1", "block_final_s2",
        "block_upsample", "image_enhance",
    };
    for (const char* name : names) {
        const ShaderBinary* s = find_shader_binary(name);
        assert(s != nullptr);
        assert(std::strcmp(s->name, name) == 0);
        assert(s->data != nullptr);
        assert(s->size > 0);
        // PSSL header: vermajor 0, verminor 4 (little-endian u32).
        assert(s->data[0] == 0x00 && s->data[1] == 0x04);
        assert(s->wavefront_size == 64);
        assert(s->threadgroup_x == 8 && s->threadgroup_y == 8 &&
               s->threadgroup_z == 1);
    }

    // Removed monolithic names must not resolve anymore.
    for (const char* gone :
         {"block_input", "block_fused", "block_split_512", "block_vit",
          "block_final", "e4m3_decode_block", "e4m3_encode_block"}) {
        assert(find_shader_binary(gone) == nullptr);
    }

    assert(find_shader_binary("nonexistent") == nullptr);
    assert(find_shader_binary("") == nullptr);
    assert(find_shader_binary(nullptr) == nullptr);
    return 0;
}
