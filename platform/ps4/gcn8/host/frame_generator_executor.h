#ifndef PNE_GCN8_FRAME_GENERATOR_EXECUTOR_H
#define PNE_GCN8_FRAME_GENERATOR_EXECUTOR_H

#include <cstdint>

#include "frame_generator_presentation.h"

namespace pne::gcn8 {

// Frame Generator synthesis executor: the step between the
// presentation gate and a generated frame existing in an owned
// surface. It executes ONLY the evidenced host synthesis
// (a2r10_synthesize) and only when every gate input is
// re-validated here -- a caller-supplied verdict is never
// trusted. It contains no flip/submit ABI and never presents:
// may_present_generated stays false and the plain-flip fallback
// stays in force until an own-flip executor is proven on
// device. Any doubt is a fallback with the generated surface
// untouched (synthesis itself is all-or-nothing).
//
// Fail-closed checks, in order:
// - presentation evidence re-evaluated: evidence_complete
//   required (only presentation_executor_unimplemented may
//   remain, which this executor does not clear);
// - coherent pixels for this pair (pixels_coherent, from
//   frame_capture_coherent_two_frames);
// - deadline: now must not be before the evidence clock, must
//   be <= fallback_decision_by_us and < generated_present_us,
//   so abandoning to plain flip is still possible;
// - replay: same registration generation with a current
//   sequence <= the last synthesized one is rejected, so a
//   stale pair cannot be synthesized twice;
// - surface geometry must match the qualified identity
//   surface; aliasing/invalid views fail in synthesis.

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
};

enum class FrameGenExecutorResult : std::uint8_t {
    // Generated frame synthesized into the owned surface.
    // NOT presented: no own-flip executor exists yet.
    synthesized_not_presented,
    fallback_blocked,           // gate evidence incomplete
    fallback_pixels_unproven,   // no coherent pixel capture
    fallback_deadline,          // too late / stale clock
    fallback_replay,            // stale or repeated pair
    fallback_invalid_surface,   // geometry != identity surface
    fallback_synthesis_failed,  // synthesis rejected the views
};

struct FrameGenExecutorOutcome {
    FrameGenExecutorResult result =
        FrameGenExecutorResult::fallback_blocked;
    std::uint32_t blockers = 0;  // presentation blocker bits
    bool synthesized = false;
    // Always false / true in this revision (see header).
    bool may_present_generated = false;
    bool fallback_plain_flip = true;
};

FrameGenExecutorOutcome frame_generator_executor_execute(
    FrameGenExecutorState* state,
    const FrameGenExecutorInput& input) noexcept;

const char* frame_gen_executor_result_string(
    FrameGenExecutorResult result) noexcept;

}  // namespace pne::gcn8

#endif
