#ifndef PNE_GCN8_ADAPTIVE_SR_PREDICTION_H
#define PNE_GCN8_ADAPTIVE_SR_PREDICTION_H

#include <cstddef>
#include <cstdint>

#include "adaptive_sr_scheduler.h"

namespace pne::gcn8 {

// Host-side contract for the core of the adaptive SR design:
// predict the next frame's regions, precompute/cache the predicted
// tiles ahead of time, apply neural rendering at the right instant
// before the flip, and correct when the prediction was wrong
// (docs/ADAPTIVE_SUPER_RESOLUTION.md).
//
// This header does not observe the console. Its inputs are the
// history a GoldHEN plugin can in principle collect (flip timing,
// draw bounds/importance per frame, camera-motion estimates derived
// from them); its outputs are predicted SrTileInput scores for the
// scheduler plus a reconciliation step against the actual frame.

// One observed flip, for camera-motion estimation from history.
// camera_*_tiles is the caller's cumulative camera position estimate
// in tile units (from draw-bounds drift / frame-diff registration);
// only deltas between samples are used.
struct SrFlipSample {
    std::uint64_t timestamp_us = 0;
    float camera_x_tiles = 0.0f;
    float camera_y_tiles = 0.0f;
};

// Camera motion in tile units per frame. Sign convention: positive
// velocity_x means the camera moves right, so scene content shifts
// left on screen and new content enters at the right edge.
struct SrCameraMotion {
    float velocity_x_tiles = 0.0f;
    float velocity_y_tiles = 0.0f;
    float acceleration_x_tiles = 0.0f;
    float acceleration_y_tiles = 0.0f;
    // [0,1]: how much the history supports this estimate. 0 means
    // "no usable prediction" (scene cut, broken timing, no history).
    float confidence = 0.0f;
    bool scene_cut = false;
};

// Estimate camera motion from the last flip samples (oldest first).
// Needs at least 2 samples for velocity, 3 for acceleration.
// Non-increasing timestamps or a scene cut yield confidence 0:
// prediction must fail closed, never guess.
SrCameraMotion estimate_camera_motion(const SrFlipSample* samples,
                                      std::size_t sample_count,
                                      bool scene_cut) noexcept;

enum class SrPredictionError {
    none,
    null_tiles,
    null_output,
    bad_grid,
    too_many_tiles,
};

struct SrPredictionStats {
    float confidence = 0.0f;
    std::uint32_t entering_tiles = 0;  // predicted newly-visible tiles
};

// Predict next frame's tile scores from the current frame's scores
// and camera motion (constant-acceleration extrapolation, one frame
// ahead). In-frame content is resampled from where it will have
// moved to; the entering edge strip gets predicted visibility with
// edge-extrapolated detail and cache_valid=false (new content has
// no valid cache). Cache validity is only carried over for slow,
// confident motion. On scene cut / zero confidence the output is
// all-zero scores: no precompute is scheduled from a guess.
SrPredictionError predict_next_frame_tiles(const SrTileInput* current,
                                           std::uint32_t grid_w,
                                           std::uint32_t grid_h,
                                           const SrCameraMotion& motion,
                                           SrTileInput* predicted,
                                           SrPredictionStats* stats) noexcept;

struct SrReconcileStats {
    // Mean |importance(actual) - importance(predicted)| over tiles.
    float mean_importance_error = 0.0f;
    std::uint32_t corrected_tiles = 0;
    // False when the prediction missed badly enough that precomputed
    // work should be distrusted wholesale (scene cut / fast turn).
    bool prediction_valid = false;
};

// Correction step, run when the actual frame is known: tiles whose
// actual importance exceeds the prediction by more than `threshold`
// are replaced by the actual scores with cache_valid=false, so the
// scheduler spends the remaining frame budget on them first-class;
// correctly predicted tiles keep the predicted scores (and their
// precomputed cache). This is what makes a wrong prediction cost
// quality gracefully instead of showing stale/wrong enhancement.
SrPredictionError reconcile_prediction(const SrTileInput* predicted,
                                       const SrTileInput* actual,
                                       std::size_t tile_count,
                                       float threshold,
                                       SrTileInput* corrected,
                                       SrReconcileStats* stats) noexcept;

}  // namespace pne::gcn8

#endif
