#include "adaptive_sr_prediction.h"

#include <cmath>  // sqrt/lround only; no <algorithm> (OpenOrbis)

namespace pne::gcn8 {
namespace {

float clamp01(float v) noexcept {
    if (!(v > 0.0f)) return 0.0f;  // also rejects NaN
    return v > 1.0f ? 1.0f : v;
}

float finite_or(float v, float fallback) noexcept {
    // NaN fails v == v; infinities fail v - v == 0.
    return v == v && v - v == 0.0f ? v : fallback;
}

float max_of(float a, float b) noexcept { return a < b ? b : a; }

long clamp_long(long v, long lo, long hi) noexcept {
    return v < lo ? lo : (hi < v ? hi : v);
}

// Heuristic constants: velocity-only confidence, how fast violent
// acceleration erodes it, the speed (tiles/frame) scored as full
// motion, and the slow/confident envelope for carrying cache.
constexpr float kVelocityOnlyConfidence = 0.6f;
constexpr float kAccelerationPenalty = 0.5f;
constexpr float kFullMotionSpeedTiles = 4.0f;
constexpr float kCacheCarryMaxSpeedTiles = 0.5f;
constexpr float kCacheCarryMinConfidence = 0.75f;

}  // namespace

SrCameraMotion estimate_camera_motion(const SrFlipSample* samples,
                                      std::size_t sample_count,
                                      bool scene_cut) noexcept {
    SrCameraMotion motion;
    motion.scene_cut = scene_cut;
    if (scene_cut || samples == nullptr || sample_count < 2) return motion;

    const SrFlipSample& prev = samples[sample_count - 2];
    const SrFlipSample& last = samples[sample_count - 1];
    if (last.timestamp_us <= prev.timestamp_us) return motion;

    // Consecutive flips: velocity is the per-frame delta as-is.
    motion.velocity_x_tiles =
        finite_or(last.camera_x_tiles - prev.camera_x_tiles, 0.0f);
    motion.velocity_y_tiles =
        finite_or(last.camera_y_tiles - prev.camera_y_tiles, 0.0f);

    float confidence = kVelocityOnlyConfidence;
    if (sample_count >= 3) {
        const SrFlipSample& prev2 = samples[sample_count - 3];
        if (prev.timestamp_us > prev2.timestamp_us) {
            const float vx_prev =
                finite_or(prev.camera_x_tiles - prev2.camera_x_tiles, 0.0f);
            const float vy_prev =
                finite_or(prev.camera_y_tiles - prev2.camera_y_tiles, 0.0f);
            motion.acceleration_x_tiles =
                motion.velocity_x_tiles - vx_prev;
            motion.acceleration_y_tiles =
                motion.velocity_y_tiles - vy_prev;
            // Consistent motion predicts well; violent acceleration
            // (fast turn, teleport) predicts poorly.
            const float accel = std::sqrt(
                motion.acceleration_x_tiles * motion.acceleration_x_tiles +
                motion.acceleration_y_tiles * motion.acceleration_y_tiles);
            confidence = clamp01(1.0f - kAccelerationPenalty * accel);
        }
    }
    motion.confidence = confidence;
    return motion;
}

SrPredictionError predict_next_frame_tiles(const SrTileInput* current,
                                           std::uint32_t grid_w,
                                           std::uint32_t grid_h,
                                           const SrCameraMotion& motion,
                                           SrTileInput* predicted,
                                           SrPredictionStats* stats) noexcept {
    if (grid_w == 0 || grid_h == 0) return SrPredictionError::bad_grid;
    const std::size_t tile_count =
        static_cast<std::size_t>(grid_w) * grid_h;
    if (tile_count > kMaxSrTiles) return SrPredictionError::too_many_tiles;
    if (current == nullptr) return SrPredictionError::null_tiles;
    if (predicted == nullptr) return SrPredictionError::null_output;

    const float confidence =
        motion.scene_cut ? 0.0f : clamp01(motion.confidence);
    if (stats != nullptr) {
        stats->confidence = confidence;
        stats->entering_tiles = 0;
    }
    for (std::size_t i = 0; i < tile_count; ++i) predicted[i] = SrTileInput{};
    if (confidence <= 0.0f) return SrPredictionError::none;

    // One frame ahead, constant acceleration: displacement of the
    // camera, in tiles. Content shifts by the opposite amount, so
    // destination tile (x,y) is fed by source (x+dx, y+dy).
    const float dx = finite_or(motion.velocity_x_tiles +
                                   0.5f * motion.acceleration_x_tiles,
                               0.0f);
    const float dy = finite_or(motion.velocity_y_tiles +
                                   0.5f * motion.acceleration_y_tiles,
                               0.0f);
    const float speed = std::sqrt(dx * dx + dy * dy);
    const float motion_score = clamp01(speed / kFullMotionSpeedTiles);

    for (std::uint32_t y = 0; y < grid_h; ++y) {
        for (std::uint32_t x = 0; x < grid_w; ++x) {
            SrTileInput& out = predicted[static_cast<std::size_t>(y) * grid_w + x];
            const float sx = static_cast<float>(x) + dx;
            const float sy = static_cast<float>(y) + dy;
            const bool entering = sx < 0.0f || sy < 0.0f ||
                                  sx > static_cast<float>(grid_w - 1) ||
                                  sy > static_cast<float>(grid_h - 1);
            // Nearest source tile, clamped to the edge for entering
            // tiles (detail extrapolation from the visible edge).
            const std::uint32_t nx = static_cast<std::uint32_t>(
                clamp_long(std::lround(sx), 0L,
                           static_cast<long>(grid_w - 1)));
            const std::uint32_t ny = static_cast<std::uint32_t>(
                clamp_long(std::lround(sy), 0L,
                           static_cast<long>(grid_h - 1)));
            const SrTileInput& src =
                current[static_cast<std::size_t>(ny) * grid_w + nx];

            out.detail = clamp01(src.detail) * (entering ? confidence : 1.0f);
            out.motion = max_of(clamp01(src.motion), motion_score);
            if (entering) {
                // Soon-visible region: the whole point of predicting.
                // It has no valid cache; precompute must create it.
                out.visibility = confidence;
                out.cache_valid = false;
                if (stats != nullptr) ++stats->entering_tiles;
            } else {
                out.visibility = clamp01(src.visibility);
                // Carry cache only when content barely moved and the
                // estimate is trustworthy; otherwise force recompute.
                out.cache_valid =
                    src.cache_valid && speed < kCacheCarryMaxSpeedTiles &&
                    confidence >= kCacheCarryMinConfidence;
            }
        }
    }
    return SrPredictionError::none;
}

SrPredictionError reconcile_prediction(const SrTileInput* predicted,
                                       const SrTileInput* actual,
                                       std::size_t tile_count,
                                       float threshold,
                                       SrTileInput* corrected,
                                       SrReconcileStats* stats) noexcept {
    if (tile_count > kMaxSrTiles) return SrPredictionError::too_many_tiles;
    if (tile_count > 0 && (predicted == nullptr || actual == nullptr)) {
        return SrPredictionError::null_tiles;
    }
    if (tile_count > 0 && corrected == nullptr) {
        return SrPredictionError::null_output;
    }

    const float limit = clamp01(threshold);
    float error_sum = 0.0f;
    std::uint32_t corrected_count = 0;
    for (std::size_t i = 0; i < tile_count; ++i) {
        const float err = sr_tile_importance(actual[i]) -
                          sr_tile_importance(predicted[i]);
        error_sum += err < 0.0f ? -err : err;  // fabs, incl. NaN
        if (err > limit) {
            // Prediction undervalued this tile: schedule it from the
            // actual scores, no stale cache credit.
            corrected[i] = actual[i];
            corrected[i].cache_valid = false;
            ++corrected_count;
        } else {
            corrected[i] = predicted[i];
        }
    }
    if (stats != nullptr) {
        stats->mean_importance_error =
            tile_count > 0 ? error_sum / static_cast<float>(tile_count)
                           : 0.0f;
        stats->corrected_tiles = corrected_count;
        stats->prediction_valid = stats->mean_importance_error <= limit;
    }
    return SrPredictionError::none;
}

}  // namespace pne::gcn8
