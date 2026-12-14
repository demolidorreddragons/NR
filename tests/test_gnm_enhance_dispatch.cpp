#include "gnm_enhance_dispatch.h"

#include <cassert>
#include <cstdio>

using namespace pne::gcn8;

int main() {
    // V# descriptor: raw uint32 SSBO, stride 0,
    // num_records = bytes, DST_SEL XYZW / UINT / DATA 32.
    std::uint32_t desc[4] = {};
    assert(build_enhance_buffer_descriptor(
               0x0000000123456000ull, 4096 * 4, desc) ==
           EnhanceDispatchError::none);
    assert(desc[0] == 0x23456000u);
    assert(desc[1] == 0x1u);  // base hi, stride 0
    assert(desc[2] == 4096u * 4u);
    assert(desc[3] ==
           ((4u << 0) | (5u << 3) | (6u << 6) | (7u << 9) |
            (4u << 12) | (4u << 15)));
    assert(build_enhance_buffer_descriptor(0, 16, desc) ==
           EnhanceDispatchError::bad_address);
    assert(build_enhance_buffer_descriptor(0x1002, 16, desc) ==
           EnhanceDispatchError::bad_address);
    assert(build_enhance_buffer_descriptor(1ull << 44, 16, desc) ==
           EnhanceDispatchError::bad_address);
    // Surface starting inside the 44-bit V# base but
    // crossing it also fails; ending exactly at it passes.
    assert(build_enhance_buffer_descriptor(
               (1ull << 44) - 8, 16, desc) ==
           EnhanceDispatchError::bad_address);
    assert(build_enhance_buffer_descriptor(
               (1ull << 44) - 16, 16, desc) ==
           EnhanceDispatchError::none);
    assert(build_enhance_buffer_descriptor(0x1000, 0, desc) ==
           EnhanceDispatchError::bad_size);
    assert(build_enhance_buffer_descriptor(0x1000, 16, nullptr) ==
           EnhanceDispatchError::null_input);

    // User-data packet: SET_SH_REG COMPUTE_USER_DATA_2..9,
    // table addr + 7 inline push constants in .comp order.
    std::uint32_t ud[10] = {};
    assert(build_enhance_user_data_dcb(0x80002000ull, ud) ==
           EnhanceDispatchError::none);
    assert(ud[0] == ((3u << 30) | (8u << 16) | (0x76u << 8) | 2u));
    assert(ud[1] == 0x242u);  // (0xB908-0xB000)>>2: USER_DATA_2
    assert(ud[2] == 0x80002000u);
    assert(ud[3] == (1u | (kEnhanceSelfTestMultiplier << 8)));
    assert(ud[4] == kEnhanceSelfTestPixels);
    assert(ud[5] == kEnhanceSelfTestVeil);
    assert(ud[6] == kEnhanceSelfTestVibrance);
    assert(ud[7] == kEnhanceSelfTestClarity);
    assert(ud[8] == kEnhanceSelfTestDeepBlacks);
    assert(ud[9] ==
           static_cast<std::uint32_t>(kEnhanceSelfTestTemperature));
    // Table must fit the 32-bit user SGPR.
    assert(build_enhance_user_data_dcb(0x100000000ull, ud) ==
           EnhanceDispatchError::bad_address);
    assert(build_enhance_user_data_dcb(0, ud) ==
           EnhanceDispatchError::bad_address);
    // Whole 16-byte table below 4 GiB, not just its start.
    assert(build_enhance_user_data_dcb(0xFFFFFFF8ull, ud) ==
           EnhanceDispatchError::bad_address);
    assert(build_enhance_user_data_dcb(0xFFFFFFF0ull, ud) ==
           EnhanceDispatchError::none);

    // Geometry: 8x8 groups of 8x8 threads cover 64x64.
    assert(kEnhanceSelfTestGroupsX * 8 == kEnhanceSelfTestWidth);
    assert(kEnhanceSelfTestGroupsY * 8 == kEnhanceSelfTestHeight);
    assert((kEnhanceSelfTestCodeOffset & 255) == 0);
    assert(kEnhanceSelfTestSurfaceOffset +
               kEnhanceSelfTestPixels * 4 <=
           2ull * 1024 * 1024);

    // Pattern: varied channels, alpha cycles 0..3.
    assert(enhance_selftest_pattern_pixel(0) !=
           enhance_selftest_pattern_pixel(1));
    assert((enhance_selftest_pattern_pixel(3) >> 30) == 3u);
    assert((enhance_selftest_pattern_pixel(4) >> 30) == 0u);

    std::printf("gnm_enhance_dispatch ok\n");
    return 0;
}
