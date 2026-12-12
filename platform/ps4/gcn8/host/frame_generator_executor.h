#ifndef PNE_GCN8_FRAME_GENERATOR_EXECUTOR_H
#define PNE_GCN8_FRAME_GENERATOR_EXECUTOR_H

#include <cstdint>

#include "frame_generator_presentation.h"

namespace pne::gcn8 {

// Frame Generator synthesis executor: the step between the
// presentation gate and a generated frame existing in an owned
// surface. It executes ONLY the evidenced host synthesis
// (a2r10_synthesize_blocks) and only when every gate input is
// re-validated here -- a caller-supplied verdict is never
// trusted. It contains no flip/submit ABI itself: presentation
// is the plugin's substitute-next-flip hook
// (fg_substitute_flip.h). may_present_generated is true only
// when the gate authorized substitute mode with zero blockers
// (opt-in + executed substitution proof + complete evidence);
// midpoint mode and every blocked input keep the plain-flip
// fallback. Any doubt is a fallback with the generated
// surface untouched (synthesis itself is all-or-nothing).
//
// Fail-closed checks, in order:
// - presentation evidence re-evaluated: evidence_complete
//   required (midpoint: only
//   presentation_executor_unimplemented may remain, which this
//   executor does not clear; substitute: zero blockers);
// - coherent pixels for this pair (pixels_coherent, from
//   frame_capture_coherent_two_frames);
// - deadline: now must not be before the evidence clock, must
//   be <= fallback_decision_by_us and < generated_present_us,
//   so abandoning to plain flip is still possible;
// - synthesis cost: synthesis_cost_us must be calibrated
//   (nonzero) and now + cost must still be <=
//   generated_present_us, so the generated frame is ready
//   before its midpoint presentation instant;
// - stable cadence: >= 30 measured intervals with jitter
//   within 1/8 of the frame interval and <= 2000 us (the
//   own-flip planner's bounds); without it a midpoint flip
//   lands off-pace;
// - replay: same registration generation with a current
//   sequence <= the last synthesized one is rejected, so a
//   stale pair cannot be synthesized twice;
// - pair aliasing: the previous/current views must not
//   overlap -- the presentation gate proves distinct buffer
//   indices in the evidence structs, but the views handed
//   here are separate inputs, and synthesizing a buffer
//   against itself would count a self-blend as a generated
//   frame. Overlapping views fall back with the generated
//   surface untouched;
// - surface geometry must match the qualified identity
//   surface; aliasing/invalid views fail in synthesis.
// Synthesis is block-motion by default
// (a2r10_synthesize_blocks); global_translation keeps the
// exact legacy a2r10_synthesize path.

// Stable-cadence bounds for the midpoint (mirror the
// own-flip planner in own_flip_probe.h: >= 30 intervals,
// jitter within 1/8 of the frame interval and <= 2000 us).
inline constexpr std::uint32_t kFrameGenExecutorMinCadenceIntervals = 30;
inline constexpr std::uint64_t kFrameGenExecutorMaxCadenceJitterUs = 2000;

struct FrameGenExecutorState {
    std::uint64_t last_generation = 0;
    std::uint64_t last_current_sequence = 0;
    std::uint32_t synthesized_count = 0;
    std::uint32_t fallback_count = 0;
};

struct FrameGenExecutorInput {
    FrameGenPresentationInput presentation;
    bool pixels_coherent = false;
    A2R10ImageView previous;
    A2R10ImageView current;
    A2R10ImageMutableView generated;
    std::int32_t offset_x_pixels = 0;
    std::int32_t offset_y_pixels = 0;
    std::uint64_t now_us = 0;
    // Block-motion synthesis (v15): block_matching (default)
    // estimates one motion vector per block in native 10-bit
    // depth (a2r10_synthesize_blocks); global_translation
    // keeps the exact legacy a2r10_synthesize path.
    A2R10MotionEstimation motion_estimation =
        A2R10MotionEstimation::block_matching;
    std::uint32_t block_size_pixels = 0;     // 0 = default 16
    std::uint32_t search_radius_pixels = 0;  // 0 = default 16
    // Calibrated cost of synthesizing one generated frame.
    // 0 = uncalibrated: fail closed (fallback_cost_unproven),
    // mirroring frame_generator_evaluate's deadline rule.
    // The device caller must supply a measured cost; the
    // synthesis must still finish by generated_present_us.
    std::uint64_t synthesis_cost_us = 0;
    // Stable-cadence evidence for the midpoint (same bounds
    // as the own-flip planner: >= 30 intervals, jitter within
    // 1/8 of the frame interval and <= 2000 us). The
    // presentation gate's equal-halves pacing check is
    // necessary but not sufficient: one lucky pair can have
    // equal halves amid unstable cadence, and a midpoint
    // flip inside worse jitter lands visibly off-pace.
    // 0 intervals = no evidence: fail closed.
    std::uint32_t cadence_intervals = 0;
    std::uint64_t cadence_jitter_us = 0;
};

enum class FrameGenExecutorResult : std::uint8_t {
    // Generated frame synthesized into the owned surface.
    // NOT presented by this executor (it never submits a
    // flip); may_present_generated in the outcome says whether
    // the plugin may arm the substitute-next-flip hook.
    synthesized_not_presented,
    fallback_blocked,           // gate evidence incomplete
    fallback_pixels_unproven,   // no coherent pixel capture
    fallback_deadline,          // too late / stale clock
    fallback_replay,            // stale or repeated pair
    fallback_pair_aliased,      // previous/current views overlap
    fallback_invalid_surface,   // geometry != identity surface
    fallback_synthesis_failed,  // synthesis rejected the views
    fallback_cost_unproven,     // synthesis cost uncalibrated
    fallback_cadence_unstable,  // cadence evidence missing/unstable
};

struct FrameGenExecutorOutcome {
    FrameGenExecutorResult result =
        FrameGenExecutorResult::fallback_blocked;
    std::uint32_t blockers = 0;  // presentation blocker bits
    bool synthesized = false;
    // Gate verdict, propagated only on synthesis success.
    bool may_present_generated = false;
    bool fallback_plain_flip = true;
    // Block synthesis diagnostics (0/0/0 when the global
    // path ran or synthesis never ran).
    A2R10BlockStats stats{};
};

FrameGenExecutorOutcome frame_generator_executor_execute(
    FrameGenExecutorState* state,
    const FrameGenExecutorInput& input) noexcept;

const char* frame_gen_executor_result_string(
    FrameGenExecutorResult result) noexcept;

}  // namespace pne::gcn8

#endif
