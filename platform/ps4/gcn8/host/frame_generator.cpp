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
    // A non-finite camera coordinate is broken evidence, not
    // zero motion: finite_or_zero masked an inf/NaN teleport
    // as a static camera with passing confidence.
    if (!finite_float(prev.camera_x_tiles) ||
        !finite_float(prev.camera_y_tiles) ||
        !finite_float(last.camera_x_tiles) ||
        !finite_float(last.camera_y_tiles))
        return motion;
    motion.velocity_x_tiles =
        finite_or_zero(last.camera_x_tiles - prev.camera_x_tiles);
    motion.velocity_y_tiles =
        finite_or_zero(last.camera_y_tiles - prev.camera_y_tiles);
    if (!finite_float(last.camera_x_tiles - prev.camera_x_tiles) ||
        !finite_float(last.camera_y_tiles - prev.camera_y_tiles))
        return SrCameraMotion{};
    float confidence = 0.6f;
    if (count >= 3) {
        const SrFlipSample& prev2 = samples[count - 3];
        if (!finite_float(prev2.camera_x_tiles) ||
            !finite_float(prev2.camera_y_tiles))
            return SrCameraMotion{};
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
    if (state->last_mode != config.mode) {
        state->eligible_streak = 0;
        state->last_mode = config.mode;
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

namespace {

// A view is usable only with pixels, nonzero geometry and a
// stride covering a full RGBA8 row (checked in 64-bit so a
// huge width cannot wrap width*4 back under the stride).
bool view_geometry_valid(const std::uint8_t* pixels,
                         std::uint32_t width, std::uint32_t height,
                         std::uint32_t stride_bytes) noexcept {
    // Side cap far above any display surface: half-pixel
    // sample coordinates are int32 (x2 = 2*x), and an
    // uncapped width overflowed them.
    return pixels != nullptr && width > 0 && height > 0 &&
           width <= 65536u && height <= 65536u &&
           static_cast<std::uint64_t>(width) * 4u <= stride_bytes;
}

std::uint64_t view_bytes(std::uint32_t width, std::uint32_t height,
                         std::uint32_t stride_bytes) noexcept {
    return static_cast<std::uint64_t>(stride_bytes) * (height - 1) +
           static_cast<std::uint64_t>(width) * 4u;
}

bool ranges_overlap(const std::uint8_t* a, std::uint64_t a_bytes,
                    const std::uint8_t* b,
                    std::uint64_t b_bytes) noexcept {
    const std::uintptr_t a_begin =
        reinterpret_cast<std::uintptr_t>(a);
    const std::uintptr_t b_begin =
        reinterpret_cast<std::uintptr_t>(b);
    // An extent wrapping the address space is invalid, never
    // non-overlapping.
    if (a_bytes > ~std::uintptr_t{0} - a_begin ||
        b_bytes > ~std::uintptr_t{0} - b_begin)
        return true;
    return a_begin < b_begin + b_bytes &&
           b_begin < a_begin + a_bytes;
}

float clamp_coord(float v, std::uint32_t extent) noexcept {
    const float max_coord = static_cast<float>(extent - 1);
    if (!(v > 0.0f)) return 0.0f;
    return v > max_coord ? max_coord : v;
}

// Bilinear sample with edge replication: content that moved in
// from outside the frame has no source pixel, so the border
// repeats instead of inventing disoccluded content.
void sample_bilinear(const FrameImageView& image, float x, float y,
                     float out_rgba[4]) noexcept {
    const float cx = clamp_coord(x, image.width);
    const float cy = clamp_coord(y, image.height);
    const std::uint32_t x0 = static_cast<std::uint32_t>(cx);
    const std::uint32_t y0 = static_cast<std::uint32_t>(cy);
    const std::uint32_t x1 =
        x0 + 1 < image.width ? x0 + 1 : x0;
    const std::uint32_t y1 =
        y0 + 1 < image.height ? y0 + 1 : y0;
    const float fx = cx - static_cast<float>(x0);
    const float fy = cy - static_cast<float>(y0);
    const std::uint8_t* rows[2] = {
        image.pixels +
            static_cast<std::size_t>(y0) * image.stride_bytes,
        image.pixels +
            static_cast<std::size_t>(y1) * image.stride_bytes};
    const std::uint32_t xs[2] = {x0, x1};
    const float wx[2] = {1.0f - fx, fx};
    const float wy[2] = {1.0f - fy, fy};
    for (int channel = 0; channel < 4; ++channel) {
        float value = 0.0f;
        for (int row = 0; row < 2; ++row) {
            for (int col = 0; col < 2; ++col) {
                value += wy[row] * wx[col] *
                         static_cast<float>(
                             rows[row][xs[col] * 4u + channel]);
            }
        }
        out_rgba[channel] = value;
    }
}

std::uint8_t blend_channel(float previous, float current,
                           std::uint32_t previous_weight,
                           std::uint32_t current_weight) noexcept {
    const float value =
        (previous * static_cast<float>(previous_weight) +
         current * static_cast<float>(current_weight)) /
        1000.0f;
    const int rounded = static_cast<int>(value + 0.5f);
    if (rounded < 0) return 0;
    return rounded > 255 ? 255
                         : static_cast<std::uint8_t>(rounded);
}


float abs_float(float v) noexcept { return v < 0.0f ? -v : v; }

std::int32_t int_abs(std::int32_t v) noexcept {
    return v < 0 ? -v : v;
}

std::int32_t round_to_int(float v) noexcept {
    return static_cast<std::int32_t>(v >= 0.0f ? v + 0.5f
                                               : v - 0.5f);
}

// RGB sample at half-pixel coordinates (x2 = 2*x, y2 = 2*y):
// the average of the 1/2/4 neighbouring pixels. Returns false
// when the coordinate lies outside the frame, so block
// matching never treats replicated border pixels as evidence
// of a correspondence. Integer-only: no <cmath>/<algorithm>.
bool sample_rgb_half(const FrameImageView& image, std::int32_t x2,
                     std::int32_t y2,
                     std::int32_t out_rgb[3]) noexcept {
    if (x2 < 0 || y2 < 0 ||
        x2 > static_cast<std::int32_t>(image.width - 1) * 2 ||
        y2 > static_cast<std::int32_t>(image.height - 1) * 2) {
        return false;
    }
    // In-bounds half coordinates guarantee x0+1/y0+1 exist
    // whenever the corresponding fraction bit is set.
    const std::uint32_t x0 = static_cast<std::uint32_t>(x2) >> 1;
    const std::uint32_t y0 = static_cast<std::uint32_t>(y2) >> 1;
    const bool fx = (x2 & 1) != 0;
    const bool fy = (y2 & 1) != 0;
    const std::uint8_t* px = image.pixels +
                             static_cast<std::size_t>(y0) *
                                 image.stride_bytes +
                             x0 * 4u;
    if (!fx && !fy) {
        out_rgb[0] = px[0];
        out_rgb[1] = px[1];
        out_rgb[2] = px[2];
    } else if (fx && !fy) {
        for (int c = 0; c < 3; ++c) {
            out_rgb[c] = (px[c] + px[c + 4] + 1) >> 1;
        }
    } else if (!fx && fy) {
        const std::uint8_t* below = px + image.stride_bytes;
        for (int c = 0; c < 3; ++c) {
            out_rgb[c] = (px[c] + below[c] + 1) >> 1;
        }
    } else {
        const std::uint8_t* below = px + image.stride_bytes;
        for (int c = 0; c < 3; ++c) {
            out_rgb[c] =
                (px[c] + px[c + 4] + below[c] + below[c + 4] + 2) >>
                2;
        }
    }
    return true;
}

// RGBA variant for rendering a matched block (integer
// half-pixel warp instead of the float bilinear path), with
// edge replication like sample_bilinear: coordinates are
// clamped into the frame before sampling.
void sample_rgba_half_clamped(const FrameImageView& image,
                              std::int32_t x2, std::int32_t y2,
                              std::int32_t out_rgba[4]) noexcept {
    const std::int32_t max_x2 =
        static_cast<std::int32_t>(image.width - 1) * 2;
    const std::int32_t max_y2 =
        static_cast<std::int32_t>(image.height - 1) * 2;
    if (x2 < 0) x2 = 0;
    if (x2 > max_x2) x2 = max_x2;
    if (y2 < 0) y2 = 0;
    if (y2 > max_y2) y2 = max_y2;
    const std::uint32_t x0 = static_cast<std::uint32_t>(x2) >> 1;
    const std::uint32_t y0 = static_cast<std::uint32_t>(y2) >> 1;
    const bool fx = (x2 & 1) != 0;
    const bool fy = (y2 & 1) != 0;
    const std::uint8_t* px = image.pixels +
                             static_cast<std::size_t>(y0) *
                                 image.stride_bytes +
                             x0 * 4u;
    if (!fx && !fy) {
        for (int c = 0; c < 4; ++c) out_rgba[c] = px[c];
    } else if (fx && !fy) {
        for (int c = 0; c < 4; ++c) {
            out_rgba[c] = (px[c] + px[c + 4] + 1) >> 1;
        }
    } else if (!fx && fy) {
        const std::uint8_t* below = px + image.stride_bytes;
        for (int c = 0; c < 4; ++c) {
            out_rgba[c] = (px[c] + below[c] + 1) >> 1;
        }
    } else {
        const std::uint8_t* below = px + image.stride_bytes;
        for (int c = 0; c < 4; ++c) {
            out_rgba[c] =
                (px[c] + px[c + 4] + below[c] + below[c + 4] + 2) >>
                2;
        }
    }
}

struct BlockMatch {
    std::int32_t vx = 0;  // content displacement, prev -> curr
    std::int32_t vy = 0;
    float mean_sad = 0.0f;  // mean abs diff per RGB channel
    bool valid = false;
};

// Symmetric SAD cost of one candidate vector for one output
// block: previous sampled at (x - v/2) vs current at
// (x + v/2) on a subsampled grid (at most ~4x4 points).
// Samples falling outside either frame are skipped; a
// candidate with under half its samples in frame is not
// credible and gets the sentinel cost. The returned cost adds
// a small penalty per pixel of deviation from the global
// predictor, so flat/ambiguous blocks keep the global motion
// instead of latching onto an arbitrary equal-SAD vector.
// Accumulation aborts early once the partial SAD can no
// longer beat abort_cost (the incumbent best).
float block_candidate_cost(const FrameImageView& previous,
                           const FrameImageView& current,
                           std::uint32_t block_x,
                           std::uint32_t block_y,
                           std::uint32_t block_w,
                           std::uint32_t block_h, std::int32_t vx,
                           std::int32_t vy, std::int32_t predictor_vx,
                           std::int32_t predictor_vy, float abort_cost,
                           float* mean_sad_out) noexcept {
    const std::uint32_t step_x = (block_w + 3) / 4;
    const std::uint32_t step_y = (block_h + 3) / 4;
    const std::uint32_t count_x =
        (block_w - 1 - step_x / 2) / step_x + 1;
    const std::uint32_t count_y =
        (block_h - 1 - step_y / 2) / step_y + 1;
    const std::uint32_t total = count_x * count_y;
    const std::int32_t deviation = int_abs(vx - predictor_vx) +
                                   int_abs(vy - predictor_vy);
    const float penalty = 0.2f * static_cast<float>(deviation);
    // Partial SAD above this cannot beat the incumbent:
    // mean_sad >= sad / (total * 3) even before all samples.
    const float sad_abort =
        (abort_cost - penalty) * static_cast<float>(total) * 3.0f;
    std::uint64_t sad = 0;
    std::uint32_t valid = 0;
    for (std::uint32_t y = block_y + step_y / 2; y < block_y + block_h;
         y += step_y) {
        for (std::uint32_t x = block_x + step_x / 2;
             x < block_x + block_w; x += step_x) {
            std::int32_t prev_rgb[3];
            std::int32_t curr_rgb[3];
            const std::int32_t x2 = static_cast<std::int32_t>(x) * 2;
            const std::int32_t y2 = static_cast<std::int32_t>(y) * 2;
            if (!sample_rgb_half(previous, x2 - vx, y2 - vy,
                                 prev_rgb) ||
                !sample_rgb_half(current, x2 + vx, y2 + vy,
                                 curr_rgb)) {
                continue;
            }
            ++valid;
            for (int channel = 0; channel < 3; ++channel) {
                sad += static_cast<std::uint32_t>(
                    int_abs(prev_rgb[channel] - curr_rgb[channel]));
            }
            if (static_cast<float>(sad) > sad_abort) {
                return 1.0e30f;
            }
        }
    }
    if (valid * 2 < total) return 1.0e30f;
    const float mean_sad =
        static_cast<float>(sad) /
        (static_cast<float>(valid) * 3.0f);
    *mean_sad_out = mean_sad;
    return mean_sad + penalty;
}

// Exhaustive search of the square window predictor +- radius,
// visited in rings of increasing deviation from the predictor
// so a good match is found early and both the ring loop
// (penalty alone exceeds the incumbent) and each candidate's
// SAD accumulation can stop early. A coarse-to-fine search
// was rejected: on fine texture the SAD surface has no usable
// gradient at coarse steps and it settles on the predictor.
// Worst-case cost is still quadratic in the radius
// ((2*radius+1)^2 candidates x <=16 samples per block); the
// decision gate's calibrated-cost/deadline checks are what
// keep that off the presentation path when it cannot fit.
BlockMatch estimate_block_motion(const FrameImageView& previous,
                                 const FrameImageView& current,
                                 std::uint32_t block_x,
                                 std::uint32_t block_y,
                                 std::uint32_t block_w,
                                 std::uint32_t block_h,
                                 std::int32_t predictor_vx,
                                 std::int32_t predictor_vy,
                                 std::uint32_t search_radius) noexcept {
    BlockMatch best;
    best.vx = predictor_vx;
    best.vy = predictor_vy;
    float best_cost = block_candidate_cost(
        previous, current, block_x, block_y, block_w, block_h,
        best.vx, best.vy, predictor_vx, predictor_vy, 1.0e30f,
        &best.mean_sad);
    best.valid = best_cost < 1.0e29f;

    const std::int32_t radius =
        static_cast<std::int32_t>(search_radius);
    for (std::int32_t ring = 1; ring <= 2 * radius; ++ring) {
        // Every candidate in this and later rings pays at
        // least this deviation penalty on top of a
        // non-negative SAD, so none can beat the incumbent.
        if (0.2f * static_cast<float>(ring) >= best_cost) break;
        for (std::int32_t dx = -ring; dx <= ring; ++dx) {
            if (int_abs(dx) > radius) continue;
            const std::int32_t rem = ring - int_abs(dx);
            for (int sign = 0; sign < 2; ++sign) {
                const std::int32_t dy = sign == 0 ? rem : -rem;
                if (sign == 1 && rem == 0) continue;
                if (int_abs(dy) > radius) continue;
                const std::int32_t vx = predictor_vx + dx;
                const std::int32_t vy = predictor_vy + dy;
                float mean_sad = 0.0f;
                const float cost = block_candidate_cost(
                    previous, current, block_x, block_y, block_w,
                    block_h, vx, vy, predictor_vx, predictor_vy,
                    best_cost, &mean_sad);
                if (cost < best_cost - 1.0e-6f) {
                    best_cost = cost;
                    best.vx = vx;
                    best.vy = vy;
                    best.mean_sad = mean_sad;
                    best.valid = true;
                }
            }
        }
    }
    return best;
}

}  // namespace

FrameSynthesisResult frame_generator_synthesize(
    const FrameSynthesisRequest& request) noexcept {
    const FrameImageView& previous = request.previous;
    const FrameImageView& current = request.current;
    const FrameImageMutableView& output = request.output;

    // Validate everything before writing a single byte, so a
    // rejected request leaves the output untouched.
    if (!view_geometry_valid(previous.pixels, previous.width,
                             previous.height,
                             previous.stride_bytes) ||
        !view_geometry_valid(current.pixels, current.width,
                             current.height, current.stride_bytes) ||
        !view_geometry_valid(output.pixels, output.width,
                             output.height, output.stride_bytes)) {
        return FrameSynthesisResult::invalid_argument;
    }
    if (previous.format != FramePixelFormat::rgba8 ||
        current.format != FramePixelFormat::rgba8 ||
        output.format != FramePixelFormat::rgba8) {
        return FrameSynthesisResult::invalid_format;
    }
    if (previous.width != current.width ||
        previous.height != current.height ||
        output.width != previous.width ||
        output.height != previous.height) {
        return FrameSynthesisResult::geometry_mismatch;
    }
    if (static_cast<std::uint8_t>(request.motion_estimation) >
            static_cast<std::uint8_t>(
                FrameMotionEstimation::global_translation) ||
        (request.block_size_pixels != 0 &&
         (request.block_size_pixels < kFrameGenMinBlockSizePixels ||
          request.block_size_pixels > kFrameGenMaxBlockSizePixels)) ||
        request.search_radius_pixels >
            kFrameGenMaxSearchRadiusPixels) {
        return FrameSynthesisResult::invalid_argument;
    }
    if (request.previous_weight_permille > 1000 ||
        request.current_weight_permille > 1000 ||
        request.previous_weight_permille +
                request.current_weight_permille !=
            1000) {
        return FrameSynthesisResult::invalid_weights;
    }
    // The offset is a half-step of a velocity the decision gate
    // already caps, so anything beyond half that cap, non-finite,
    // unscaled (zero tile size), or shifting by a whole frame or
    // more is not a credible interpolation: fail closed.
    const float max_offset_tiles = kFrameGenMaxVelocityTiles * 0.5f;
    if (!finite_float(request.offset_x_tiles) ||
        !finite_float(request.offset_y_tiles) ||
        abs_float(request.offset_x_tiles) > max_offset_tiles ||
        abs_float(request.offset_y_tiles) > max_offset_tiles ||
        (request.offset_x_tiles != 0.0f &&
         request.tile_width_pixels == 0) ||
        (request.offset_y_tiles != 0.0f &&
         request.tile_height_pixels == 0)) {
        return FrameSynthesisResult::invalid_offset;
    }
    const float offset_x_pixels =
        request.offset_x_tiles *
        static_cast<float>(request.tile_width_pixels);
    const float offset_y_pixels =
        request.offset_y_tiles *
        static_cast<float>(request.tile_height_pixels);
    if (!finite_float(offset_x_pixels) ||
        !finite_float(offset_y_pixels) ||
        abs_float(offset_x_pixels) >=
            static_cast<float>(previous.width) ||
        abs_float(offset_y_pixels) >=
            static_cast<float>(previous.height)) {
        return FrameSynthesisResult::invalid_offset;
    }
    const std::uint64_t output_bytes = view_bytes(
        output.width, output.height, output.stride_bytes);
    if (ranges_overlap(output.pixels, output_bytes, previous.pixels,
                       view_bytes(previous.width, previous.height,
                                  previous.stride_bytes)) ||
        ranges_overlap(output.pixels, output_bytes, current.pixels,
                       view_bytes(current.width, current.height,
                                  current.stride_bytes))) {
        return FrameSynthesisResult::output_aliases_input;
    }
    // The pair must be two distinct frames: previous and
    // current sharing (any overlapping part of) one buffer is
    // a single frame, not a bracketing pair. Blending it with
    // itself would "synthesize" a generated frame with zero
    // motion from one frame's pixels, so it fails closed and
    // leaves the output untouched. This is an invalid pair,
    // not an output alias, hence invalid_argument.
    if (ranges_overlap(previous.pixels,
                       view_bytes(previous.width, previous.height,
                                  previous.stride_bytes),
                       current.pixels,
                       view_bytes(current.width, current.height,
                                  current.stride_bytes))) {
        return FrameSynthesisResult::invalid_argument;
    }
    if (request.stats != nullptr) {
        const std::uint8_t* stats_bytes =
            reinterpret_cast<const std::uint8_t*>(request.stats);
        if (ranges_overlap(stats_bytes, sizeof(FrameSynthesisStats),
                           output.pixels, output_bytes) ||
            ranges_overlap(stats_bytes, sizeof(FrameSynthesisStats),
                           previous.pixels,
                           view_bytes(previous.width, previous.height,
                                      previous.stride_bytes)) ||
            ranges_overlap(stats_bytes, sizeof(FrameSynthesisStats),
                           current.pixels,
                           view_bytes(current.width, current.height,
                                      current.stride_bytes))) {
            return FrameSynthesisResult::invalid_argument;
        }
    }

    // One pixel from explicit sample offsets in each frame.
    // Global path: previous at +offset, current at -offset
    // (camera convention above). Block path: previous at
    // -v/2, current at +v/2 for content displacement v.
    const auto render_pixel = [&](std::uint32_t x, std::uint32_t y,
                                  float previous_ox,
                                  float previous_oy, float current_ox,
                                  float current_oy) {
        float previous_rgba[4];
        float current_rgba[4];
        sample_bilinear(previous, static_cast<float>(x) + previous_ox,
                        static_cast<float>(y) + previous_oy,
                        previous_rgba);
        sample_bilinear(current, static_cast<float>(x) + current_ox,
                        static_cast<float>(y) + current_oy,
                        current_rgba);
        std::uint8_t* out_pixel =
            output.pixels +
            static_cast<std::size_t>(y) * output.stride_bytes +
            x * 4u;
        for (int channel = 0; channel < 4; ++channel) {
            out_pixel[channel] = blend_channel(
                previous_rgba[channel], current_rgba[channel],
                request.previous_weight_permille,
                request.current_weight_permille);
        }
    };

    FrameSynthesisStats stats;
    const std::uint32_t block_size =
        request.block_size_pixels != 0
            ? request.block_size_pixels
            : kFrameGenDefaultBlockSizePixels;
    const std::uint32_t search_radius =
        request.search_radius_pixels != 0
            ? request.search_radius_pixels
            : kFrameGenDefaultSearchRadiusPixels;
    // Block matching needs at least a 2x2 block grid to say
    // anything the global predictor does not; smaller frames
    // keep the exact legacy global behaviour.
    const bool use_blocks =
        request.motion_estimation ==
            FrameMotionEstimation::block_matching &&
        output.width >= block_size * 2 &&
        output.height >= block_size * 2;
    if (!use_blocks) {
        for (std::uint32_t y = 0; y < output.height; ++y) {
            for (std::uint32_t x = 0; x < output.width; ++x) {
                render_pixel(x, y, offset_x_pixels, offset_y_pixels,
                             -offset_x_pixels, -offset_y_pixels);
            }
        }
    } else {
        // Global predictor as a content displacement: content
        // shifts opposite the camera, twice the half-step.
        const std::int32_t predictor_vx =
            round_to_int(-2.0f * offset_x_pixels);
        const std::int32_t predictor_vy =
            round_to_int(-2.0f * offset_y_pixels);
        for (std::uint32_t block_y = 0; block_y < output.height;
             block_y += block_size) {
            const std::uint32_t block_h =
                block_y + block_size <= output.height
                    ? block_size
                    : output.height - block_y;
            for (std::uint32_t block_x = 0; block_x < output.width;
                 block_x += block_size) {
                const std::uint32_t block_w =
                    block_x + block_size <= output.width
                        ? block_size
                        : output.width - block_x;
                // Explicit stack of blocks to process (root
                // block plus quadtree subdivisions); bounded
                // because leaves stop at 8x8 and roots at 32x32.
                struct PendingBlock {
                    std::uint32_t x, y, w, h;
                };
                PendingBlock pending[64];
                std::uint32_t stack_size = 0;
                pending[stack_size++] = {block_x, block_y, block_w,
                                         block_h};
                while (stack_size > 0) {
                    const PendingBlock leaf = pending[--stack_size];
                    const std::uint32_t leaf_x = leaf.x;
                    const std::uint32_t leaf_y = leaf.y;
                    const std::uint32_t leaf_w = leaf.w;
                    const std::uint32_t leaf_h = leaf.h;
                    const BlockMatch match = estimate_block_motion(
                        previous, current, leaf_x, leaf_y, leaf_w,
                        leaf_h, predictor_vx, predictor_vy,
                        search_radius);
                    // Quadtree refinement: a block whose best
                    // match is imperfect (typically straddling
                    // a motion boundary) subdivides down to
                    // 8x8 leaves, each re-estimated and gated
                    // on its own; exact interior/background
                    // blocks stay large and cheap. A leaf that
                    // still matches poorly falls back below.
                    if (match.valid && match.mean_sad > 3.0f &&
                        leaf_w >= 16 && leaf_h >= 16 &&
                        stack_size + 4 <= 64) {
                        const std::uint32_t half_w = leaf_w / 2;
                        const std::uint32_t half_h = leaf_h / 2;
                        pending[stack_size++] = {leaf_x, leaf_y,
                                                 half_w, half_h};
                        pending[stack_size++] = {
                            leaf_x + half_w, leaf_y,
                            leaf_w - half_w, half_h};
                        pending[stack_size++] = {
                            leaf_x, leaf_y + half_h, half_w,
                            leaf_h - half_h};
                        pending[stack_size++] = {
                            leaf_x + half_w, leaf_y + half_h,
                            leaf_w - half_w, leaf_h - half_h};
                        continue;
                    }
                    ++stats.blocks_total;
                    // Fail closed per block: no credible
                    // correspondence (occlusion / disocclusion /
                    // unrelated content) means the plain global
                    // blend for this block, never a guessed warp.
                    const bool matched =
                        match.valid &&
                        match.mean_sad <= kFrameGenBlockMatchMaxMeanSad;
                    if (matched) {
                        ++stats.blocks_matched;
                        // Integer half-pixel warp of both frames.
                        for (std::uint32_t y = leaf_y;
                             y < leaf_y + leaf_h; ++y) {
                            std::uint8_t* out_row =
                                output.pixels +
                                static_cast<std::size_t>(y) *
                                    output.stride_bytes;
                            for (std::uint32_t x = leaf_x;
                                 x < leaf_x + leaf_w; ++x) {
                                std::int32_t prev_rgba[4];
                                std::int32_t curr_rgba[4];
                                const std::int32_t x2 =
                                    static_cast<std::int32_t>(x) * 2;
                                const std::int32_t y2 =
                                    static_cast<std::int32_t>(y) * 2;
                                sample_rgba_half_clamped(
                                    previous, x2 - match.vx,
                                    y2 - match.vy, prev_rgba);
                                sample_rgba_half_clamped(
                                    current, x2 + match.vx,
                                    y2 + match.vy, curr_rgba);
                                for (int channel = 0; channel < 4;
                                     ++channel) {
                                    const std::uint32_t value =
                                        (static_cast<std::uint32_t>(
                                             prev_rgba[channel]) *
                                             request
                                                 .previous_weight_permille +
                                         static_cast<std::uint32_t>(
                                             curr_rgba[channel]) *
                                             request
                                                 .current_weight_permille +
                                         500u) /
                                        1000u;
                                    out_row[x * 4u + channel] =
                                        static_cast<std::uint8_t>(value);
                                }
                            }
                        }
                    } else {
                        ++stats.blocks_fallback;
                        for (std::uint32_t y = leaf_y;
                             y < leaf_y + leaf_h; ++y) {
                            for (std::uint32_t x = leaf_x;
                                 x < leaf_x + leaf_w; ++x) {
                                render_pixel(x, y, offset_x_pixels,
                                             offset_y_pixels,
                                             -offset_x_pixels,
                                             -offset_y_pixels);
                            }
                        }
                    }

                }
            }
        }
    }
    if (request.stats != nullptr) *request.stats = stats;
    return FrameSynthesisResult::ok;
}

FrameSynthesisResult frame_generator_synthesize(
    const FrameGeneratorDecision& decision,
    const FrameImageView& previous, const FrameImageView& current,
    const FrameImageMutableView& output,
    std::uint32_t tile_width_pixels,
    std::uint32_t tile_height_pixels) noexcept {
    if (!decision.generate || decision.plain_flip ||
        decision.blocker != FrameGeneratorBlocker::none) {
        return FrameSynthesisResult::decision_blocked;
    }
    FrameSynthesisRequest request;
    request.previous = previous;
    request.current = current;
    request.output = output;
    request.offset_x_tiles = decision.offset_x_tiles;
    request.offset_y_tiles = decision.offset_y_tiles;
    request.tile_width_pixels = tile_width_pixels;
    request.tile_height_pixels = tile_height_pixels;
    request.previous_weight_permille =
        decision.previous_weight_permille;
    request.current_weight_permille =
        decision.current_weight_permille;
    return frame_generator_synthesize(request);
}

const char* frame_synthesis_result_string(
    FrameSynthesisResult result) noexcept {
    switch (result) {
        case FrameSynthesisResult::ok: return "ok";
        case FrameSynthesisResult::invalid_argument:
            return "invalid_argument";
        case FrameSynthesisResult::invalid_format:
            return "invalid_format";
        case FrameSynthesisResult::geometry_mismatch:
            return "geometry_mismatch";
        case FrameSynthesisResult::invalid_weights:
            return "invalid_weights";
        case FrameSynthesisResult::invalid_offset:
            return "invalid_offset";
        case FrameSynthesisResult::output_aliases_input:
            return "output_aliases_input";
        case FrameSynthesisResult::decision_blocked:
            return "decision_blocked";
    }
    return "invalid_argument";
}

}  // namespace pne::gcn8
