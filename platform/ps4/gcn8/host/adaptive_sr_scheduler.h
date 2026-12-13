#ifndef PNE_GCN8_ADAPTIVE_SR_SCHEDULER_H
#define PNE_GCN8_ADAPTIVE_SR_SCHEDULER_H

#include <cstddef>
#include <cstdint>

namespace pne::gcn8 {

// Host-side contract for adaptive super-resolution tile scheduling.
// Inspired by the idea in Sony patent publication US 2026/0388001 A1
// (enhance only visible / soon-visible regions, chain scale models,
// pick a model per scene and processing budget), adapted to what is
// actually reachable on PS4 from a framebuffer-level plugin: tiles of
// the captured frame, not game assets. This header decides *which*
// tiles get neural enhancement and at which scale; it does not run
// any shader and does not create GPU descriptors.

enum class SrScale : std::uint8_t {
    fallback,  // no neural pass; bilinear/temporal reuse of input tile
    x1,  // neural pass at native scale (1x relevance)
    x2,
    x4,
    x8,   // chained 4x then 2x
    x16,  // chained 4x then 4x
};

// Relative cost of one tile at each scale, in abstract budget units.
// Chained scales cost the sum of their passes; the second pass runs on
// the enlarged tile, so it is not free. Calibrate against measured
// GCN8 stage timings before using these numbers for frame pacing.
inline constexpr std::uint32_t sr_scale_cost(SrScale scale) noexcept {
    switch (scale) {
        case SrScale::fallback: return 0;
        case SrScale::x1: return 1;
        case SrScale::x2: return 1;
        case SrScale::x4: return 4;
        case SrScale::x8: return 4 + 4 * 1;    // 4x pass + 2x on 4x area
        case SrScale::x16: return 4 + 4 * 4;   // 4x pass + 4x on 4x area
    }
    return 0;
}

struct SrTileInput {
    // All scores are caller-normalized to [0, 1]; values outside are
    // clamped. visibility: fraction of the tile on screen / predicted
    // to enter the frustum next frames. motion: camera/object motion
    // magnitude (high motion hides detail but breaks temporal cache).
    // detail: high-frequency energy that SR can actually recover.
    float visibility = 0.0f;
    float motion = 0.0f;
    float detail = 0.0f;
    // True when the temporal cache holds a valid enhanced tile whose
    // content hash still matches; such tiles are reused for free.
    bool cache_valid = false;
};

struct SrTileDecision {
    SrScale scale = SrScale::fallback;
    bool from_cache = false;
};

struct SrScheduleConfig {
    // Total budget units available this frame, derived by the caller
    // from the title's measured frame headroom on the PS4 Pro: spend
    // the headroom on maximum quality/coverage, and no more, so the
    // game's frame rate is preserved. There is no artificial low
    // CPU/RAM ceiling; unselected tiles fall back instead of
    // stalling the frame.
    std::uint32_t budget = 0;
    // Highest scale the caller allows this frame (scene/headroom
    // policy; x16 wherever the frame budget genuinely affords it).
    SrScale max_scale = SrScale::x4;
    // Tiles with importance below this are never enhanced.
    float min_importance = 0.05f;
};

enum class SrScheduleError {
    none,
    null_tiles,
    null_output,
    too_many_tiles,
};

inline constexpr std::size_t kMaxSrTiles = 4096;

// No fixed low CPU/RAM/GPU-memory caps: resource sizing follows the
// real PS4 Pro hardware, the memory the title leaves available, and
// the measured per-frame headroom (see
// docs/ADAPTIVE_SUPER_RESOLUTION.md). Full-frame buffers, a larger
// temporal cache, resident weights, and full command-buffer parsing
// are all in scope when they buy quality. The only hard limits are
// stability (fail closed to a plain flip on any error) and the
// frame budget above, which protects the game's frame rate.

// Importance in [0, 1]: visible, detailed, low-motion tiles benefit
// most. Exposed for host tests and telemetry.
float sr_tile_importance(const SrTileInput& tile) noexcept;

// Greedy deterministic schedule: cache-valid tiles are reused first
// (free), then remaining tiles are enhanced in descending importance
// order, each at the highest allowed scale that still fits the
// remaining budget (downgrading scale before skipping a tile).
// Ties break toward the lower tile index, so results are stable.
SrScheduleError schedule_adaptive_sr_tiles(const SrTileInput* tiles,
                                           std::size_t tile_count,
                                           const SrScheduleConfig& config,
                                           SrTileDecision* output,
                                           std::uint32_t* spent_out) noexcept;

}  // namespace pne::gcn8

#endif
