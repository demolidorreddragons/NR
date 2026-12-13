#include "adaptive_sr_scheduler.h"

namespace pne::gcn8 {
namespace {

float clamp01(float v) noexcept {
    if (!(v > 0.0f)) return 0.0f;  // also rejects NaN
    return v > 1.0f ? 1.0f : v;
}

// Importance weights (see sr_tile_importance).
constexpr float kBaseVisibilityWeight = 0.35f;
constexpr float kDetailWeight = 0.65f;
constexpr float kMotionDiscount = 0.6f;

// Scales from highest to lowest, for downgrade-before-skip selection.
constexpr SrScale kScalesDescending[] = {SrScale::x16, SrScale::x8,
                                         SrScale::x4, SrScale::x2, SrScale::x1};

}  // namespace

float sr_tile_importance(const SrTileInput& tile) noexcept {
    const float visibility = clamp01(tile.visibility);
    const float detail = clamp01(tile.detail);
    const float motion = clamp01(tile.motion);
    // Visible detail is what SR can recover; motion both hides detail
    // and invalidates temporal reuse, so it discounts importance.
    return clamp01(visibility *
                   (kBaseVisibilityWeight + kDetailWeight * detail) *
                   (1.0f - kMotionDiscount * motion));
}

SrScheduleError schedule_adaptive_sr_tiles(const SrTileInput* tiles,
                                           std::size_t tile_count,
                                           const SrScheduleConfig& config,
                                           SrTileDecision* output,
                                           std::uint32_t* spent_out) noexcept {
    if (tile_count > 0 && tiles == nullptr) return SrScheduleError::null_tiles;
    if (tile_count > 0 && output == nullptr) return SrScheduleError::null_output;
    if (tile_count > kMaxSrTiles) return SrScheduleError::too_many_tiles;

    for (std::size_t i = 0; i < tile_count; ++i) output[i] = SrTileDecision{};
    if (spent_out != nullptr) *spent_out = 0;
    if (tile_count == 0) return SrScheduleError::none;

    // Temporal cache reuse is free and always taken when valid.
    // Importance is computed once per uncached tile and reused by
    // the sort and the budget pass (it is a pure function of the
    // tile, so caching cannot change the result).
    std::size_t order[kMaxSrTiles];
    float importance[kMaxSrTiles];
    std::size_t order_count = 0;
    for (std::size_t i = 0; i < tile_count; ++i) {
        if (tiles[i].cache_valid) {
            output[i].from_cache = true;
            output[i].scale = config.max_scale;
        } else {
            importance[i] = sr_tile_importance(tiles[i]);
            order[order_count++] = i;
        }
    }
    // Deterministic order: descending importance, ties by index.
    // Insertion sort (small fixed N): descending importance, ties
    // by index. Avoids <algorithm>, whose libc++ chain needs
    // nanosleep, absent from the OpenOrbis headers.
    auto comes_first = [&](std::size_t a, std::size_t b) {
        if (importance[a] != importance[b])
            return importance[a] > importance[b];
        return a < b;
    };
    for (std::size_t i = 1; i < order_count; ++i) {
        const std::size_t key = order[i];
        std::size_t j = i;
        while (j > 0 && comes_first(key, order[j - 1])) {
            order[j] = order[j - 1];
            --j;
        }
        order[j] = key;
    }

    std::uint32_t remaining = config.budget;
    std::uint32_t spent = 0;
    for (std::size_t k = 0; k < order_count; ++k) {
        const std::size_t i = order[k];
        if (importance[i] < config.min_importance) continue;
        for (SrScale scale : kScalesDescending) {
            if (static_cast<std::uint8_t>(scale) >
                static_cast<std::uint8_t>(config.max_scale)) {
                continue;
            }
            const std::uint32_t cost = sr_scale_cost(scale);
            if (cost <= remaining) {
                output[i].scale = scale;
                remaining -= cost;
                spent += cost;
                break;
            }
        }
        // No scale fit: tile stays fallback; never exceed the budget.
    }

    if (spent_out != nullptr) *spent_out = spent;
    return SrScheduleError::none;
}

}  // namespace pne::gcn8
