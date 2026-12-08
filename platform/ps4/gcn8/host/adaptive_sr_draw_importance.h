#ifndef PNE_GCN8_ADAPTIVE_SR_DRAW_IMPORTANCE_H
#define PNE_GCN8_ADAPTIVE_SR_DRAW_IMPORTANCE_H

#include <cstddef>
#include <cstdint>

#include "adaptive_sr_scheduler.h"

namespace pne::gcn8 {

// Host-side contract: turn per-draw metadata (the kind a GoldHEN
// plugin could in principle observe by parsing GNM command buffers:
// screen-space bounds, texture size, HUD/transparent flags) into
// per-tile SrTileInput scores for the adaptive SR scheduler.
//
// This does NOT parse real command buffers and does not claim the
// plugin can extract these fields today; it pins the heuristic and
// its failure modes so a future parser has a tested target. Draw
// bounds are normalized screen coordinates in [0,1]; values outside
// are clamped, inverted/empty rects are ignored.

struct SrDrawSample {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
    // Largest texture dimension bound for this draw, in texels.
    // 0 = unknown/untextured. Detail proxy: a big texture squeezed
    // into a small screen rect has recoverable detail; a small
    // texture stretched over the screen does not.
    std::uint32_t texture_max_dim = 0;
    // Caller-normalized [0,1] motion estimate for this draw
    // (e.g. from bounds delta vs previous frame). 0 = still.
    float motion = 0.0f;
    // HUD/UI draws are already rendered at native resolution;
    // enhancing them wastes budget and can blur text.
    bool hud = false;
    // Transparent draws blend over other content; their detail is
    // partially hidden, so they contribute less importance.
    bool transparent = false;
};

enum class SrDrawError {
    none,
    null_draws,
    null_tiles,
    bad_grid,
    too_many_tiles,
};

// Accumulate draw samples into a grid_w x grid_h tile array
// (row-major, grid_w*grid_h entries, caller-zeroed or reused:
// visibility/detail take the max contribution, motion takes the
// coverage-weighted max). Existing cache_valid flags are preserved.
SrDrawError accumulate_draw_importance(const SrDrawSample* draws,
                                       std::size_t draw_count,
                                       std::uint32_t grid_w,
                                       std::uint32_t grid_h,
                                       SrTileInput* tiles) noexcept;

}  // namespace pne::gcn8

#endif
