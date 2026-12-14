#include "frame_generator_executor.h"

namespace pne::gcn8 {
namespace {

FrameGenExecutorOutcome fallback(FrameGenExecutorState* state,
                                 FrameGenExecutorResult result,
                                 std::uint32_t blockers) noexcept {
    if (state) ++state->fallback_count;
    FrameGenExecutorOutcome outcome;
    outcome.result = result;
    outcome.blockers = blockers;
    return outcome;
}

bool geometry_matches(const FrameGenPresentationInput& in,
                      const FrameGenExecutorInput& input) noexcept {
    const DisplaySurface& s = in.identity.surface;
    const auto view_ok = [&s](std::uint32_t w, std::uint32_t h,
                              std::uint32_t pitch) {
        // Pitch must match the qualified surface exactly, not
        // merely cover the width: the views are separate
        // inputs from the evidence, and synthesizing into a
        // generated view with a different pitch than scanout
        // reads scrambles every row after the first while
        // still counting as a generated frame.
        return w == s.width && h == s.height &&
               pitch == s.pitch;
    };
    return s.width > 0 && s.height > 0 &&
           view_ok(input.previous.width, input.previous.height,
                   input.previous.pitch_pixels) &&
           view_ok(input.current.width, input.current.height,
                   input.current.pitch_pixels) &&
           view_ok(input.generated.width, input.generated.height,
                   input.generated.pitch_pixels);
}

// Byte-range overlap of two A2R10 views (pitch*height*4
// bytes each, padding included: a conservative extent, so
// two genuinely distinct buffers never test as overlapping
// unless their declared ranges intersect). True when the
// byte count is unrepresentable: an overflowing view is
// invalid, never synthesizable.
bool view_byte_count(std::uint32_t pitch, std::uint32_t height,
                     std::uint64_t* out) noexcept {
    if (height != 0 &&
        pitch > UINT64_MAX / 4u / height)
        return false;
    *out = static_cast<std::uint64_t>(pitch) * height * 4u;
    return true;
}

bool views_overlap(const A2R10ImageView& a,
                   const A2R10ImageView& b) noexcept {
    std::uint64_t a_bytes = 0, b_bytes = 0;
    if (!view_byte_count(a.pitch_pixels, a.height, &a_bytes) ||
        !view_byte_count(b.pitch_pixels, b.height, &b_bytes))
        return true;
    const std::uint64_t a0 =
        static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(a.pixels));
    const std::uint64_t b0 =
        static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(b.pixels));
    if (a_bytes > ~std::uint64_t{0} - a0 ||
        b_bytes > ~std::uint64_t{0} - b0)
        return true;
    return a0 < b0 + b_bytes && b0 < a0 + a_bytes;
}

}  // namespace

FrameGenExecutorOutcome frame_generator_executor_execute(
    FrameGenExecutorState* state,
    const FrameGenExecutorInput& input) noexcept {
    const FrameGenPresentationInput& in = input.presentation;
    // Never trust a caller verdict: re-run the gate.
    const FrameGenPresentationVerdict verdict =
        frame_generator_presentation_evaluate(in);
    if (!state)
        return fallback(nullptr,
                        FrameGenExecutorResult::fallback_blocked,
                        verdict.blockers);
    if (!verdict.evidence_complete)
        return fallback(state,
                        FrameGenExecutorResult::fallback_blocked,
                        verdict.blockers);
    if (!input.pixels_coherent)
        return fallback(
            state, FrameGenExecutorResult::fallback_pixels_unproven,
            verdict.blockers |
                frame_gen_presentation_blocker_bit(
                    FrameGenPresentationBlocker::
                        coherent_two_frame_capture_missing));
    if (input.now_us < in.own_flip.now_us ||
        input.now_us > in.fallback.fallback_decision_by_us ||
        input.now_us >= in.own_flip.generated_present_us)
        return fallback(state,
                        FrameGenExecutorResult::fallback_deadline,
                        verdict.blockers);
    // Deadline with cost: an uncalibrated cost never
    // authorizes synthesis, and a calibrated cost that does
    // not fit before the midpoint presentation instant is a
    // deadline miss (plain flip stays possible instead).
    if (input.synthesis_cost_us == 0)
        return fallback(
            state,
            FrameGenExecutorResult::fallback_cost_unproven,
            verdict.blockers);
    // Substitute mode must finish synthesis by the arm
    // deadline (fallback_decision_by_us): content armed after
    // the next game flip has passed cannot take its slot, even
    // if it would finish before the generated present instant.
    const std::uint64_t synthesis_deadline =
        in.mode == FrameGenPresentationMode::substitute_next_flip
            ? in.fallback.fallback_decision_by_us
            : in.own_flip.generated_present_us;
    if (input.synthesis_cost_us >
        synthesis_deadline - input.now_us)
        return fallback(state,
                        FrameGenExecutorResult::fallback_deadline,
                        verdict.blockers);
    // Stable cadence: the presentation gate's equal-halves
    // pacing proves one pair, not the flip stream. Same
    // bounds as the own-flip planner; no evidence (0
    // intervals) fails closed.
    const std::uint64_t frame_interval_us =
        in.decision.frame_interval_us;
    if (input.cadence_intervals <
            kFrameGenExecutorMinCadenceIntervals ||
        frame_interval_us == 0 ||
        input.cadence_jitter_us > frame_interval_us / 8 ||
        input.cadence_jitter_us >
            kFrameGenExecutorMaxCadenceJitterUs)
        return fallback(
            state,
            FrameGenExecutorResult::fallback_cadence_unstable,
            verdict.blockers);
    const std::uint64_t generation =
        in.identity.registration_generation;
    // Replay and stale registration: an older generation
    // than the last synthesized one describes buffers that
    // no longer exist, and accepting it also reset the
    // replay sequence so the newer pair could synthesize
    // twice.
    if ((state->last_generation &&
         generation < state->last_generation) ||
        (generation == state->last_generation &&
         in.capture.current.sequence <=
             state->last_current_sequence))
        return fallback(state,
                        FrameGenExecutorResult::fallback_replay,
                        verdict.blockers);
    if (!geometry_matches(in, input))
        return fallback(
            state,
            FrameGenExecutorResult::fallback_invalid_surface,
            verdict.blockers);
    // The evidence structs prove distinct buffer indices,
    // but the views are separate inputs: a previous/current
    // pair that overlaps is one buffer, not two frames, and
    // synthesizing it would count a self-blend as generated.
    if (views_overlap(input.previous, input.current))
        return fallback(
            state,
            FrameGenExecutorResult::fallback_pair_aliased,
            verdict.blockers);

    A2R10BlockStats stats;
    A2R10Result synth;
    if (input.motion_estimation ==
        A2R10MotionEstimation::global_translation) {
        synth = a2r10_synthesize(
            input.previous, input.current, input.generated,
            input.offset_x_pixels, input.offset_y_pixels,
            in.decision.previous_weight_permille,
            in.decision.current_weight_permille);
    } else {
        const A2R10BlockSynthesisRequest block_request{
            input.previous,
            input.current,
            input.generated,
            input.offset_x_pixels,
            input.offset_y_pixels,
            in.decision.previous_weight_permille,
            in.decision.current_weight_permille,
            input.motion_estimation,
            input.block_size_pixels,
            input.search_radius_pixels,
            &stats};
        synth = a2r10_synthesize_blocks(block_request);
    }
    if (synth != A2R10Result::ok)
        return fallback(
            state,
            FrameGenExecutorResult::fallback_synthesis_failed,
            verdict.blockers);

    state->last_generation = generation;
    state->last_current_sequence = in.capture.current.sequence;
    ++state->synthesized_count;
    FrameGenExecutorOutcome outcome;
    outcome.result =
        FrameGenExecutorResult::synthesized_not_presented;
    outcome.blockers = verdict.blockers;
    outcome.synthesized = true;
    outcome.stats = stats;
    // Presentation authorization comes only from the gate:
    // substitute mode with zero blockers (opt-in + executed
    // substitution proof + complete evidence). Midpoint and
    // every blocked input keep the plain-flip fallback. The
    // plugin still performs the actual substitution at the
    // next game flip; this outcome authorizes arming it.
    outcome.may_present_generated = verdict.may_present_generated;
    outcome.fallback_plain_flip = verdict.fallback_plain_flip;
    return outcome;
}

const char* frame_gen_executor_result_string(
    FrameGenExecutorResult result) noexcept {
    switch (result) {
        case FrameGenExecutorResult::synthesized_not_presented:
            return "synthesized_not_presented";
        case FrameGenExecutorResult::fallback_blocked:
            return "fallback_blocked";
        case FrameGenExecutorResult::fallback_pixels_unproven:
            return "fallback_pixels_unproven";
        case FrameGenExecutorResult::fallback_deadline:
            return "fallback_deadline";
        case FrameGenExecutorResult::fallback_replay:
            return "fallback_replay";
        case FrameGenExecutorResult::fallback_pair_aliased:
            return "fallback_pair_aliased";
        case FrameGenExecutorResult::fallback_invalid_surface:
            return "fallback_invalid_surface";
        case FrameGenExecutorResult::fallback_synthesis_failed:
            return "fallback_synthesis_failed";
        case FrameGenExecutorResult::fallback_cost_unproven:
            return "fallback_cost_unproven";
        case FrameGenExecutorResult::fallback_cadence_unstable:
            return "fallback_cadence_unstable";
    }
    return "unknown";
}

}  // namespace pne::gcn8
