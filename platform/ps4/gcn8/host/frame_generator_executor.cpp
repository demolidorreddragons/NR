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
        return w == static_cast<std::uint32_t>(s.width) &&
               h == static_cast<std::uint32_t>(s.height) &&
               pitch >= w;
    };
    return s.width > 0 && s.height > 0 &&
           view_ok(input.previous.width, input.previous.height,
                   input.previous.pitch_pixels) &&
           view_ok(input.current.width, input.current.height,
                   input.current.pitch_pixels) &&
           view_ok(input.generated.width, input.generated.height,
                   input.generated.pitch_pixels);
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
    const std::uint64_t generation =
        in.identity.registration_generation;
    if (generation == state->last_generation &&
        in.capture.current.sequence <=
            state->last_current_sequence)
        return fallback(state,
                        FrameGenExecutorResult::fallback_replay,
                        verdict.blockers);
    if (!geometry_matches(in, input))
        return fallback(
            state,
            FrameGenExecutorResult::fallback_invalid_surface,
            verdict.blockers);

    const A2R10Result synth = a2r10_synthesize(
        input.previous, input.current, input.generated,
        input.offset_x_pixels, input.offset_y_pixels,
        in.decision.previous_weight_permille,
        in.decision.current_weight_permille);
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
    // Presentation is still not authorized: no own-flip
    // executor/ABI exists in this revision.
    outcome.may_present_generated = false;
    outcome.fallback_plain_flip = true;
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
        case FrameGenExecutorResult::fallback_invalid_surface:
            return "fallback_invalid_surface";
        case FrameGenExecutorResult::fallback_synthesis_failed:
            return "fallback_synthesis_failed";
    }
    return "unknown";
}

}  // namespace pne::gcn8
