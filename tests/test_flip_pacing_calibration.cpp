#include <cassert>
#include <cstdint>
#include <vector>
#include "flip_pacing_calibration.h"

using namespace pne::gcn8;

int main() {
    // 240 flips at a steady 16667 us, 3 rotating buffers.
    std::vector<FlipSample> flips(240);
    for (std::size_t i = 0; i < flips.size(); ++i) {
        flips[i].timestamp_us = 1000000 + i * 16667;
        flips[i].display_buffer_index = static_cast<std::uint32_t>(i % 3);
    }
    FlipPacing pacing{};
    assert(analyze_flip_pacing(flips.data(), flips.size(), &pacing) ==
           PacingError::none);
    assert(pacing.sample_count == 239);
    assert(pacing.frame_time_p50_us == 16667);
    assert(pacing.frame_time_p95_us == 16667);
    assert(pacing.frame_time_max_us == 16667);
    assert(pacing.distinct_buffers == 3);
    assert(!pacing.repeated_buffer_seen);

    // One 33 ms hitch lands in max, not p50.
    for (std::size_t i = 120; i < flips.size(); ++i)
        flips[i].timestamp_us += 16667;
    flips[50].display_buffer_index = flips[49].display_buffer_index;
    assert(analyze_flip_pacing(flips.data(), flips.size(), &pacing) ==
           PacingError::none);
    assert(pacing.frame_time_p50_us == 16667);
    assert(pacing.frame_time_max_us == 33334);
    assert(pacing.repeated_buffer_seen);

    // Fail-closed pacing inputs.
    assert(analyze_flip_pacing(flips.data(), 60, &pacing) ==
           PacingError::too_few_samples);
    assert(analyze_flip_pacing(nullptr, 240, &pacing) ==
           PacingError::null_input);
    auto bad = flips;
    bad[10].timestamp_us = bad[9].timestamp_us;
    assert(analyze_flip_pacing(bad.data(), bad.size(), &pacing) ==
           PacingError::non_monotonic);
    bad = flips;
    for (std::size_t i = 100; i < bad.size(); ++i)
        bad[i].timestamp_us += 2000000;
    assert(analyze_flip_pacing(bad.data(), bad.size(), &pacing) ==
           PacingError::bad_interval);

    // Calibration: 8 samples at ~2 us/unit qualify conservatively.
    std::vector<CalibrationSample> samples(8, {100, 200});
    samples[3] = {100, 210};
    CostCalibration calibration{};
    assert(calibrate_cost(samples.data(), samples.size(), &calibration) ==
           CalibrationError::none);
    assert(calibration.qualified);
    assert(calibration.cost_per_budget_unit_us == 3);  // ceil(2.1)
    assert(budget_units_for_frame(calibration, 16667, 1667) ==
           15000 / 3);
    assert(budget_units_for_frame(calibration, 16667, 16667) == 0);

    // Unqualified calibration keeps zero cost / zero budget.
    CostCalibration unqualified{};
    assert(budget_units_for_frame(unqualified, 16667, 0) == 0);
    assert(calibrate_cost(samples.data(), 4, &calibration) ==
           CalibrationError::too_few_samples);
    samples[0] = {0, 200};
    assert(calibrate_cost(samples.data(), samples.size(), &calibration) ==
           CalibrationError::bad_sample);
    samples.assign(8, {100, 200});
    samples[0] = {100, 2000};  // 10x spread
    assert(calibrate_cost(samples.data(), samples.size(), &calibration) ==
           CalibrationError::noisy_samples);
    return 0;
}
