#ifndef PNE_GCN8_FRAME_GENERATOR_H
#define PNE_GCN8_FRAME_GENERATOR_H

#include <cstddef>
#include <cstdint>

#include "adaptive_sr_prediction.h"
#include "flip_pacing_calibration.h"

namespace pne::gcn8 {

// Host-side Frame Generator contract (requested by Deniz,
// DLSZIKA-style frame generation adapted to the NR): given
// two consecutive real frames, estimate the motion between
// them, and decide whether one interpolated frame may be
// inserted midway (e.g. a 30 FPS title presented at 60 with
// 30 real + 30 generated frames).
//
// Honest limits, by design:
// - This contract has NO access to the game's motion vectors,
//   depth or any other internal title data (unlike AMD FSR FG /
//   commercial FG, which run inside the game). Motion is only
//   estimated from caller-supplied frame metadata history with
//   the prediction contract's semantics (flip timestamps +
//   camera-position estimates derived from
//   draw-bounds drift / frame-diff registration by a future
//   device layer). No PS4/GoldHEN ABI is assumed or produced.
// - Pixel synthesis (frame_generator_synthesize below) is a
//   host-side temporal interpolation of two caller-supplied
//   RGBA8 frames. By default it estimates one integer motion
//   vector per block by symmetric SAD block matching (the
//   decided global half-step translation is the search
//   predictor and the per-block fallback), warps both frames
//   by half the block vector and blends them; blocks whose
//   best match is poor (occlusion / disocclusion / unrelated
//   content) fall back to the plain global-translation blend
//   instead of inventing pixels. It is still NOT game
//   motion-vector interpolation: motion is block-constant,
//   integer-pixel, search-range limited, and borders replicate
//   edge pixels. Presenting the result still needs the
//   qualified per-title framebuffer adapter; no device path
//   is assumed.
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
    // Mode the streak was accumulated under: x2 eligibility
    // is weaker than Auto (lower confidence floor, no pacing
    // evidence), so an x2 streak must not satisfy Auto's
    // warm-up on the first Auto evaluation after a menu
    // mode switch (opt-ins recalculate, streaks do not carry).
    FrameGeneratorMode last_mode = FrameGeneratorMode::off;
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

// ---- Pixel synthesis -------------------------------------------
//
// Temporal interpolation of the midway frame from the two real
// frames bracketing it, using the half-step offset and blend
// weights already decided by frame_generator_evaluate (or the
// same fields supplied directly). Sign convention follows
// SrCameraMotion: positive offset_x means the camera moved
// right, so scene content shifts left; the midway sample is
// therefore read at (x + offset) in the previous frame and at
// (x - offset) in the current frame, bilinearly, then blended
// by the permille weights. All four channels (alpha included)
// are blended the same way: straight (non-premultiplied) RGBA8.
//
// Block matching (default): the frame is split into blocks
// (16x16 unless overridden). For each output block an integer
// content-displacement vector v (previous -> current, pixels)
// is searched exhaustively (with early SAD termination)
// around the global predictor
// v = -2 * offset_pixels, within +-search_radius_pixels
// (16 unless overridden) of it, minimizing the symmetric SAD
// between the previous frame sampled at (x - v/2) and the
// current frame sampled at (x + v/2) over a subsampled grid,
// plus a small penalty per pixel of deviation from the
// predictor so flat/ambiguous blocks keep the global motion.
// A block whose best match is imperfect (typically one
// straddling a motion boundary) subdivides quadtree-style
// down to 8x8 leaves, each re-estimated and gated on its
// own; exact blocks stay at the configured size. Each leaf
// is then rendered by warping both frames by v/2
// and blending with the permille weights. If the best mean
// absolute per-channel difference exceeds
// kFrameGenBlockMatchMaxMeanSad (occlusion, disocclusion or
// unrelated content: no credible correspondence), that block
// falls back to the plain global-translation blend; no pixel
// is invented beyond the two source frames. Frames too small
// for at least 2x2 blocks also use the global path wholesale.
// FrameMotionEstimation::global_translation selects the old
// global-only behaviour exactly (baseline / opt-out).
//
// The decided offset is in tile units and this contract does
// not know the caller's tile size, so the caller supplies it in
// pixels; a nonzero offset with a zero tile size fails closed
// rather than guessing a scale. Likewise every invalid input
// (null pixels, non-RGBA8 format, mismatched geometry, stride
// smaller than a row, weights not summing to 1000 permille,
// non-finite/oversized offset, output aliasing an input,
// or previous and current sharing (any overlapping part of)
// one buffer -- a single frame is not a bracketing pair --
// fails closed and leaves the output buffer untouched.

enum class FramePixelFormat : std::uint8_t {
    unknown = 0,
    rgba8,  // 4 bytes/pixel, R,G,B,A order, row-major
};

struct FrameImageView {
    const std::uint8_t* pixels = nullptr;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t stride_bytes = 0;  // >= width * 4
    FramePixelFormat format = FramePixelFormat::unknown;
};

struct FrameImageMutableView {
    std::uint8_t* pixels = nullptr;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t stride_bytes = 0;  // >= width * 4
    FramePixelFormat format = FramePixelFormat::unknown;
};

enum class FrameMotionEstimation : std::uint8_t {
    // Per-block SAD motion estimation with global fallback.
    block_matching = 0,
    // Legacy path: one global half-step translation only.
    global_translation,
};

// Block-matching defaults / bounds. A zero request field
// selects the default; nonzero values outside the bounds are
// rejected (invalid_argument) rather than clamped.
inline constexpr std::uint32_t kFrameGenDefaultBlockSizePixels = 16;
inline constexpr std::uint32_t kFrameGenMinBlockSizePixels = 8;
inline constexpr std::uint32_t kFrameGenMaxBlockSizePixels = 32;
inline constexpr std::uint32_t kFrameGenDefaultSearchRadiusPixels = 16;
inline constexpr std::uint32_t kFrameGenMaxSearchRadiusPixels = 32;
// Best-match quality gate: mean absolute per-channel (RGB)
// difference above this is not a credible correspondence.
inline constexpr float kFrameGenBlockMatchMaxMeanSad = 20.0f;

// Optional caller-owned diagnostics, written only on ok.
// blocks_total is 0 when the global path ran wholesale
// (global_translation mode or frame too small for 2x2 blocks).
struct FrameSynthesisStats {
    // Leaf blocks after quadtree subdivision.
    std::uint32_t blocks_total = 0;
    std::uint32_t blocks_matched = 0;   // warped by block vector
    std::uint32_t blocks_fallback = 0;  // global blend (bad match)
};

struct FrameSynthesisRequest {
    FrameImageView previous;
    FrameImageView current;
    FrameImageMutableView output;
    // Half-step camera offset in tiles (decision offset_*).
    float offset_x_tiles = 0.0f;
    float offset_y_tiles = 0.0f;
    // Caller tile size in pixels, to scale the offset. Required
    // nonzero on any axis whose offset is nonzero.
    std::uint32_t tile_width_pixels = 0;
    std::uint32_t tile_height_pixels = 0;
    // Blend weights; must each be <= 1000 and sum to 1000.
    std::uint32_t previous_weight_permille = 0;
    std::uint32_t current_weight_permille = 0;
    // Motion estimation for synthesis (see above). Defaults
    // keep existing callers working and get block matching.
    FrameMotionEstimation motion_estimation =
        FrameMotionEstimation::block_matching;
    std::uint32_t block_size_pixels = 0;     // 0 = default 16
    std::uint32_t search_radius_pixels = 0;  // 0 = default 16
    // Optional diagnostics out-param; must not alias any of
    // the three frame buffers.
    FrameSynthesisStats* stats = nullptr;
};

enum class FrameSynthesisResult : std::uint8_t {
    ok,
    invalid_argument,   // null pixels / zero geometry / bad stride
    invalid_format,     // not RGBA8
    geometry_mismatch,  // previous/current/output dims differ
    invalid_weights,    // permille weights do not sum to 1000
    invalid_offset,     // non-finite, oversized, or unscaled offset
    output_aliases_input,
    decision_blocked,   // decision did not authorize generation
};

// Synthesize the midway frame. On any result other than ok the
// output buffer is not written at all.
FrameSynthesisResult frame_generator_synthesize(
    const FrameSynthesisRequest& request) noexcept;

// Same, taking offset/weights from a decision. Fails closed
// with decision_blocked unless decision.generate is true.
FrameSynthesisResult frame_generator_synthesize(
    const FrameGeneratorDecision& decision,
    const FrameImageView& previous, const FrameImageView& current,
    const FrameImageMutableView& output,
    std::uint32_t tile_width_pixels,
    std::uint32_t tile_height_pixels) noexcept;

const char* frame_synthesis_result_string(
    FrameSynthesisResult result) noexcept;

}  // namespace pne::gcn8

#endif
