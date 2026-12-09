#include "flip_pacing_calibration.h"

namespace pne::gcn8 {
namespace {

// Insertion sort: no <algorithm> (OpenOrbis libc++ chain), and
// sample counts here are small and bounded.
void sort_u32(std::uint32_t* values, std::size_t count) noexcept {
    for (std::size_t i = 1; i < count; ++i) {
        const std::uint32_t v = values[i];
        std::size_t j = i;
        while (j > 0 && values[j - 1] > v) {
            values[j] = values[j - 1];
            --j;
        }
        values[j] = v;
    }
}

constexpr std::uint64_t kMaxIntervalUs = 1000000;  // >= 1 s: stall
constexpr std::size_t kMaxTrackedBuffers = 16;
constexpr std::uint64_t kMilliUsPerUs = 1000;
constexpr std::uint64_t kMaxCalibrationSpread = 4;  // worst > 4x best

std::uint32_t nearest_rank(const std::uint32_t* sorted, std::size_t count,
                           std::uint32_t percent) noexcept {
    std::size_t rank = (count * percent + 99) / 100;  // ceil
    if (rank == 0) rank = 1;
    if (rank > count) rank = count;
    return sorted[rank - 1];
}

}  // namespace

PacingError analyze_flip_pacing(const FlipSample* samples,
                                std::size_t count,
                                FlipPacing* out) noexcept {
    if (!samples || !out) return PacingError::null_input;
    if (count < kMinPacingFlips) return PacingError::too_few_samples;
    if (count > kMaxPacingFlips) return PacingError::too_many_samples;
    std::uint32_t intervals[kMaxPacingFlips - 1];
    FlipPacing result{};
    std::uint32_t seen_buffers[kMaxTrackedBuffers];
    std::size_t seen_count = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (i > 0) {
            if (samples[i].timestamp_us <= samples[i - 1].timestamp_us)
                return PacingError::non_monotonic;
            const std::uint64_t delta =
                samples[i].timestamp_us - samples[i - 1].timestamp_us;
            if (delta >= kMaxIntervalUs) return PacingError::bad_interval;
            intervals[i - 1] = static_cast<std::uint32_t>(delta);
            if (samples[i].display_buffer_index ==
                samples[i - 1].display_buffer_index)
                result.repeated_buffer_seen = true;
        }
        bool known = false;
        for (std::size_t s = 0; s < seen_count && !known; ++s)
            known = seen_buffers[s] == samples[i].display_buffer_index;
        if (!known && seen_count < kMaxTrackedBuffers)
            seen_buffers[seen_count++] = samples[i].display_buffer_index;
    }
    const std::size_t interval_count = count - 1;
    sort_u32(intervals, interval_count);
    result.sample_count = static_cast<std::uint32_t>(interval_count);
    result.frame_time_p50_us = nearest_rank(intervals, interval_count, 50);
    result.frame_time_p95_us = nearest_rank(intervals, interval_count, 95);
    result.frame_time_max_us = intervals[interval_count - 1];
    result.distinct_buffers = static_cast<std::uint32_t>(seen_count);
    *out = result;
    return PacingError::none;
}

CalibrationError calibrate_cost(const CalibrationSample* samples,
                                std::size_t count,
                                CostCalibration* out) noexcept {
    if (!samples || !out) return CalibrationError::null_input;
    if (count < kMinCalibrationSamples)
        return CalibrationError::too_few_samples;
    if (count > kMaxCalibrationSamples)
        return CalibrationError::too_many_samples;
    // Per-unit cost in milli-us to keep integer precision.
    std::uint64_t worst = 0;
    std::uint64_t best = ~std::uint64_t{0};
    for (std::size_t i = 0; i < count; ++i) {
        if (!samples[i].budget_units || !samples[i].elapsed_us)
            return CalibrationError::bad_sample;
        const std::uint64_t per_unit =
            (static_cast<std::uint64_t>(samples[i].elapsed_us) *
                 kMilliUsPerUs +
             samples[i].budget_units - 1) /
            samples[i].budget_units;
        if (per_unit > worst) worst = per_unit;
        if (per_unit < best) best = per_unit;
    }
    if (worst > best * kMaxCalibrationSpread)
        return CalibrationError::noisy_samples;
    CostCalibration result{};
    result.qualified = true;
    result.cost_per_budget_unit_us = static_cast<std::uint32_t>(
        (worst + kMilliUsPerUs - 1) / kMilliUsPerUs);
    if (!result.cost_per_budget_unit_us)
        result.cost_per_budget_unit_us = 1;
    result.sample_count = static_cast<std::uint32_t>(count);
    *out = result;
    return CalibrationError::none;
}

std::uint32_t budget_units_for_frame(const CostCalibration& calibration,
                                     std::uint32_t frame_time_p95_us,
                                     std::uint32_t reserve_us) noexcept {
    if (!calibration.qualified || !calibration.cost_per_budget_unit_us)
        return 0;
    if (reserve_us >= frame_time_p95_us) return 0;
    return (frame_time_p95_us - reserve_us) /
           calibration.cost_per_budget_unit_us;
}

const char* pacing_error_string(PacingError error) noexcept {
    switch (error) {
        case PacingError::none: return "none";
        case PacingError::null_input: return "null_input";
        case PacingError::too_few_samples: return "too_few_samples";
        case PacingError::too_many_samples: return "too_many_samples";
        case PacingError::non_monotonic: return "non_monotonic";
        case PacingError::bad_interval: return "bad_interval";
    }
    return "unknown";
}

const char* calibration_error_string(CalibrationError error) noexcept {
    switch (error) {
        case CalibrationError::none: return "none";
        case CalibrationError::null_input: return "null_input";
        case CalibrationError::too_few_samples: return "too_few_samples";
        case CalibrationError::too_many_samples:
            return "too_many_samples";
        case CalibrationError::bad_sample: return "bad_sample";
        case CalibrationError::noisy_samples: return "noisy_samples";
    }
    return "unknown";
}

}  // namespace pne::gcn8
