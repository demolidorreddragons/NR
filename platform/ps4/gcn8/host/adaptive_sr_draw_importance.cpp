#include "adaptive_sr_draw_importance.h"

#include <algorithm>
#include <cmath>

namespace pne::gcn8 {
namespace {

float clamp01(float v) noexcept {
    if (!(v > 0.0f)) return 0.0f;  // also rejects NaN
    return v > 1.0f ? 1.0f : v;
}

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
            const float screen_span = std::max(x1 - x0, y1 - y0);
            const float density =
                static_cast<float>(draw.texture_max_dim) /
                (screen_span * 1024.0f);
            detail = clamp01(density);
            if (draw.transparent) detail *= 0.5f;
        }
        const float motion = clamp01(draw.motion);
        const float alpha = draw.transparent ? 0.5f : 1.0f;

        const std::uint32_t tx0 =
            std::min(grid_w - 1, static_cast<std::uint32_t>(x0 / tile_w));
        const std::uint32_t ty0 =
            std::min(grid_h - 1, static_cast<std::uint32_t>(y0 / tile_h));
        const std::uint32_t tx1 =
            std::min(grid_w - 1,
                     static_cast<std::uint32_t>(
                         std::nextafter(x1, 0.0f) / tile_w));
        const std::uint32_t ty1 =
            std::min(grid_h - 1,
                     static_cast<std::uint32_t>(
                         std::nextafter(y1, 0.0f) / tile_h));

        for (std::uint32_t ty = ty0; ty <= ty1; ++ty) {
            for (std::uint32_t tx = tx0; tx <= tx1; ++tx) {
                const float ix0 = std::max(x0, tx * tile_w);
                const float ix1 = std::min(x1, (tx + 1) * tile_w);
                const float iy0 = std::max(y0, ty * tile_h);
                const float iy1 = std::min(y1, (ty + 1) * tile_h);
                if (ix1 <= ix0 || iy1 <= iy0) continue;
                const float coverage =
                    ((ix1 - ix0) / tile_w) * ((iy1 - iy0) / tile_h);
                SrTileInput& tile = tiles[ty * grid_w + tx];
                tile.visibility =
                    std::max(tile.visibility, clamp01(coverage * alpha));
                tile.detail =
                    std::max(tile.detail, clamp01(detail * coverage));
                tile.motion =
                    std::max(tile.motion, clamp01(motion * coverage));
            }
        }
    }
    return SrDrawError::none;
}

}  // namespace pne::gcn8
