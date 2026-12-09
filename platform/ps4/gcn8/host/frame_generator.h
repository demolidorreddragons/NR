#ifndef PNE_GCN8_FRAME_GENERATOR_H
#define PNE_GCN8_FRAME_GENERATOR_H

#include <cstddef>
#include <cstdint>

#include "adaptive_sr_prediction.h"
#include "flip_pacing_calibration.h"

namespace pne::gcn8 {

// Host-side Frame Generator contract (requested by Deniz,
// AMD/NVIDIA-style frame generation adapted to the NR): given
// two consecutive real frames, estimate the motion between
// them, and decide whether one interpolated frame may be
// inserted midway (e.g. a 30 FPS title presented at 60 with
// 30 real + 30 generated frames).
//
// Honest limits, by design:
// - This contract has NO access to the game's motion vectors,
//   depth or any other internal title data (unlike AMD FSR FG /
//   NVIDIA DLSS FG, which run inside the game). Motion is only
//   estimated from caller-supplied frame metadata history with
//   the prediction contract's semantics (flip timestamps +
//   camera-position estimates derived from
//   draw-bounds drift / frame-diff registration by a future
//   device layer). No PS4/GoldHEN ABI is assumed or produced.
// - This decides and budgets; it does not synthesize pixels.
//   The interpolation pass itself is future device work behind
//   the qualified per-title framebuffer adapter.
// - Temperature is an optional caller-supplied sample. No
//   sensor is invented: absent means unknown (reported as
//   such), present-but-invalid or above the configured limit
//   blocks generation.
//
// Fail-closed: mode Off, toggle OFF, menu open, no valid frame
// pair, geometry change, scene cut, low motion confidence,
// motion too fast to interpolate credibly, unstable pacing,
// uncalibrated cost, deadline that cannot fit the generation
// cost, or temperature over the limit all yield
// generate=false / plain_flip=true (present real frames only).
// Auto is stricter than explicit 2x: it additionally requires
// higher confidence, pacing evidence, and a warm-up streak of
// consecutive eligible frames before the first generated one.

enum class FrameGeneratorMode : std::uint8_t {
    off,
    x2,         // explicit: one generated frame per real frame
    automatic,  // 2x only while every safety signal is strong
};

// Optional temperature sample from a future device layer.
// celsius_x10 keeps one decimal without floating point.
struct TemperatureSample {
    bool present = false;
    std::int32_t celsius_x10 = 0;
};

// Plausible console range; outside it the sample is invalid
// (sensor lying / uninitialized), never clamped into trust.
inline constexpr std::int32_t kTemperatureMinCx10 = -400;   // -40.0 C
inline constexpr std::int32_t kTemperatureMaxCx10 = 1500;   // 150.0 C
inline constexpr std::int32_t kTemperatureAlertDefaultCx10 = 850;

bool temperature_sample_valid(const TemperatureSample& sample) noexcept;

// Confidence floors for the motion estimate (prediction
// contract confidence in [0,1]).
inline constexpr float kFrameGenMinConfidenceX2 = 0.60f;
inline constexpr float kFrameGenMinConfidenceAuto = 0.75f;
// Camera velocity ceiling (tiles/frame, squared compare):
// faster motion is not interpolated credibly from metadata.
inline constexpr float kFrameGenMaxVelocityTiles = 2.0f;
// Auto warm-up: consecutive eligible frames required before
// Auto starts generating; any blocker resets the streak.
inline constexpr std::uint32_t kFrameGenAutoWarmupFrames = 30;
// Auto pacing evidence: at least this many measured intervals
// with p95 within 1.5x of the current frame interval.
inline constexpr std::uint32_t kFrameGenAutoMinPacingSamples = 30;
// Sane real-frame interval window (10..240 FPS).
inline constexpr std::uint32_t kFrameGenMinIntervalUs = 4166;
inline constexpr std::uint32_t kFrameGenMaxIntervalUs = 100000;

struct FrameGeneratorConfig {
    FrameGeneratorMode mode = FrameGeneratorMode::off;
    // Generation is blocked at/above this temperature.
    std::int32_t temperature_limit_c_x10 =
        kTemperatureAlertDefaultCx10;
    // Calibrated cost of synthesizing one generated frame.
    // 0 = uncalibrated: fail closed, never guess a cost.
    std::uint32_t cost_per_generated_frame_us = 0;
};

bool frame_generator_config_valid(
    const FrameGeneratorConfig& config) noexcept;

// Metadata of the two consecutive real frames bracketing the
// candidate generated frame. Geometry must match exactly;
// timestamps are monotonic hook-clock microseconds.
struct FramePairMetadata {
    bool previous_valid = false;
    bool current_valid = false;
    std::uint64_t previous_timestamp_us = 0;
    std::uint64_t current_timestamp_us = 0;
    std::uint32_t previous_width = 0;
    std::uint32_t previous_height = 0;
    std::uint32_t current_width = 0;
    std::uint32_t current_height = 0;
    bool scene_cut = false;
};

struct FrameGeneratorInput {
    bool toggle_enabled = false;  // neural toggle (Up + Cross)
    bool menu_open = false;
    FramePairMetadata pair;
    // Flip/camera history for motion estimation (oldest first),
    // fed to estimate_camera_motion. Null/short = no estimate.
    const SrFlipSample* motion_samples = nullptr;
    std::size_t motion_sample_count = 0;
    // Measured pacing (flip_pacing_calibration). Zero samples =
    // no pacing evidence (blocks Auto, not explicit 2x).
    FlipPacing pacing;
    TemperatureSample temperature;
    // Time left before the generated frame must be ready
    // (midpoint presentation deadline), caller-measured.
    std::uint32_t time_until_deadline_us = 0;
};

enum class FrameGeneratorBlocker : std::uint8_t {
    none,
    mode_off,
    toggle_off,
    menu_open,
    invalid_config,
    no_frame_pair,
    geometry_mismatch,
    scene_cut,
    low_confidence,
    motion_too_fast,
    pacing_unstable,
    auto_warming_up,
    deadline_exceeded,  // incl. uncalibrated (zero) cost
    temperature_invalid,
    temperature_limit,
};

struct FrameGeneratorDecision {
    bool generate = false;
    bool plain_flip = true;  // present real frames only
    FrameGeneratorBlocker blocker = FrameGeneratorBlocker::mode_off;
    // Motion estimate used (valid even when blocked by later
    // gates, so callers can log why).
    float confidence = 0.0f;
    float velocity_x_tiles = 0.0f;
    float velocity_y_tiles = 0.0f;
    // Half-step interpolation offset for the midway frame.
    float offset_x_tiles = 0.0f;
    float offset_y_tiles = 0.0f;
    // Blend weights for previous/current real frame (permille).
    std::uint32_t previous_weight_permille = 0;
    std::uint32_t current_weight_permille = 0;
    std::uint32_t frame_interval_us = 0;
    // Presentation interval with generation (interval / 2) and
    // the resulting presented rate; only set when generating.
    std::uint32_t presentation_interval_us = 0;
    std::uint32_t presented_fps_x10 = 0;
    // Budgeted generation cost charged against the deadline.
    std::uint32_t cost_us = 0;
    bool temperature_known = false;
};

// Caller-owned state: Auto warm-up streak + metrics. Zero-init.
struct FrameGeneratorState {
    std::uint32_t eligible_streak = 0;
    std::uint64_t evaluated = 0;
    std::uint64_t generated = 0;
    std::uint64_t blocked = 0;
    FrameGeneratorBlocker last_blocker =
        FrameGeneratorBlocker::mode_off;
};

// Decide for one real-frame pair. Null state fails closed.
// Every blocked evaluation resets the Auto warm-up streak.
FrameGeneratorDecision frame_generator_evaluate(
    FrameGeneratorState* state, const FrameGeneratorConfig& config,
    const FrameGeneratorInput& input) noexcept;

const char* frame_generator_blocker_string(
    FrameGeneratorBlocker blocker) noexcept;

}  // namespace pne::gcn8

#endif
