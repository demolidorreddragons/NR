#include "gpu_enhance_simulator.h"

namespace pne::gcn8 {
namespace {
// PKT3 SET_SH_REG (0x76); count = dwords after the header
// minus one, so 10 dwords total carry count 8. Register
// offset (0x00B908 - 0x00B000) >> 2 = 0x908 >> 2 = 0x242
// (COMPUTE_USER_DATA_2). Mirrors gnm_enhance_dispatch.cpp.
constexpr std::uint32_t kSetShRegHeader =
    (3u << 30) | (8u << 16) | (0x76u << 8);
constexpr std::uint32_t kUserData2Offset = 0x242u;
// SQ_BUF_RSRC word3 (amdgfxregs.h): DST_SEL_X/Y/Z/W at
// 0/3/6/9 (X=4,Y=5,Z=6,W=7), NUM_FORMAT at 12 (UINT=4),
// DATA_FORMAT at 15 (32=4). Mirrors gnm_enhance_dispatch.cpp.
constexpr std::uint32_t kBufferWord3 =
    (4u << 0) | (5u << 3) | (6u << 6) | (7u << 9) |
    (4u << 12) | (4u << 15);

std::int32_t clamp_chan(std::int32_t v, std::int32_t mx) noexcept {
    return v < 0 ? 0 : (v > mx ? mx : v);
}

// .comp enhance_channel(v, temp_delta, mx, factor, veil_off,
// mid); deep_blacks is push.deep_blacks there.
std::int32_t enhance_channel(std::int32_t v,
                             std::int32_t temp_delta,
                             std::int32_t mx, std::int32_t factor,
                             std::int32_t veil_off, std::int32_t mid,
                             std::int32_t deep_blacks) noexcept {
    std::int32_t c = v + temp_delta - veil_off;
    c = mid + (c - mid) * factor / 1000;
    if (c > 0 && c < mx) {
        // .comp: int q = c * (mx - c) / mx;
        //        c -= q * int(push.deep_blacks) / 200;
        const std::int32_t q = c * (mx - c) / mx;
        c -= q * deep_blacks / 200;
    }
    return clamp_chan(c, mx);
}

}  // namespace

EnhanceSimError decode_enhance_dispatch(
    const std::uint32_t user_data_dcb[10],
    const std::uint32_t descriptor[4],
    EnhanceSimParams* out) noexcept {
    if (!user_data_dcb || !descriptor || !out)
        return EnhanceSimError::null_input;
    *out = EnhanceSimParams{};
    if (user_data_dcb[0] != kSetShRegHeader)
        return EnhanceSimError::bad_user_data_header;
    if (user_data_dcb[1] != kUserData2Offset)
        return EnhanceSimError::bad_user_data_offset;
    // DCB dwords 2..9 are USER_DATA_2..9: table address (the
    // 32-bit user SGPR) + the 7 inline push constants in
    // .comp order.
    out->table_addr = user_data_dcb[2];
    if (out->table_addr == 0 || (out->table_addr & 3u) != 0)
        return EnhanceSimError::bad_table_address;
    out->ten_bit = user_data_dcb[3] & 1u;
    out->multiplier = (user_data_dcb[3] >> 8) & 0xfu;
    out->pixel_count = user_data_dcb[4];
    if (out->pixel_count == 0)
        return EnhanceSimError::bad_pixel_count;
    out->veil_reduction = user_data_dcb[5];
    out->vibrance = user_data_dcb[6];
    out->clarity = user_data_dcb[7];
    out->deep_blacks = user_data_dcb[8];
    out->color_temperature =
        static_cast<std::int32_t>(user_data_dcb[9]);
    // DisplayEnhanceParams ranges (.comp header comment).
    if ((user_data_dcb[3] & ~0xf01u) != 0 ||
        out->multiplier < 1 || out->multiplier > 10 ||
        out->veil_reduction > 100 ||
        out->vibrance > 100 || out->clarity > 100 ||
        out->deep_blacks > 100 ||
        out->color_temperature < -50 ||
        out->color_temperature > 50)
        return EnhanceSimError::bad_param_range;
    // V#: word0 base lo, word1 base hi (12 bits) + stride,
    // word2 num_records (bytes, raw buffer), word3 format.
    if (descriptor[3] != kBufferWord3)
        return EnhanceSimError::bad_descriptor_word3;
    if ((descriptor[1] & 0xfffff000u) != 0)
        return EnhanceSimError::bad_descriptor_stride;
    out->surface_addr =
        static_cast<std::uint64_t>(descriptor[0]) |
        (static_cast<std::uint64_t>(descriptor[1] & 0xfffu) << 32);
    if (out->surface_addr == 0 ||
        (out->surface_addr & 3u) != 0 ||
        out->surface_addr >= (1ull << 44))
        return EnhanceSimError::bad_descriptor_address;
    out->surface_bytes = descriptor[2];
    if (out->surface_bytes == 0 ||
        (out->surface_bytes & 3u) != 0)
        return EnhanceSimError::bad_descriptor_size;
    // The shader enhances the surface in place, one uint32
    // per thread: the V# must span exactly pixel_count
    // pixels, no more (a short V# would fault/clamp the
    // tail) and no less.
    if (static_cast<std::uint64_t>(out->pixel_count) * 4ull !=
        out->surface_bytes)
        return EnhanceSimError::bad_descriptor_size;
    return EnhanceSimError::none;
}

std::uint32_t simulate_enhance_pixel(
    std::uint32_t px, const EnhanceSimParams& params) noexcept {
    // .comp main(): bool ten = push.ten_bit != 0u;
    // int mx = ten ? 1023 : 255; uint step = ten ? 10u : 8u;
    const bool ten = params.ten_bit != 0;
    const std::int32_t mx = ten ? 1023 : 255;
    const std::uint32_t step = ten ? 10u : 8u;

    const std::int32_t temp_off =
        params.color_temperature * mx / 500;
    const std::int32_t factor =
        1000 + static_cast<std::int32_t>(params.veil_reduction) * 4 +
        static_cast<std::int32_t>(params.clarity) * 3;
    const std::int32_t veil_off =
        static_cast<std::int32_t>(params.veil_reduction) * mx / 1000;
    const std::int32_t mid = mx / 2;

    // Enhance pass, channels packed back into one uint.
    std::uint32_t packed = 0;
    std::int32_t sum = 0;
    std::int32_t hi = 0;
    std::int32_t lo = mx;
    for (std::uint32_t i = 0; i < 3; ++i) {
        const std::uint32_t sh = (2u - i) * step;
        std::int32_t v =
            static_cast<std::int32_t>((px >> sh) &
                                      static_cast<std::uint32_t>(mx));
        // temp_delta: +temp_off (r), 0 (g), -temp_off (b).
        v = enhance_channel(v, temp_off * (1 - static_cast<std::int32_t>(i)),
                            mx, factor, veil_off, mid,
                            static_cast<std::int32_t>(params.deep_blacks));
        packed |= static_cast<std::uint32_t>(v) << sh;
        sum += v;
        hi = hi > v ? hi : v;
        lo = lo < v ? lo : v;
    }

    // Vibrance (.comp: /1000 reference form).
    const std::int32_t r = static_cast<std::int32_t>(
        (packed >> (2u * step)) & static_cast<std::uint32_t>(mx));
    const std::int32_t g = static_cast<std::int32_t>(
        (packed >> step) & static_cast<std::uint32_t>(mx));
    const std::int32_t b = static_cast<std::int32_t>(
        packed & static_cast<std::uint32_t>(mx));
    std::int32_t excess =
        6 * static_cast<std::int32_t>(params.vibrance);
    if (hi - lo > mx / 2) excess /= 2;
    if (r > g && g > b && r - b > mx / 16 && r - b < mx / 2)
        excess = excess * 7 / 10;
    const std::int32_t gain = 1000 + excess;
    const std::int32_t avg = sum / 3;

    std::int32_t base[3];
    for (std::uint32_t i = 0; i < 3; ++i) {
        const std::uint32_t sh = (2u - i) * step;
        std::int32_t v = static_cast<std::int32_t>(
            (packed >> sh) & static_cast<std::uint32_t>(mx));
        base[i] = clamp_chan(avg + (v - avg) * gain / 1000, mx);
    }
    // DLSZIKA own residual MLP transliteration (.comp):
    // 3 -> 6 integer SiLU -> 3, relevance blend vs base.
    auto silu = [](std::int32_t x) {
        if (x <= -1000) return 0;
        if (x >= 1000) return x;
        return x * (x + 1000) / 2000;
    };
    const std::int32_t luma =
        (212 * base[0] + 715 * base[1] + 72 * base[2]) / mx;
    std::int32_t hi2 = base[0], lo2 = base[0];
    for (int i = 1; i < 3; ++i) {
        if (base[i] > hi2) hi2 = base[i];
        if (base[i] < lo2) lo2 = base[i];
    }
    const std::int32_t sat = (hi2 - lo2) * 1000 / mx;
    const std::int32_t h[6] = {
        silu(2 * luma - 1000), silu(1000 - 2 * luma),
        silu(2 * (base[0] - base[1]) * 1000 / mx),
        silu(2 * (base[1] - base[2]) * 1000 / mx),
        silu(2 * (base[2] - base[0]) * 1000 / mx),
        silu(2 * sat - 500)};
    const std::int32_t w[18] = {
        18, -10, 22, 0, -14, 10,
        16, -9, -12, 20, 0, 8,
        14, -8, 0, -12, 20, 8};
    const std::int32_t m =
        static_cast<std::int32_t>(params.multiplier);
    std::uint32_t out_px =
        px & (ten ? 0xc0000000u : 0xff000000u);
    for (std::uint32_t i = 0; i < 3; ++i) {
        std::int32_t residual = 0;
        for (std::uint32_t j = 0; j < 6; ++j)
            residual += w[i * 6 + j] * h[j];
        const std::int32_t neural = clamp_chan(
            base[i] + (residual / 1000) * mx / 1000, mx);
        const std::int32_t v = clamp_chan(
            (base[i] + m * neural) / (1 + m), mx);
        out_px |= static_cast<std::uint32_t>(v)
                  << ((2u - i) * step);
    }
    return out_px;
}

EnhanceSimError simulate_enhance_dispatch(
    const EnhanceSimParams& params, std::uint32_t groups_x,
    std::uint32_t groups_y, std::uint32_t local_x,
    std::uint32_t local_y, std::uint32_t* surface_io) noexcept {
    if (!surface_io) return EnhanceSimError::null_input;
    if (!groups_x || !groups_y || !local_x || !local_y ||
        params.pixel_count == 0)
        return EnhanceSimError::bad_dispatch_dims;
    // Total threads must fit in uint32 gid space; the
    // self-test grid is 64x64 == pixel_count exactly.
    const std::uint64_t total =
        static_cast<std::uint64_t>(groups_x) * local_x *
        static_cast<std::uint64_t>(groups_y) * local_y;
    if (total > 0xffffffffull)
        return EnhanceSimError::bad_dispatch_dims;
    // Exact-once coverage, analytically: gid = x +
    // y*threads_x over the threads rectangle is a bijection
    // onto [0, total), so coverage of [0, pixel_count) is
    // exact iff total >= pixel_count (surplus threads return
    // in the .comp). The old bitmap capped the simulator at
    // the 64x64 self-test size and could not prove the
    // display dispatch; a bad grid still leaves the surface
    // untouched because this check precedes the pixel pass.
    if (total < params.pixel_count)
        return EnhanceSimError::coverage_gap;
    for (std::uint32_t i = 0; i < params.pixel_count; ++i)
        surface_io[i] = simulate_enhance_pixel(surface_io[i], params);
    return EnhanceSimError::none;
}

const char* enhance_sim_error_string(EnhanceSimError error) noexcept {
    switch (error) {
        case EnhanceSimError::none: return "none";
        case EnhanceSimError::null_input: return "null_input";
        case EnhanceSimError::bad_user_data_header:
            return "bad_user_data_header";
        case EnhanceSimError::bad_user_data_offset:
            return "bad_user_data_offset";
        case EnhanceSimError::bad_table_address:
            return "bad_table_address";
        case EnhanceSimError::bad_pixel_count:
            return "bad_pixel_count";
        case EnhanceSimError::bad_param_range:
            return "bad_param_range";
        case EnhanceSimError::bad_descriptor_word3:
            return "bad_descriptor_word3";
        case EnhanceSimError::bad_descriptor_address:
            return "bad_descriptor_address";
        case EnhanceSimError::bad_descriptor_size:
            return "bad_descriptor_size";
        case EnhanceSimError::bad_descriptor_stride:
            return "bad_descriptor_stride";
        case EnhanceSimError::bad_dispatch_dims:
            return "bad_dispatch_dims";
        case EnhanceSimError::coverage_gap: return "coverage_gap";
        case EnhanceSimError::coverage_overlap:
            return "coverage_overlap";
    }
    return "unknown";
}

}  // namespace pne::gcn8
