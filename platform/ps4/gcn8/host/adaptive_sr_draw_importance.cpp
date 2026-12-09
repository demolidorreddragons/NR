#include "adaptive_sr_draw_importance.h"

#include <cstring>

namespace pne::gcn8 {
namespace {

float clamp01(float v) noexcept {
    if (!(v > 0.0f)) return 0.0f;  // also rejects NaN
    return v > 1.0f ? 1.0f : v;
}

// std::max/std::min equivalents (same NaN behaviour), without
// <algorithm>: its libc++ chain needs nanosleep, absent from the
// OpenOrbis headers (see adaptive_sr_scheduler.cpp).
template <typename T>
T max_of(T a, T b) noexcept {
    return a < b ? b : a;
}
template <typename T>
T min_of(T a, T b) noexcept {
    return b < a ? b : a;
}

// std::nextafter(v, 0) for v in (0, 1] (the only range clamp01
// leaves here): the next float down is one bit-pattern step.
// Avoids <cmath> for the same OpenOrbis reason as above.
float next_down(float v) noexcept {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    --bits;
    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

// Detail/alpha discounts for transparent draws, and the reference
// texture size the density proxy is normalized against.
constexpr float kTransparentFactor = 0.5f;
constexpr float kReferenceTextureDim = 1024.0f;

}  // namespace

SrDrawError accumulate_draw_importance(const SrDrawSample* draws,
                                       std::size_t draw_count,
                                       std::uint32_t grid_w,
                                       std::uint32_t grid_h,
                                       SrTileInput* tiles) noexcept {
    if (draw_count > 0 && draws == nullptr) return SrDrawError::null_draws;
    if (tiles == nullptr) return SrDrawError::null_tiles;
    if (grid_w == 0 || grid_h == 0) return SrDrawError::bad_grid;
    const std::size_t tile_count =
        static_cast<std::size_t>(grid_w) * grid_h;
    if (tile_count > kMaxSrTiles) return SrDrawError::too_many_tiles;

    const float tile_w = 1.0f / static_cast<float>(grid_w);
    const float tile_h = 1.0f / static_cast<float>(grid_h);

    for (std::size_t d = 0; d < draw_count; ++d) {
        const SrDrawSample& draw = draws[d];
        const float x0 = clamp01(draw.x0);
        const float y0 = clamp01(draw.y0);
        const float x1 = clamp01(draw.x1);
        const float y1 = clamp01(draw.y1);
        if (x1 <= x0 || y1 <= y0) continue;  // empty/inverted: ignore

        // Detail proxy: texels per screen unit. A 1024px texture in
        // a quarter-screen rect is detail-rich; the same texture
        // fullscreen is already at its limit. HUD gets no detail
        // credit (native-res UI), transparent draws are discounted.
        float detail = 0.0f;
        if (!draw.hud && draw.texture_max_dim > 0) {
            const float screen_span = max_of(x1 - x0, y1 - y0);
            const float density =
                static_cast<float>(draw.texture_max_dim) /
                (screen_span * kReferenceTextureDim);
            detail = clamp01(density);
            if (draw.transparent) detail *= kTransparentFactor;
        }
        const float motion = clamp01(draw.motion);
        const float alpha = draw.transparent ? kTransparentFactor : 1.0f;

        const std::uint32_t tx0 =
            min_of(grid_w - 1, static_cast<std::uint32_t>(x0 / tile_w));
        const std::uint32_t ty0 =
            min_of(grid_h - 1, static_cast<std::uint32_t>(y0 / tile_h));
        const std::uint32_t tx1 =
            min_of(grid_w - 1,
                   static_cast<std::uint32_t>(next_down(x1) / tile_w));
        const std::uint32_t ty1 =
            min_of(grid_h - 1,
                   static_cast<std::uint32_t>(next_down(y1) / tile_h));

        for (std::uint32_t ty = ty0; ty <= ty1; ++ty) {
            for (std::uint32_t tx = tx0; tx <= tx1; ++tx) {
                const float ix0 = max_of(x0, tx * tile_w);
                const float ix1 = min_of(x1, (tx + 1) * tile_w);
                const float iy0 = max_of(y0, ty * tile_h);
                const float iy1 = min_of(y1, (ty + 1) * tile_h);
                if (ix1 <= ix0 || iy1 <= iy0) continue;
                const float coverage =
                    ((ix1 - ix0) / tile_w) * ((iy1 - iy0) / tile_h);
                SrTileInput& tile = tiles[ty * grid_w + tx];
                tile.visibility =
                    max_of(tile.visibility, clamp01(coverage * alpha));
                tile.detail =
                    max_of(tile.detail, clamp01(detail * coverage));
                tile.motion =
                    max_of(tile.motion, clamp01(motion * coverage));
            }
        }
    }
    return SrDrawError::none;
}

}  // namespace pne::gcn8
