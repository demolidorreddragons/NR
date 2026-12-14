#include "gnm_enhance_dispatch.h"

namespace pne::gcn8 {
namespace {
// SQ_BUF_RSRC word3 (amdgfxregs.h): DST_SEL_X/Y/Z/W at
// 0/3/6/9 (X=4,Y=5,Z=6,W=7), NUM_FORMAT at 12 (UINT=4),
// DATA_FORMAT at 15 (32=4). Everything else zero: the
// ac_build_raw_buffer_descriptor default (no swizzle, no
// add-tid, mtype 0).
constexpr std::uint32_t kBufferWord3 =
    (4u << 0) | (5u << 3) | (6u << 6) | (7u << 9) |
    (4u << 12) | (4u << 15);
// PKT3 SET_SH_REG (0x76), count = values written, register
// offset (0x00B908 - 0x00B000) >> 2 = 0x908 >> 2 = 0x242
// (COMPUTE_USER_DATA_2; OpenGNM setpersistentregisterrange
// writes dword[1] = (regaddr - SI_SH_REG_OFFSET) >> 2,
// SI_SH_REG_OFFSET = 0xB000).
constexpr std::uint32_t kSetShRegHeader =
    (3u << 30) | (8u << 16) | (0x76u << 8) | 2u;  // compute shader type (device c0027602)
constexpr std::uint32_t kUserData2Offset = 0x242u;
}  // namespace

EnhanceDispatchError build_enhance_buffer_descriptor(
    std::uint64_t surface_addr, std::uint32_t surface_bytes,
    std::uint32_t out_dwords[kEnhanceSelfTestDescriptorDwords]) noexcept {
    if (!out_dwords) return EnhanceDispatchError::null_input;
    if (surface_addr == 0 || (surface_addr & 3u) != 0 ||
        surface_addr >= (1ull << 44))
        return EnhanceDispatchError::bad_address;
    if (surface_bytes == 0 || (surface_bytes & 3u) != 0)
        return EnhanceDispatchError::bad_size;
    // The V# base field is 44 bits: the whole surface must
    // end inside it, not merely start there.
    if (surface_addr + surface_bytes > (1ull << 44))
        return EnhanceDispatchError::bad_address;
    out_dwords[0] = static_cast<std::uint32_t>(surface_addr);
    // base_address_hi (12 bits in GnmBuffer) | stride 0.
    out_dwords[1] =
        static_cast<std::uint32_t>((surface_addr >> 32) & 0xfffu);
    out_dwords[2] = surface_bytes;  // num_records, raw buffer
    out_dwords[3] = kBufferWord3;
    return EnhanceDispatchError::none;
}

EnhanceDispatchError build_enhance_user_data_dcb_ex(
    std::uint64_t table_addr, bool ten_bit,
    std::uint32_t pixel_count, const EnhancePushParams& params,
    std::uint32_t out_dwords[kEnhanceSelfTestUserDataDwords]) noexcept {
    if (!out_dwords) return EnhanceDispatchError::null_input;
    if (pixel_count == 0) return EnhanceDispatchError::bad_size;
    if (params.veil_reduction > 100 || params.vibrance > 100 ||
        params.clarity > 100 || params.deep_blacks > 100 ||
        params.color_temperature < -50 ||
        params.color_temperature > 50)
        return EnhanceDispatchError::bad_size;
    if (params.multiplier < 1 || params.multiplier > 10)
        return EnhanceDispatchError::bad_size;
    // All-zero menu fields still dispatch: own neural at
    // 1x is a real effect, not identity.
    // 32-bit user SGPR: the whole 16-byte PSBC descriptor
    // table must end below 4 GiB, not merely start there
    // (a table at 0xFFFFFFF8 straddles the bound).
    if (table_addr == 0 || table_addr + 16u > 0x100000000ull ||
        (table_addr & 3u) != 0)
        return EnhanceDispatchError::bad_address;
    out_dwords[0] = kSetShRegHeader;
    out_dwords[1] = kUserData2Offset;
    out_dwords[2] = static_cast<std::uint32_t>(table_addr);
    out_dwords[3] = (ten_bit ? 1u : 0u) |
        (params.multiplier << 8);
    out_dwords[4] = pixel_count;
    out_dwords[5] = params.veil_reduction;
    out_dwords[6] = params.vibrance;
    out_dwords[7] = params.clarity;
    out_dwords[8] = params.deep_blacks;
    out_dwords[9] =
        static_cast<std::uint32_t>(params.color_temperature);
    return EnhanceDispatchError::none;
}

EnhanceDispatchError build_enhance_user_data_dcb(
    std::uint64_t table_addr,
    std::uint32_t out_dwords[kEnhanceSelfTestUserDataDwords]) noexcept {
    const EnhancePushParams params{kEnhanceSelfTestVeil,
        kEnhanceSelfTestVibrance, kEnhanceSelfTestClarity,
        kEnhanceSelfTestDeepBlacks, kEnhanceSelfTestTemperature,
        kEnhanceSelfTestMultiplier};
    return build_enhance_user_data_dcb_ex(
        table_addr, true, kEnhanceSelfTestPixels, params,
        out_dwords);
}

std::uint32_t enhance_selftest_pattern_pixel(
    std::uint32_t index) noexcept {
    const std::uint32_t r = (index * 37u + 11u) & 1023u;
    const std::uint32_t g = (index * 91u + 503u) & 1023u;
    const std::uint32_t b = (index * 53u + 7u) & 1023u;
    const std::uint32_t a = index & 3u;
    return (a << 30) | (r << 20) | (g << 10) | b;
}

}  // namespace pne::gcn8
