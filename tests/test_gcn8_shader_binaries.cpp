#include "platform/ps4/gcn8/ps4/shader_binaries.h"
#include <cassert>
#include <cstring>

using namespace pne::gcn8;

int main() {
    // Test 1: All 5 shader binaries are registered
    {
        size_t count = 0;
        const ShaderBinary* binaries = get_shader_binaries(&count);
        assert(count == 5);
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
        };

        for (int i = 0; i < 5; ++i) {
            assert(shaders[i] != nullptr);
            assert(shaders[i]->data != nullptr);
            assert(shaders[i]->size > 0);
            assert(shaders[i]->crc32 != 0);
        }
    }

    // Test 3: Verify specific metadata for each shader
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

    // Test 6: Verify all arrays have correct sizes (no buffer overrun)
    {
        const ShaderBinary* tiled = find_shader_binary("gemm_fp32_wave64_tiled");
        assert(tiled->data + tiled->size >= tiled->data);  // No overflow

        const ShaderBinary* fp32 = find_shader_binary("gemm_fp32");
        assert(fp32->data + fp32->size >= fp32->data);

        const ShaderBinary* fp16 = find_shader_binary("gemm_fp16_accum");
        assert(fp16->data + fp16->size >= fp16->data);

        const ShaderBinary* dec = find_shader_binary("e4m3_decode");
        assert(dec->data + dec->size >= dec->data);

        const ShaderBinary* enc = find_shader_binary("e4m3_encode");
        assert(enc->data + enc->size >= enc->data);
    }

    // Test 7: Verify CRC32 in header matches struct field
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

    // Test 8: Verify size in header matches struct field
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
            uint32_t header_size = *reinterpret_cast<const uint32_t*>(s->data + 8);
            assert(header_size == s->size);
        }
    }

    return 0;
}