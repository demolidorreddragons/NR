#include "frame_generator.h"

namespace pne::gcn8 {
namespace {

bool finite_float(float v) noexcept {
    // NaN/inf rejection without <cmath> (OpenOrbis libc++).
    return v == v && v - v == 0.0f;
}

float finite_or_zero(float v) noexcept {
    return finite_float(v) ? v : 0.0f;
}

// Newton sqrt for the acceleration magnitude; avoids <cmath>
// so this TU stays linkable into the PRX (OpenOrbis libc++
// breaks on <cmath>/<algorithm>, see render_config_menu.cpp).
float sqrt_approx(float v) noexcept {
    if (!(v > 0.0f)) return 0.0f;
    float guess = v > 1.0f ? v : 1.0f;
    for (int i = 0; i < 24; ++i) {
        guess = 0.5f * (guess + v / guess);
    }
    return guess;
}

// Motion estimate with the same semantics as the prediction
// contract's estimate_camera_motion (velocity from the last
// delta, confidence 0.6 velocity-only, acceleration-damped
// with 3+ samples, scene cut / broken timing = confidence 0),
// reimplemented here so frame generation does not pull
// adaptive_sr_prediction.cpp (<cmath>/<algorithm>) into the
// PRX link. Inputs are frame metadata only, never game data.
SrCameraMotion estimate_motion(const SrFlipSample* samples,
                               std::size_t count,
                               bool scene_cut) noexcept {
    SrCameraMotion motion;
    motion.scene_cut = scene_cut;
    if (scene_cut || samples == nullptr || count < 2) return motion;
    const SrFlipSample& prev = samples[count - 2];
    const SrFlipSample& last = samples[count - 1];
    if (last.timestamp_us <= prev.timestamp_us) return motion;
    motion.velocity_x_tiles =
        finite_or_zero(last.camera_x_tiles - prev.camera_x_tiles);
    motion.velocity_y_tiles =
        finite_or_zero(last.camera_y_tiles - prev.camera_y_tiles);
    float confidence = 0.6f;
    if (count >= 3) {
        const SrFlipSample& prev2 = samples[count - 3];
        if (prev.timestamp_us > prev2.timestamp_us) {
            const float ax = motion.velocity_x_tiles -
                             finite_or_zero(prev.camera_x_tiles -
                                            prev2.camera_x_tiles);
            const float ay = motion.velocity_y_tiles -
                             finite_or_zero(prev.camera_y_tiles -
                                            prev2.camera_y_tiles);
            motion.acceleration_x_tiles = ax;
            motion.acceleration_y_tiles = ay;
            confidence = 1.0f - 0.5f * sqrt_approx(ax * ax + ay * ay);
            if (!(confidence > 0.0f)) confidence = 0.0f;
            if (confidence > 1.0f) confidence = 1.0f;
        }
    }
    motion.confidence = confidence;
    return motion;
}

FrameGeneratorDecision blocked(FrameGeneratorState* state,
                               FrameGeneratorDecision decision,
                               FrameGeneratorBlocker blocker) noexcept {
    decision.generate = false;
    decision.plain_flip = true;
    decision.blocker = blocker;
    decision.previous_weight_permille = 0;
    decision.current_weight_permille = 0;
    decision.presentation_interval_us = 0;
    decision.presented_fps_x10 = 0;
    decision.cost_us = 0;
    if (state != nullptr) {
        state->eligible_streak = 0;
        ++state->blocked;
        state->last_blocker = blocker;
    }
    return decision;
}

}  // namespace

bool temperature_sample_valid(const TemperatureSample& sample) noexcept {
    return sample.present &&
           sample.celsius_x10 >= kTemperatureMinCx10 &&
           sample.celsius_x10 <= kTemperatureMaxCx10;
}

bool frame_generator_config_valid(
    const FrameGeneratorConfig& config) noexcept {
    return static_cast<std::uint8_t>(config.mode) <=
               static_cast<std::uint8_t>(FrameGeneratorMode::automatic) &&
           config.temperature_limit_c_x10 > kTemperatureMinCx10 &&
           config.temperature_limit_c_x10 <= kTemperatureMaxCx10;
}

FrameGeneratorDecision frame_generator_evaluate(
    FrameGeneratorState* state, const FrameGeneratorConfig& config,
    const FrameGeneratorInput& input) noexcept {
    FrameGeneratorDecision decision;
    if (state != nullptr) ++state->evaluated;
    decision.temperature_known =
        temperature_sample_valid(input.temperature);

    if (state == nullptr || !frame_generator_config_valid(config)) {
        return blocked(state, decision,
                       FrameGeneratorBlocker::invalid_config);
    }
    if (config.mode == FrameGeneratorMode::off) {
        return blocked(state, decision, FrameGeneratorBlocker::mode_off);
    }
    if (!input.toggle_enabled) {
        return blocked(state, decision,
                       FrameGeneratorBlocker::toggle_off);
    }
    if (input.menu_open) {
        return blocked(state, decision, FrameGeneratorBlocker::menu_open);
    }

    const FramePairMetadata& pair = input.pair;
    if (!pair.previous_valid || !pair.current_valid ||
        pair.current_timestamp_us <= pair.previous_timestamp_us) {
        return blocked(state, decision,
                       FrameGeneratorBlocker::no_frame_pair);
    }
    const std::uint64_t interval =
        pair.current_timestamp_us - pair.previous_timestamp_us;
    if (interval < kFrameGenMinIntervalUs ||
        interval > kFrameGenMaxIntervalUs) {
        return blocked(state, decision,
                       FrameGeneratorBlocker::no_frame_pair);
    }
    decision.frame_interval_us = static_cast<std::uint32_t>(interval);
    if (pair.previous_width == 0 || pair.previous_height == 0 ||
        pair.previous_width != pair.current_width ||
        pair.previous_height != pair.current_height) {
        return blocked(state, decision,
                       FrameGeneratorBlocker::geometry_mismatch);
    }
    if (pair.scene_cut) {
        return blocked(state, decision,
                       FrameGeneratorBlocker::scene_cut);
    }

    // Motion estimate from frame metadata history only (no game
    // motion vectors exist at this seam). Scene cut / broken
    // timing inside the estimator yields confidence 0.
    const SrCameraMotion motion = estimate_motion(
        input.motion_samples, input.motion_sample_count, pair.scene_cut);
    decision.confidence = motion.confidence;
    decision.velocity_x_tiles = motion.velocity_x_tiles;
    decision.velocity_y_tiles = motion.velocity_y_tiles;
    decision.offset_x_tiles = motion.velocity_x_tiles * 0.5f;
    decision.offset_y_tiles = motion.velocity_y_tiles * 0.5f;
    if (motion.scene_cut) {
        return blocked(state, decision,
                       FrameGeneratorBlocker::scene_cut);
    }
    const float min_confidence =
        config.mode == FrameGeneratorMode::automatic
            ? kFrameGenMinConfidenceAuto
            : kFrameGenMinConfidenceX2;
    if (!finite_float(motion.confidence) ||
        motion.confidence < min_confidence ||
        motion.confidence > 1.0f) {
        return blocked(state, decision,
                       FrameGeneratorBlocker::low_confidence);
    }
    if (!finite_float(motion.velocity_x_tiles) ||
        !finite_float(motion.velocity_y_tiles)) {
        return blocked(state, decision,
                       FrameGeneratorBlocker::low_confidence);
    }
    const float speed2 = motion.velocity_x_tiles *
                             motion.velocity_x_tiles +
                         motion.velocity_y_tiles *
                             motion.velocity_y_tiles;
    if (speed2 > kFrameGenMaxVelocityTiles * kFrameGenMaxVelocityTiles) {
        return blocked(state, decision,
                       FrameGeneratorBlocker::motion_too_fast);
    }

    // Pacing: unstable evidence blocks both modes; Auto also
    // requires evidence to exist at all.
    const FlipPacing& pacing = input.pacing;
    if (config.mode == FrameGeneratorMode::automatic &&
        pacing.sample_count < kFrameGenAutoMinPacingSamples) {
        return blocked(state, decision,
                       FrameGeneratorBlocker::pacing_unstable);
    }
    if (pacing.sample_count > 0 &&
        (pacing.frame_time_p95_us == 0 ||
         static_cast<std::uint64_t>(pacing.frame_time_p95_us) * 2 >
             static_cast<std::uint64_t>(decision.frame_interval_us) * 3)) {
        return blocked(state, decision,
                       FrameGeneratorBlocker::pacing_unstable);
    }

    // Temperature: absent = unknown (allowed, reported); a
    // present sample must be plausible and below the limit.
    if (input.temperature.present &&
        !temperature_sample_valid(input.temperature)) {
        return blocked(state, decision,
                       FrameGeneratorBlocker::temperature_invalid);
    }
    if (decision.temperature_known &&
        input.temperature.celsius_x10 >=
            config.temperature_limit_c_x10) {
        return blocked(state, decision,
                       FrameGeneratorBlocker::temperature_limit);
    }

    // Deadline/budget: uncalibrated cost never generates; the
    // synthesis must fit both the caller's remaining time and
    // the half-interval before midpoint presentation.
    if (config.cost_per_generated_frame_us == 0 ||
        config.cost_per_generated_frame_us >
            input.time_until_deadline_us ||
        static_cast<std::uint64_t>(config.cost_per_generated_frame_us) *
                2 >
            interval) {
        return blocked(state, decision,
                       FrameGeneratorBlocker::deadline_exceeded);
    }

    // Eligible. Auto still warms up: it only starts generating
    // after a streak of consecutive eligible frames, so a
    // single lucky frame never enables it.
    ++state->eligible_streak;
    if (config.mode == FrameGeneratorMode::automatic &&
        state->eligible_streak < kFrameGenAutoWarmupFrames) {
        decision.blocker = FrameGeneratorBlocker::auto_warming_up;
        decision.plain_flip = true;
        ++state->blocked;
        state->last_blocker = decision.blocker;
        return decision;
    }

    decision.generate = true;
    decision.plain_flip = false;
    decision.blocker = FrameGeneratorBlocker::none;
    decision.previous_weight_permille = 500;
    decision.current_weight_permille = 500;
    decision.presentation_interval_us =
        decision.frame_interval_us / 2;
    decision.presented_fps_x10 = static_cast<std::uint32_t>(
        20000000ull / decision.frame_interval_us);
    decision.cost_us = config.cost_per_generated_frame_us;
    ++state->generated;
    state->last_blocker = FrameGeneratorBlocker::none;
    return decision;
}

const char* frame_generator_blocker_string(
    FrameGeneratorBlocker blocker) noexcept {
    switch (blocker) {
        case FrameGeneratorBlocker::none: return "none";
        case FrameGeneratorBlocker::mode_off: return "mode_off";
        case FrameGeneratorBlocker::toggle_off: return "toggle_off";
        case FrameGeneratorBlocker::menu_open: return "menu_open";
        case FrameGeneratorBlocker::invalid_config:
            return "invalid_config";
        case FrameGeneratorBlocker::no_frame_pair:
            return "no_frame_pair";
        case FrameGeneratorBlocker::geometry_mismatch:
            return "geometry_mismatch";
        case FrameGeneratorBlocker::scene_cut: return "scene_cut";
        case FrameGeneratorBlocker::low_confidence:
            return "low_confidence";
        case FrameGeneratorBlocker::motion_too_fast:
            return "motion_too_fast";
        case FrameGeneratorBlocker::pacing_unstable:
            return "pacing_unstable";
        case FrameGeneratorBlocker::auto_warming_up:
            return "auto_warming_up";
        case FrameGeneratorBlocker::deadline_exceeded:
            return "deadline_exceeded";
        case FrameGeneratorBlocker::temperature_invalid:
            return "temperature_invalid";
        case FrameGeneratorBlocker::temperature_limit:
            return "temperature_limit";
    }
    return "invalid_config";
}

}  // namespace pne::gcn8
