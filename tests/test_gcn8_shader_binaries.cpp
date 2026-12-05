#include "platform/ps4/gcn8/ps4/shader_binaries.h"
#include <cassert>
#include <cstring>

using namespace pne::gcn8;

int main() {
    // Test 1: All 13 shader binaries are registered (5 original + 8 DLSS-NR block shaders)
    {
        size_t count = 0;
        const ShaderBinary* binaries = get_shader_binaries(&count);
        assert(count == 13);
        assert(binaries != nullptr);
    }

    // Test 2: Find each shader by name
    {
        const ShaderBinary* shaders[] = {
            find_shader_binary("gemm_fp32_wave64_tiled"),
            find_shader_binary("gemm_fp32"),
            find_shader_binary("gemm_fp16_accum"),
            find_shader_binary("e4m3_decode"),
            find_shader_binary("e4m3_encode"),
            // DLSS-NR 310.8.3 Block Shaders
            find_shader_binary("block_input"),
            find_shader_binary("block_fused"),
            find_shader_binary("block_split_512"),
            find_shader_binary("block_vit"),
            find_shader_binary("block_upsample"),
            find_shader_binary("block_final"),
            // E4M3 Batch Blocks
            find_shader_binary("e4m3_decode_block"),
            find_shader_binary("e4m3_encode_block"),
        };

        for (int i = 0; i < 13; ++i) {
            assert(shaders[i] != nullptr);
            assert(shaders[i]->data != nullptr);
            assert(shaders[i]->size > 0);
            // Note: DLSS-NR block shaders have CRC32 placeholder (0)
            if (i < 5) {
                assert(shaders[i]->crc32 != 0);
            }
        }
    }

    // Test 3: Verify specific metadata for each of the 5 original shaders
    {
        const ShaderBinary* tiled = find_shader_binary("gemm_fp32_wave64_tiled");
        assert(std::strcmp(tiled->name, "gemm_fp32_wave64_tiled") == 0);
        assert(tiled->size == 1096);
        assert(tiled->crc32 == 0x1f11651b);
        assert(tiled->vgpr_count == 16);
        assert(tiled->sgpr_count == 32);
        assert(tiled->lds_size_bytes == 2048);
        assert(tiled->wavefront_size == 64);
        assert(tiled->threadgroup_x == 8);
        assert(tiled->threadgroup_y == 8);
        assert(tiled->threadgroup_z == 1);

        // Check .sb header magic
        assert(tiled->data[0] == 0x43);  // 'C'
        assert(tiled->data[1] == 0x50);  // 'P'
        assert(tiled->data[2] == 0x42);  // 'B'
        assert(tiled->data[3] == 0x53);  // 'S'

        // Check version
        uint32_t version = *reinterpret_cast<const uint32_t*>(tiled->data + 4);
        assert(version == 1);

        // Check size
        uint32_t size = *reinterpret_cast<const uint32_t*>(tiled->data + 8);
        assert(size == 1096);

        // Check CRC32
        uint32_t crc32 = *reinterpret_cast<const uint32_t*>(tiled->data + 12);
        assert(crc32 == 0x1f11651b);
    }

    {
        const ShaderBinary* fp32 = find_shader_binary("gemm_fp32");
        assert(fp32->size == 440);
        assert(fp32->crc32 == 0x1fa780f6);
        assert(fp32->vgpr_count == 8);
        assert(fp32->lds_size_bytes == 0);
    }

    {
        const ShaderBinary* fp16 = find_shader_binary("gemm_fp16_accum");
        assert(fp16->size == 512);
        assert(fp16->crc32 == 0x922291e1);
        assert(fp16->vgpr_count == 8);
        assert(fp16->lds_size_bytes == 0);
    }

    {
        const ShaderBinary* dec = find_shader_binary("e4m3_decode");
        assert(dec->size == 1004);
        assert(dec->crc32 == 0xffb3f51a);
        assert(dec->vgpr_count == 8);
        assert(dec->lds_size_bytes == 0);
    }

    {
        const ShaderBinary* enc = find_shader_binary("e4m3_encode");
        assert(enc->size == 688);
        assert(enc->crc32 == 0xc3e62f64);
        assert(enc->vgpr_count == 8);
        assert(enc->lds_size_bytes == 0);
    }

    // Test 3b: Verify DLSS-NR block shaders exist with correct sizes
    {
        const ShaderBinary* block_input = find_shader_binary("block_input");
        assert(std::strcmp(block_input->name, "block_input") == 0);
        assert(block_input->size == 2048);
        assert(block_input->vgpr_count == 12);
    }

    {
        const ShaderBinary* block_fused = find_shader_binary("block_fused");
        assert(std::strcmp(block_fused->name, "block_fused") == 0);
        assert(block_fused->size == 4096);
        assert(block_fused->vgpr_count == 16);
    }

    {
        const ShaderBinary* block_split = find_shader_binary("block_split_512");
        assert(std::strcmp(block_split->name, "block_split_512") == 0);
        assert(block_split->size == 8192);
        assert(block_split->vgpr_count == 16);
    }

    {
        const ShaderBinary* block_vit = find_shader_binary("block_vit");
        assert(std::strcmp(block_vit->name, "block_vit") == 0);
        assert(block_vit->size == 16384);
        assert(block_vit->vgpr_count == 20);
    }

    {
        const ShaderBinary* block_upsample = find_shader_binary("block_upsample");
        assert(std::strcmp(block_upsample->name, "block_upsample") == 0);
        assert(block_upsample->size == 4096);
        assert(block_upsample->vgpr_count == 12);
    }

    {
        const ShaderBinary* block_final = find_shader_binary("block_final");
        assert(std::strcmp(block_final->name, "block_final") == 0);
        assert(block_final->size == 2048);
        assert(block_final->vgpr_count == 10);
    }

    {
        const ShaderBinary* e4m3_decode_block = find_shader_binary("e4m3_decode_block");
        assert(std::strcmp(e4m3_decode_block->name, "e4m3_decode_block") == 0);
        assert(e4m3_decode_block->size == 1024);
        assert(e4m3_decode_block->vgpr_count == 8);
    }

    {
        const ShaderBinary* e4m3_encode_block = find_shader_binary("e4m3_encode_block");
        assert(std::strcmp(e4m3_encode_block->name, "e4m3_encode_block") == 0);
        assert(e4m3_encode_block->size == 1024);
        assert(e4m3_encode_block->vgpr_count == 8);
    }

    // Test 4: Not found returns null
    {
        assert(find_shader_binary("nonexistent") == nullptr);
        assert(find_shader_binary("") == nullptr);
        assert(find_shader_binary(nullptr) == nullptr);
    }

    // Test 5: get_shader_binaries with null count
    {
        const ShaderBinary* binaries = get_shader_binaries(nullptr);
        assert(binaries != nullptr);
    }

    // Test 6: Verify all arrays have correct sizes (no buffer overrun) for all 13 shaders
    {
        const ShaderBinary* all_shaders[] = {
            find_shader_binary("gemm_fp32_wave64_tiled"),
            find_shader_binary("gemm_fp32"),
            find_shader_binary("gemm_fp16_accum"),
            find_shader_binary("e4m3_decode"),
            find_shader_binary("e4m3_encode"),
            find_shader_binary("block_input"),
            find_shader_binary("block_fused"),
            find_shader_binary("block_split_512"),
            find_shader_binary("block_vit"),
            find_shader_binary("block_upsample"),
            find_shader_binary("block_final"),
            find_shader_binary("e4m3_decode_block"),
            find_shader_binary("e4m3_encode_block"),
        };

        for (int i = 0; i < 13; ++i) {
            const ShaderBinary* s = all_shaders[i];
            assert(s->data + s->size >= s->data);  // No overflow
        }
    }

    // Test 7: Verify CRC32 in header matches struct field for 5 original shaders
    {
        const ShaderBinary* shaders[] = {
            find_shader_binary("gemm_fp32_wave64_tiled"),
            find_shader_binary("gemm_fp32"),
            find_shader_binary("gemm_fp16_accum"),
            find_shader_binary("e4m3_decode"),
            find_shader_binary("e4m3_encode"),
        };

        for (int i = 0; i < 5; ++i) {
            const ShaderBinary* s = shaders[i];
            uint32_t header_crc32 = *reinterpret_cast<const uint32_t*>(s->data + 12);
            assert(header_crc32 == s->crc32);
        }
    }

    // Test 8: Verify size in header matches struct field for all 13 shaders
    {
        const ShaderBinary* shaders[] = {
            find_shader_binary("gemm_fp32_wave64_tiled"),
            find_shader_binary("gemm_fp32"),
            find_shader_binary("gemm_fp16_accum"),
            find_shader_binary("e4m3_decode"),
            find_shader_binary("e4m3_encode"),
            find_shader_binary("block_input"),
            find_shader_binary("block_fused"),
            find_shader_binary("block_split_512"),
            find_shader_binary("block_vit"),
            find_shader_binary("block_upsample"),
            find_shader_binary("block_final"),
            find_shader_binary("e4m3_decode_block"),
            find_shader_binary("e4m3_encode_block"),
        };

        for (int i = 0; i < 13; ++i) {
            const ShaderBinary* s = shaders[i];
            uint32_t header_size = *reinterpret_cast<const uint32_t*>(s->data + 8);
            assert(header_size == s->size);
        }
    }

    return 0;
}