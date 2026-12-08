#pragma once
#include <cstddef>
#include <cstdint>

namespace pne::gcn8 {

// Stage 8/9 host analysis over data the observe-only hook
// already evidences: flip timestamps + display buffer index
// (plugin/main.c hook metadata) and, later, timed dispatch
// samples from the device. No framebuffer layout, GPU address or
// tiling is assumed or produced. Everything fail-closed:
// insufficient or inconsistent samples qualify nothing, and an
// unqualified calibration keeps cost at zero (plain flip, per
// framebuffer_adapter.h / nr_runtime_bridge.h).

inline constexpr std::size_t kMinPacingFlips = 120;
inline constexpr std::size_t kMaxPacingFlips = 4096;
inline constexpr std::size_t kMinCalibrationSamples = 8;
inline constexpr std::size_t kMaxCalibrationSamples = 256;

struct FlipSample {
    std::uint64_t timestamp_us = 0;      // monotonic, hook clock
    std::uint32_t display_buffer_index = 0;
};

enum class PacingError {
    none,
    null_input,
    too_few_samples,
    too_many_samples,
    non_monotonic,
    bad_interval,  // zero or >= 1 s between flips (stall/menu)
};

struct FlipPacing {
    std::uint32_t sample_count = 0;      // intervals measured
    std::uint32_t frame_time_p50_us = 0;
    std::uint32_t frame_time_p95_us = 0;
    std::uint32_t frame_time_max_us = 0;
    std::uint32_t distinct_buffers = 0;  // rotation width seen
    // Same buffer presented twice in a row: rotation anomaly the
    // adapter must explain on device before temporal credit.
    bool repeated_buffer_seen = false;
};

// Percentiles over inter-flip intervals (nearest-rank). Feeds
// TitleProfileObservation pacing fields; gameplay coverage and
// device source remain observer attestations, not derived here.
PacingError analyze_flip_pacing(const FlipSample* samples,
                                std::size_t count,
                                FlipPacing* out) noexcept;

struct CalibrationSample {
    std::uint32_t budget_units = 0;  // scheduler units dispatched
    std::uint32_t elapsed_us = 0;    // fence-measured on device
};

enum class CalibrationError {
    none,
    null_input,
    too_few_samples,
    too_many_samples,
    bad_sample,     // zero units or zero elapsed
    noisy_samples,  // per-unit spread > 4x: not a calibration
};

struct CostCalibration {
    bool qualified = false;
    // Conservative ceil of the worst per-unit sample; zero while
    // unqualified so existing gates keep plain flip.
    std::uint32_t cost_per_budget_unit_us = 0;
    std::uint32_t sample_count = 0;
};

CalibrationError calibrate_cost(const CalibrationSample* samples,
                                std::size_t count,
                                CostCalibration* out) noexcept;

// Scheduler units that fit a frame: (p95 - reserve) / cost.
// Zero when uncalibrated or the reserve eats the whole frame.
std::uint32_t budget_units_for_frame(const CostCalibration& calibration,
                                     std::uint32_t frame_time_p95_us,
                                     std::uint32_t reserve_us) noexcept;

const char* pacing_error_string(PacingError error) noexcept;
const char* calibration_error_string(CalibrationError error) noexcept;

}  // namespace pne::gcn8
