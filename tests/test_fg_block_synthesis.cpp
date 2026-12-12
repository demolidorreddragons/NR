// Host tests for A2R10 block-motion synthesis (v15):
// per-block motion vectors in native 10-bit depth, global
// fallback on bad matches, and fail-closed validation.
// Synthetic patterns only; nothing here reaches the screen.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "frame_generator_presentation.h"

using namespace pne::gcn8;

namespace {
constexpr std::uint32_t kW = 64, kH = 64;

std::int32_t pos_mod(std::int32_t v, std::int32_t m) {
    const std::int32_t r = v % m;
    return r < 0 ? r + m : r;
}

// Deterministic pseudo-random pattern, defined for any
// integer coordinate (including negative, via pos_mod).
void pattern(std::int32_t x, std::int32_t y, std::uint32_t rgb[3]) {
    rgb[0] = static_cast<std::uint32_t>(
        pos_mod(x * 37 + y * 11 + 123, 1024));
    rgb[1] = static_cast<std::uint32_t>(
        pos_mod(x * 17 + y * 53 + 71, 1024));
    rgb[2] = static_cast<std::uint32_t>(
        pos_mod(x * 29 + y * 7 + 311, 1024));
}

std::uint32_t pack10(std::uint32_t r, std::uint32_t g,
                     std::uint32_t b, std::uint32_t a = 3) {
    A2R10Pixel p;
    p.alpha2 = static_cast<std::uint8_t>(a);
    p.r10 = static_cast<std::uint16_t>(r);
    p.g10 = static_cast<std::uint16_t>(g);
    p.b10 = static_cast<std::uint16_t>(b);
    std::uint32_t packed = 0;
    assert(a2r10_pack(p, &packed));
    return packed;
}

std::uint32_t pack_pattern(std::int32_t x, std::int32_t y) {
    std::uint32_t rgb[3];
    pattern(x, y, rgb);
    return pack10(rgb[0], rgb[1], rgb[2]);
}

void fill_pattern(std::vector<std::uint32_t>& img,
                  std::int32_t shift_x) {
    for (std::uint32_t y = 0; y < kH; ++y)
        for (std::uint32_t x = 0; x < kW; ++x)
            img[y * kW + x] = pack_pattern(
                static_cast<std::int32_t>(x) + shift_x,
                static_cast<std::int32_t>(y));
}

void check_pixel(const std::vector<std::uint32_t>& img,
                 std::int32_t x, std::int32_t y,
                 std::int32_t expect_x, std::int32_t expect_y) {
    const A2R10Pixel got = a2r10_unpack(
        img[static_cast<std::size_t>(y) * kW +
            static_cast<std::size_t>(x)]);
    std::uint32_t rgb[3];
    pattern(expect_x, expect_y, rgb);
    assert(got.alpha2 == 3);
    assert(got.r10 == rgb[0] && got.g10 == rgb[1] &&
           got.b10 == rgb[2]);
}

A2R10BlockSynthesisRequest base_request(
    std::vector<std::uint32_t>& prev,
    std::vector<std::uint32_t>& curr,
    std::vector<std::uint32_t>& out) {
    A2R10BlockSynthesisRequest r;
    r.previous = {prev.data(), kW, kH, kW};
    r.current = {curr.data(), kW, kH, kW};
    r.output = {out.data(), kW, kH, kW};
    r.offset_x_pixels = -4;  // content moved +8: v = -2*offset
    r.offset_y_pixels = 0;
    r.previous_weight_permille = 500;
    r.current_weight_permille = 500;
    return r;
}
}  // namespace

int main() {
    // 1. Uniform +8 translation: every block matches the
    // predictor exactly; the midway frame is pattern(x-4).
    {
        std::vector<std::uint32_t> prev(kW * kH), curr(kW * kH),
            out(kW * kH, 0xdeadbeefu);
        fill_pattern(prev, 0);
        fill_pattern(curr, -8);
        A2R10BlockStats stats;
        auto req = base_request(prev, curr, out);
        req.stats = &stats;
        assert(a2r10_synthesize_blocks(req) == A2R10Result::ok);
        assert(stats.blocks_total == 16 && stats.blocks_matched == 16 &&
               stats.blocks_fallback == 0);
        for (std::uint32_t y = 20; y < 44; y += 5)
            for (std::uint32_t x = 20; x < 44; x += 5)
                check_pixel(out, static_cast<std::int32_t>(x),
                            static_cast<std::int32_t>(y),
                            static_cast<std::int32_t>(x) - 4,
                            static_cast<std::int32_t>(y));
    }

    // 2. Two motions: left half +8, right half -8. Block
    // matching follows each half; the global path cannot.
    // Blocks straddling the seam (x in [16,32) and [32,48))
    // sample across it, so their fate is asserted loosely
    // (>= 1 fallback); pixels are checked only in blocks
    // fully clear of the seam.
    {
        std::vector<std::uint32_t> prev(kW * kH), curr(kW * kH),
            out(kW * kH, 0xdeadbeefu),
            global_out(kW * kH, 0xdeadbeefu);
        fill_pattern(prev, 0);
        for (std::uint32_t y = 0; y < kH; ++y)
            for (std::uint32_t x = 0; x < kW; ++x)
                curr[y * kW + x] = pack_pattern(
                    static_cast<std::int32_t>(x) +
                        (x < kW / 2 ? -8 : 8),
                    static_cast<std::int32_t>(y));
        A2R10BlockStats stats;
        auto req = base_request(prev, curr, out);
        req.stats = &stats;
        assert(a2r10_synthesize_blocks(req) == A2R10Result::ok);
        assert(stats.blocks_total == 16 &&
               stats.blocks_matched + stats.blocks_fallback == 16 &&
               stats.blocks_matched >= 8 &&
               stats.blocks_fallback >= 1);
        check_pixel(out, 8, 20, 4, 20);    // left: pattern(x-4)
        check_pixel(out, 56, 20, 60, 20);  // right: pattern(x+4)
        check_pixel(out, 8, 40, 4, 40);
        check_pixel(out, 56, 40, 60, 40);
        // Global-only synthesis is wrong on the right half.
        assert(a2r10_synthesize(
                   {prev.data(), kW, kH, kW},
                   {curr.data(), kW, kH, kW},
                   {global_out.data(), kW, kH, kW}, -4, 0, 500,
                   500) == A2R10Result::ok);
        assert(global_out[20 * kW + 56] != out[20 * kW + 56]);
    }

    // 2b. Uniform -8 translation (negative direction):
    // offset +4, predictor v = -8, midway is pattern(x+4).
    {
        std::vector<std::uint32_t> prev(kW * kH), curr(kW * kH),
            out(kW * kH, 0xdeadbeefu);
        fill_pattern(prev, 0);
        fill_pattern(curr, 8);
        A2R10BlockStats stats;
        auto req = base_request(prev, curr, out);
        req.offset_x_pixels = 4;
        req.stats = &stats;
        assert(a2r10_synthesize_blocks(req) == A2R10Result::ok);
        assert(stats.blocks_total == 16 && stats.blocks_matched == 16 &&
               stats.blocks_fallback == 0);
        for (std::uint32_t y = 20; y < 44; y += 5)
            for (std::uint32_t x = 20; x < 44; x += 5)
                check_pixel(out, static_cast<std::int32_t>(x),
                            static_cast<std::int32_t>(y),
                            static_cast<std::int32_t>(x) + 4,
                            static_cast<std::int32_t>(y));
    }

    // 3. Occlusion: one curr block is black, so no vector
    // matches it; that block falls back to the global blend
    // while the rest still matches. The block left of it
    // (x in [16,32)) also falls back: its motion-compensated
    // samples reach 4 px into the black square (4 of 16
    // samples), mean SAD 117.2 > 80 gate. Measured 14/2,
    // not 15/1: a block straddling the occlusion boundary
    // honestly fails the gate instead of subdividing.
    {
        std::vector<std::uint32_t> prev(kW * kH), curr(kW * kH),
            out(kW * kH, 0xdeadbeefu);
        fill_pattern(prev, 0);
        fill_pattern(curr, -8);
        for (std::uint32_t y = 32; y < 48; ++y)
            for (std::uint32_t x = 32; x < 48; ++x)
                curr[y * kW + x] = pack10(0, 0, 0);
        A2R10BlockStats stats;
        auto req = base_request(prev, curr, out);
        req.stats = &stats;
        assert(a2r10_synthesize_blocks(req) == A2R10Result::ok);
        assert(stats.blocks_total == 16 &&
               stats.blocks_matched == 14 &&
               stats.blocks_fallback == 2);
        check_pixel(out, 20, 20, 16, 20);  // still matched
        // Occluded block pixel == global 50/50 blend of
        // prev(x-4) with black: (P*500+500)/1000 per channel.
        const A2R10Pixel got =
            a2r10_unpack(out[40 * kW + 40]);
        std::uint32_t rgb[3];
        pattern(36, 40, rgb);
        assert(got.r10 == (rgb[0] * 500u + 500u) / 1000u);
        assert(got.g10 == (rgb[1] * 500u + 500u) / 1000u);
        assert(got.b10 == (rgb[2] * 500u + 500u) / 1000u);
    }

    // 4. Global mode == a2r10_synthesize exactly, stats zero.
    {
        std::vector<std::uint32_t> prev(kW * kH), curr(kW * kH),
            out(kW * kH, 0xdeadbeefu),
            global_out(kW * kH, 0xdeadbeefu);
        fill_pattern(prev, 0);
        fill_pattern(curr, -8);
        A2R10BlockStats stats;
        auto req = base_request(prev, curr, out);
        req.motion_estimation =
            A2R10MotionEstimation::global_translation;
        req.stats = &stats;
        assert(a2r10_synthesize_blocks(req) == A2R10Result::ok);
        assert(stats.blocks_total == 0);
        assert(a2r10_synthesize(
                   {prev.data(), kW, kH, kW},
                   {curr.data(), kW, kH, kW},
                   {global_out.data(), kW, kH, kW}, -4, 0, 500,
                   500) == A2R10Result::ok);
        assert(out == global_out);
    }

    // 5. Frame too small for 2x2 blocks: global wholesale.
    {
        constexpr std::uint32_t kSmallW = 16, kSmallH = 16;
        std::vector<std::uint32_t> prev(kSmallW * kSmallH),
            curr(kSmallW * kSmallH),
            out(kSmallW * kSmallH, 0xdeadbeefu),
            global_out(kSmallW * kSmallH, 0xdeadbeefu);
        for (std::uint32_t y = 0; y < kSmallH; ++y)
            for (std::uint32_t x = 0; x < kSmallW; ++x) {
                prev[y * kSmallW + x] =
                    pack_pattern(static_cast<std::int32_t>(x),
                                 static_cast<std::int32_t>(y));
                curr[y * kSmallW + x] = pack_pattern(
                    static_cast<std::int32_t>(x) - 8,
                    static_cast<std::int32_t>(y));
            }
        A2R10BlockStats stats;
        A2R10BlockSynthesisRequest req;
        req.previous = {prev.data(), kSmallW, kSmallH, kSmallW};
        req.current = {curr.data(), kSmallW, kSmallH, kSmallW};
        req.output = {out.data(), kSmallW, kSmallH, kSmallW};
        req.offset_x_pixels = -4;
        req.previous_weight_permille = 500;
        req.current_weight_permille = 500;
        req.stats = &stats;
        assert(a2r10_synthesize_blocks(req) == A2R10Result::ok);
        assert(stats.blocks_total == 0);
        assert(a2r10_synthesize(
                   {prev.data(), kSmallW, kSmallH, kSmallW},
                   {curr.data(), kSmallW, kSmallH, kSmallW},
                   {global_out.data(), kSmallW, kSmallH, kSmallW},
                   -4, 0, 500, 500) == A2R10Result::ok);
        assert(out == global_out);
    }

    // 6. Fail-closed: every invalid input leaves the output
    // untouched.
    {
        std::vector<std::uint32_t> prev(kW * kH), curr(kW * kH),
            out(kW * kH, 0xdeadbeefu);
        fill_pattern(prev, 0);
        fill_pattern(curr, -8);
        const auto expect_reject = [&](A2R10BlockSynthesisRequest bad,
                                       A2R10Result want) {
            std::fill(out.begin(), out.end(), 0xdeadbeefu);
            assert(a2r10_synthesize_blocks(bad) == want);
            assert(out[0] == 0xdeadbeefu &&
                   out[kW * kH - 1] == 0xdeadbeefu);
        };
        {
            auto bad = base_request(prev, curr, out);
            bad.block_size_pixels = 4;
            expect_reject(bad, A2R10Result::invalid_argument);
        }
        {
            auto bad = base_request(prev, curr, out);
            bad.block_size_pixels = 64;
            expect_reject(bad, A2R10Result::invalid_argument);
        }
        {
            auto bad = base_request(prev, curr, out);
            bad.search_radius_pixels = 33;
            expect_reject(bad, A2R10Result::invalid_argument);
        }
        {
            auto bad = base_request(prev, curr, out);
            bad.previous_weight_permille = 600;
            bad.current_weight_permille = 500;
            expect_reject(bad, A2R10Result::invalid_weights);
        }
        {
            auto bad = base_request(prev, curr, out);
            bad.offset_x_pixels = static_cast<std::int32_t>(kW) + 1;
            expect_reject(bad, A2R10Result::invalid_offset);
        }
        {
            auto bad = base_request(prev, curr, out);
            bad.output.pixels = curr.data();  // aliases input
            expect_reject(bad,
                          A2R10Result::output_aliases_input);
        }
        {
            auto bad = base_request(prev, curr, out);
            bad.output.width = kW / 2;
            expect_reject(bad, A2R10Result::geometry_mismatch);
        }
        {
            // Stats struct aliasing the output buffer.
            auto bad = base_request(prev, curr, out);
            bad.stats = reinterpret_cast<A2R10BlockStats*>(
                out.data());
            expect_reject(bad, A2R10Result::invalid_argument);
        }
        {
            auto bad = base_request(prev, curr, out);
            bad.motion_estimation =
                static_cast<A2R10MotionEstimation>(9);
            expect_reject(bad, A2R10Result::invalid_argument);
        }
    }

    // 7. Coarse-to-fine search finds a motion the global
    // predictor does not name: smooth pattern, +6 px content
    // motion, offset 0 (predictor v=0, exact v=12). Spatial
    // predictors propagate it after the first blocks.
    {
        std::vector<std::uint32_t> prev(kW * kH), curr(kW * kH),
            out(kW * kH, 0xdeadbeefu);
        const auto smooth = [](std::int32_t x, std::int32_t y) {
            return pack10(
                static_cast<std::uint32_t>((x * 8 + y * 2) & 1023),
                static_cast<std::uint32_t>((x * 4 + y * 6) & 1023),
                static_cast<std::uint32_t>((x * 2 + y * 10) & 1023));
        };
        for (std::uint32_t y = 0; y < kH; ++y)
            for (std::uint32_t x = 0; x < kW; ++x) {
                prev[y * kW + x] = smooth(
                    static_cast<std::int32_t>(x),
                    static_cast<std::int32_t>(y));
                curr[y * kW + x] = smooth(
                    static_cast<std::int32_t>(x) - 6,
                    static_cast<std::int32_t>(y));
            }
        A2R10BlockStats stats;
        auto req = base_request(prev, curr, out);
        req.offset_x_pixels = 0;
        req.stats = &stats;
        assert(a2r10_synthesize_blocks(req) == A2R10Result::ok);
        assert(stats.blocks_matched >= 12);
        // Interior pixel is the midway smooth(x-3,y).
        const A2R10Pixel got = a2r10_unpack(out[32 * kW + 32]);
        const A2R10Pixel want = a2r10_unpack(smooth(29, 32));
        assert(got.r10 == want.r10 && got.g10 == want.g10 &&
               got.b10 == want.b10);
    }

    // 8. Non-500 permille weights blend exactly (reciprocal
    // division path, no per-pixel divide).
    {
        std::vector<std::uint32_t> prev(kW * kH), curr(kW * kH),
            out(kW * kH, 0xdeadbeefu);
        fill_pattern(prev, 0);
        fill_pattern(curr, -8);
        auto req = base_request(prev, curr, out);
        req.previous_weight_permille = 250;
        req.current_weight_permille = 750;
        assert(a2r10_synthesize_blocks(req) == A2R10Result::ok);
        std::uint32_t rgb[3];
        pattern(16, 20, rgb);  // prev sample at x-4 == curr
        const A2R10Pixel got = a2r10_unpack(out[20 * kW + 20]);
        assert(got.r10 == rgb[0] && got.g10 == rgb[1] &&
               got.b10 == rgb[2]);
        // Global path with the same weights on a fade.
        std::vector<std::uint32_t> black(kW * kH, pack10(0, 0, 0)),
            white(kW * kH, pack10(1023, 1023, 1023)),
            fade(kW * kH, 0);
        assert(a2r10_synthesize(
                   {black.data(), kW, kH, kW},
                   {white.data(), kW, kH, kW},
                   {fade.data(), kW, kH, kW}, 0, 0, 250, 750) ==
               A2R10Result::ok);
        const A2R10Pixel f = a2r10_unpack(fade[0]);
        assert(f.r10 == (1023u * 750u + 500u) / 1000u);
    }

    std::printf("fg_block_synthesis ok\n");
    return 0;
}
