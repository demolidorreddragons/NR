#ifndef PNE_GCN8_FRAMEBUFFER_ADAPTER_H
#define PNE_GCN8_FRAMEBUFFER_ADAPTER_H

#include <cstddef>
#include <cstdint>

#include "adaptive_sr_scheduler.h"

namespace pne::gcn8 {

// Host-side contract for the Fase 3 framebuffer adapter + temporal
// reconstruction layer (docs/ADAPTIVE_SUPER_RESOLUTION.md).
//
// This is deliberately NOT a framebuffer ABI: no GPU address, pixel
// layout, tiling mode or GNM descriptor crosses this seam. A future
// per-title adapter (readback/fence/coherency qualified, see
// plugin_runtime_contract.h) describes the frame it obtained in
// these caller-normalized terms and supplies per-tile scores and
// content hashes; this contract decides tile actions, temporal
// cache validity, deadline safety and fallback. Every invalid or
// unproven input fails closed to a plain flip: quality degrades,
// the game's frame never stalls and never shows stale enhancement.

// Caller-described frame geometry. bytes_per_pixel/stride describe
// the adapter's own staging copy, not a claimed console layout.
struct FbFrameDesc {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t tile_width = 0;
    std::uint32_t tile_height = 0;
    std::uint32_t bytes_per_pixel = 0;
    std::uint64_t stride_bytes = 0;
    std::uint32_t display_buffer_index = 0;
    // Checkerboard phase: 0 or 1 when the title alternates, else
    // kFbPhaseUnknown. Unknown phase never earns temporal reuse.
    std::uint32_t checkerboard_phase = 0xffffffffu;
    std::uint64_t frame_index = 0;
    std::uint64_t timestamp_us = 0;
};

inline constexpr std::uint32_t kFbPhaseUnknown = 0xffffffffu;

enum class FbAdapterError {
    none,
    null_input,
    null_output,
    bad_geometry,     // zero/overflowing dims, tile, bpp or stride
    too_many_tiles,   // grid exceeds kMaxSrTiles
    bad_deadline,     // zero/past deadline or zero cost calibration
    bad_scores,       // NaN score or hash/score count mismatch
};

// Grid dimensions for a valid desc (edge tiles are partial).
// Returns false (and zeroes outputs) on any invalid geometry.
bool fb_tile_grid(const FbFrameDesc& desc, std::uint32_t* grid_w,
                  std::uint32_t* grid_h) noexcept;

// One temporal-cache slot, caller-owned storage (no allocation in
// the frame path). Keyed by tile position implicitly (slot index)
// plus content hash, scale and checkerboard phase.
struct FbTemporalCacheEntry {
    std::uint64_t content_hash = 0;
    std::uint64_t frame_index = 0;  // frame that produced the tile
    SrScale scale = SrScale::fallback;
    std::uint32_t checkerboard_phase = kFbPhaseUnknown;
    bool valid = false;
};

// Invalidate every entry (scene cut, resolution/format/policy
// change). Returns how many entries were actually dropped.
std::size_t fb_temporal_cache_flush(FbTemporalCacheEntry* cache,
                                    std::size_t count) noexcept;

enum class FbTileAction : std::uint8_t {
    plain,       // unenhanced input tile (fallback / plain flip)
    from_cache,  // temporal reuse, zero budget
    neural,      // run SR at `scale` this frame
};

struct FbTilePlan {
    FbTileAction action = FbTileAction::plain;
    SrScale scale = SrScale::fallback;
};

enum class FbFrameKind : std::uint8_t {
    plain_flip,  // present input untouched; zero neural work
    composite,   // per-tile plan applies before the flip
};

struct FbAdapterConfig {
    SrScheduleConfig schedule;  // budget is an upper bound; the
                                // deadline may shrink it further
    // Calibrated cost of one scheduler budget unit, microseconds.
    // Zero means uncalibrated: fail closed, never guess pacing.
    std::uint32_t cost_per_budget_unit_us = 0;
    // Safety margin kept before the flip deadline.
    std::uint32_t deadline_reserve_us = 0;
    // Temporal entries older than this many frames are stale.
    std::uint64_t max_cache_age_frames = 8;
    // Frame-time p95 target for the stability gate (metrics).
    std::uint32_t target_frame_time_us = 16667;
};

struct FbFrameInput {
    FbFrameDesc desc;
    const SrTileInput* tiles = nullptr;      // grid_w*grid_h scores
    const std::uint64_t* content_hashes = nullptr;  // same count
    std::size_t tile_count = 0;
    float prediction_confidence = 0.0f;
    bool scene_cut = false;
    // True when `tiles` are the actual frame's scores (post-
    // reconciliation), false when they are only a prediction.
    // A scene cut with predicted-only scores fails closed; with
    // actual scores it may enhance, but with a flushed cache.
    bool scores_are_actual = false;
    std::uint64_t now_us = 0;
    std::uint64_t flip_deadline_us = 0;
};

struct FbFrameStats {
    std::uint32_t grid_w = 0;
    std::uint32_t grid_h = 0;
    std::uint32_t neural_tiles = 0;
    std::uint32_t cache_tiles = 0;
    std::uint32_t plain_tiles = 0;
    std::uint32_t cache_invalidated = 0;
    std::uint32_t budget_spent = 0;
    std::uint32_t budget_allowed = 0;  // after deadline shrink
    std::uint64_t estimated_finish_us = 0;
    bool deadline_met = false;
};

struct FbFrameVerdict {
    FbFrameKind kind = FbFrameKind::plain_flip;
    FbAdapterError error = FbAdapterError::none;
    FbFrameStats stats;
};

// Plan one frame. `cache` is caller storage of tile_count entries
// and is updated in place: hits stay, neural tiles are recorded
// for the next frame, scene cut / geometry change flushes first.
// Geometry identity is tracked through `cache_desc` (the desc the
// cache was built for; pass a zero desc initially): any width,
// height, tile size, bpp or stride change flushes the cache.
// Fail-closed: on any error or missed deadline the verdict is
// plain_flip, every output tile is plain, and no cache entry is
// credited (a flush already performed stays flushed).
FbFrameVerdict plan_framebuffer_frame(const FbFrameInput& input,
                                      const FbAdapterConfig& config,
                                      FbTemporalCacheEntry* cache,
                                      FbFrameDesc* cache_desc,
                                      FbTilePlan* output,
                                      std::size_t output_capacity) noexcept;

// --- Performance / stability metrics contract ---
// Fixed-size, allocation-free accumulator. Frame times go into
// coarse buckets; p95 is reported as the bucket ceiling (honest
// approximation, labelled as such), never as a precise percentile.
struct FbMetrics {
    std::uint64_t frames = 0;
    std::uint64_t plain_flips = 0;
    std::uint64_t composite_frames = 0;
    std::uint64_t neural_tiles = 0;
    std::uint64_t cache_tiles = 0;
    std::uint64_t plain_tiles = 0;
    std::uint64_t cache_invalidations = 0;
    std::uint64_t deadline_misses = 0;  // observed finish > deadline
    std::uint64_t error_frames = 0;
    std::uint32_t consecutive_plain_flips = 0;
    std::uint32_t max_consecutive_plain_flips = 0;
    double prediction_error_sum = 0.0;
    std::uint64_t prediction_error_samples = 0;
    // Buckets (us): <=8k, <=11k, <=16.667k, <=22k, <=33.4k, above.
    std::uint64_t frame_time_buckets[6] = {};
};

struct FbMetricsSummary {
    double plain_flip_rate = 0.0;
    double cache_hit_rate = 0.0;  // cache tiles / all tiles
    double mean_prediction_error = 0.0;
    std::uint32_t frame_time_p95_bucket_ceiling_us = 0;
    // Stability gate: p95 bucket above target, or any deadline
    // miss in the window, recommends disabling enhancement
    // (plain flip) until pacing recovers. Caller owns the policy.
    bool recommend_plain_flip = false;
};

// Record one planned frame plus its observed outcome. frame_time_us
// is the title's measured frame duration; finish_us/deadline_us are
// the observed SR completion vs flip deadline (0 = not observed).
void fb_metrics_record(FbMetrics* metrics, const FbFrameVerdict& verdict,
                       std::uint32_t frame_time_us,
                       std::uint64_t finish_us, std::uint64_t deadline_us,
                       float prediction_error) noexcept;

FbMetricsSummary fb_metrics_summarize(const FbMetrics& metrics,
                                      std::uint32_t target_frame_time_us) noexcept;

}  // namespace pne::gcn8

#endif
