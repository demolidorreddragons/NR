// Frame Generator presentation contract: fail-closed gate
// (named blockers, plain-flip fallback; midpoint never
// authorizes, substitute-next-flip only with opt-in +
// executed proof + complete evidence) plus the A2R10G10B10
// reference conversion/synthesis.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#include "frame_generator_presentation.h"

using namespace pne::gcn8;

namespace {

constexpr std::uint32_t bit(FrameGenPresentationBlocker b) {
    return frame_gen_presentation_blocker_bit(b);
}

// Fully consistent (hypothetical, host-fabricated) evidence:
// proves the gate's arithmetic, NOT that any of this exists on
// device. In midpoint mode even this must not authorize
// presentation.
FrameGenPresentationInput complete_input() {
    FrameGenPresentationInput in;
    in.decision.generate = true;
    in.decision.plain_flip = false;
    in.decision.previous_weight_permille = 500;
    in.decision.current_weight_permille = 500;
    in.decision.frame_interval_us = 33332;
    in.decision.presentation_interval_us = 16666;

    // Evidenced real surface: 3840x2160 pitch 3840 tiling=0.
    const DisplaySurface surface{
        static_cast<std::int32_t>(0x88000000u), 0, 3840, 2160, 3840};
    in.identity.scanout_identity_proven = true;
    in.identity.layout_proven = true;
    in.identity.layout = DisplayGpuMode::neo;
    in.identity.registration_generation = 7;
    in.identity.registered_buffer_count = 3;
    in.identity.display_buffer_index = 1;
    in.identity.surface = surface;

    in.capture.previous.capture_complete = true;
    in.capture.previous.coherent = true;
    in.capture.previous.sequence = 41;
    in.capture.previous.timestamp_us = 1000000;
    in.capture.previous.buffer_index = 0;
    in.capture.previous.registration_generation = 7;
    in.capture.previous.surface = surface;
    in.capture.current.capture_complete = true;
    in.capture.current.coherent = true;
    in.capture.current.sequence = 42;
    in.capture.current.timestamp_us = 1033332;
    in.capture.current.buffer_index = 1;
    in.capture.current.registration_generation = 7;
    in.capture.current.surface = surface;

    in.generated_surface.owned = true;
    in.generated_surface.buffer_index = 3;  // outside game's 0..2
    in.generated_surface.registration_generation = 7;
    in.generated_surface.surface = surface;

    in.own_flip.flip_proven = true;
    in.own_flip.pacing_proven = true;
    in.own_flip.proof_generation = 7;
    in.own_flip.now_us = 1034000;
    in.own_flip.previous_present_us = 1033332;
    in.own_flip.generated_present_us = 1033332 + 16666;
    in.own_flip.current_present_us = 1033332 + 33332;

    in.fallback.plain_flip_fallback_proven = true;
    in.fallback.proof_generation = 7;
    in.fallback.fallback_decision_by_us =
        in.own_flip.generated_present_us;
    return in;
}

void expect_only_blocker(const FrameGenPresentationInput& in,
                         FrameGenPresentationBlocker blocker) {
    const auto v = frame_generator_presentation_evaluate(in);
    assert(!v.may_present_generated && v.fallback_plain_flip);
    assert(v.action ==
           FrameGenPresentationAction::fallback_plain_flip);
    assert(!v.evidence_complete);
    assert(v.blockers ==
           (bit(blocker) |
            bit(FrameGenPresentationBlocker::
                    presentation_executor_unimplemented)));
}

}  // namespace

int main() {
    // Default (today's reality): every blocker named, fallback.
    {
        const auto v = frame_generator_presentation_evaluate(
            FrameGenPresentationInput{});
        assert(!v.may_present_generated && v.fallback_plain_flip);
        assert(!v.evidence_complete);
        assert(v.blockers ==
               (bit(FrameGenPresentationBlocker::
                        display_identity_unproven) |
                bit(FrameGenPresentationBlocker::
                        display_surface_unqualified) |
                bit(FrameGenPresentationBlocker::
                        coherent_two_frame_capture_missing) |
                bit(FrameGenPresentationBlocker::
                        generated_surface_missing) |
                bit(FrameGenPresentationBlocker::own_flip_unproven) |
                bit(FrameGenPresentationBlocker::own_pacing_unproven) |
                bit(FrameGenPresentationBlocker::fallback_unproven) |
                bit(FrameGenPresentationBlocker::fg_decision_blocked) |
                bit(FrameGenPresentationBlocker::
                        presentation_executor_unimplemented)));
        assert(v.primary_blocker ==
               FrameGenPresentationBlocker::display_identity_unproven);
    }

    // Complete consistent evidence: only the executor blocker
    // remains, and presentation is STILL not authorized (no
    // flip/submit ABI exists to execute it).
    {
        const auto v = frame_generator_presentation_evaluate(
            complete_input());
        assert(v.evidence_complete);
        assert(!v.may_present_generated && v.fallback_plain_flip);
        assert(v.blockers ==
               bit(FrameGenPresentationBlocker::
                       presentation_executor_unimplemented));
        assert(v.primary_blocker ==
               FrameGenPresentationBlocker::
                   presentation_executor_unimplemented);
    }

    // Substitute-next-flip mode: complete evidence + opt-in +
    // executed substitution proof authorizes presentation
    // (may_present_generated is not structural). Timeline:
    // generated takes the current slot, real half an interval
    // later. Host-fabricated proof: arithmetic only, no such
    // proof exists on device yet.
    {
        auto in = complete_input();
        in.mode = FrameGenPresentationMode::substitute_next_flip;
        in.own_flip.generated_present_us =
            in.own_flip.previous_present_us + 33332;
        in.own_flip.current_present_us =
            in.own_flip.generated_present_us + 16666;
        in.fallback.fallback_decision_by_us =
            in.own_flip.generated_present_us;
        in.substitute.opt_in = true;
        in.substitute.executed_proven = true;
        in.substitute.pacing_proven = true;
        in.substitute.real_flip_after_proven = true;
        in.substitute.proof_generation = 7;
        in.substitute.substituted_real_index = 1;
        const auto v = frame_generator_presentation_evaluate(in);
        assert(v.evidence_complete && v.blockers == 0);
        assert(v.may_present_generated && !v.fallback_plain_flip);
        assert(v.action == FrameGenPresentationAction::
                               present_generated_substitute_next_flip);
        assert(v.primary_blocker ==
               FrameGenPresentationBlocker::none);

        // Opt-in off (the default) blocks by name.
        auto no_opt = in;
        no_opt.substitute.opt_in = false;
        const auto v2 =
            frame_generator_presentation_evaluate(no_opt);
        assert(!v2.may_present_generated && v2.fallback_plain_flip);
        assert(v2.blockers ==
               bit(FrameGenPresentationBlocker::
                       substitute_opt_in_missing));

        // No executed proof blocks by name.
        auto no_proof = in;
        no_proof.substitute.executed_proven = false;
        const auto v3 =
            frame_generator_presentation_evaluate(no_proof);
        assert(!v3.may_present_generated);
        assert(v3.blockers ==
               bit(FrameGenPresentationBlocker::substitute_unproven));

        // Stale-generation proof cannot combine into a pass.
        auto stale = in;
        stale.substitute.proof_generation = 6;
        const auto v4 =
            frame_generator_presentation_evaluate(stale);
        assert(!v4.may_present_generated);
        assert(v4.blockers &
               bit(FrameGenPresentationBlocker::substitute_unproven));

        // Midpoint timeline in substitute mode fails pacing:
        // generated halfway is not the substituted slot.
        auto midpoint_timeline = in;
        midpoint_timeline.own_flip.generated_present_us =
            midpoint_timeline.own_flip.previous_present_us + 16666;
        midpoint_timeline.own_flip.current_present_us =
            midpoint_timeline.own_flip.generated_present_us + 16666;
        midpoint_timeline.fallback.fallback_decision_by_us =
            midpoint_timeline.own_flip.generated_present_us;
        const auto v5 = frame_generator_presentation_evaluate(
            midpoint_timeline);
        assert(!v5.may_present_generated);
        assert(v5.blockers ==
               bit(FrameGenPresentationBlocker::own_pacing_unproven));

        // Pacing tolerance: vsync-quantised presents within
        // 1/8 interval of the slot still close; beyond it
        // blocks. One-frame-delayed pipeline timeline
        // (gen(N-2,N-1) two intervals after previous) closes.
        auto jittered = in;
        jittered.own_flip.generated_present_us += 2000;
        jittered.own_flip.current_present_us += 2000;
        jittered.fallback.fallback_decision_by_us =
            jittered.own_flip.generated_present_us;
        assert(frame_generator_presentation_evaluate(jittered)
                   .may_present_generated);
        auto off_pace = in;
        off_pace.own_flip.current_present_us += 8000;
        const auto v_off =
            frame_generator_presentation_evaluate(off_pace);
        assert(!v_off.may_present_generated);
        assert(v_off.blockers ==
               bit(FrameGenPresentationBlocker::own_pacing_unproven));
        auto pipeline = in;
        pipeline.own_flip.generated_present_us =
            pipeline.own_flip.previous_present_us + 2 * 33332;
        pipeline.own_flip.current_present_us =
            pipeline.own_flip.generated_present_us + 16666;
        pipeline.fallback.fallback_decision_by_us =
            pipeline.own_flip.previous_present_us + 33332;
        assert(frame_generator_presentation_evaluate(pipeline)
                   .may_present_generated);

        // Same evidence in midpoint mode still never presents.
        auto midpoint = in;
        midpoint.mode = FrameGenPresentationMode::midpoint;
        const auto v6 =
            frame_generator_presentation_evaluate(midpoint);
        assert(!v6.may_present_generated && v6.fallback_plain_flip);
    }

    // Nonzero registration start: absolute indices judged
    // against [start, start+count), not 0..count-1. Same
    // complete evidence shifted by +3 still authorizes in
    // substitute mode; an index below start blocks.
    {
        auto in = complete_input();
        in.mode = FrameGenPresentationMode::substitute_next_flip;
        in.substitute.opt_in = true;
        in.substitute.executed_proven = true;
        in.substitute.pacing_proven = true;
        in.substitute.real_flip_after_proven = true;
        in.substitute.proof_generation = 7;
        in.identity.registered_start_index = 3;
        in.identity.display_buffer_index = 4;
        in.capture.previous.buffer_index = 3;
        in.capture.current.buffer_index = 4;
        in.generated_surface.buffer_index = 6;
        in.substitute.substituted_real_index = 4;
        in.own_flip.previous_present_us = 1000000;
        in.own_flip.generated_present_us = 1066664;
        in.own_flip.current_present_us = 1083330;
        in.fallback.fallback_decision_by_us = 1066664;
        const auto v = frame_generator_presentation_evaluate(in);
        assert(v.may_present_generated && v.blockers == 0);
        in.capture.previous.buffer_index = 2;  // below start
        const auto bad =
            frame_generator_presentation_evaluate(in);
        assert(!bad.may_present_generated);
        assert(bad.blockers &
               bit(FrameGenPresentationBlocker::
                       coherent_two_frame_capture_missing));
    }

    // Each named blocker, isolated from complete evidence.
    {
        auto in = complete_input();
        in.identity.scanout_identity_proven = false;
        expect_only_blocker(
            in, FrameGenPresentationBlocker::display_identity_unproven);
    }
    {
        auto in = complete_input();
        in.identity.display_buffer_index = 3;  // out of 0..2
        // The generated index is exactly start+count = 3, so
        // an out-of-range display index there also collides
        // with the generated surface: both blockers fire.
        const auto v = frame_generator_presentation_evaluate(in);
        assert(!v.may_present_generated && !v.evidence_complete);
        assert(v.blockers &
               bit(FrameGenPresentationBlocker::
                       display_identity_unproven));
        assert(v.blockers &
               bit(FrameGenPresentationBlocker::
                       generated_surface_missing));
    }
    {
        // Generated index beyond start+count is not the
        // qualified owned surface the substitute hook arms.
        auto in = complete_input();
        in.generated_surface.buffer_index = 4;
        expect_only_blocker(
            in, FrameGenPresentationBlocker::generated_surface_missing);
    }
    {
        auto in = complete_input();
        // A8R8G8B8 everywhere: qualified for overlay, not FG.
        const std::int32_t fmt =
            static_cast<std::int32_t>(0x80000000u);
        in.identity.surface.pixel_format = fmt;
        in.capture.previous.surface.pixel_format = fmt;
        in.capture.current.surface.pixel_format = fmt;
        in.generated_surface.surface.pixel_format = fmt;
        expect_only_blocker(
            in,
            FrameGenPresentationBlocker::display_surface_unqualified);
    }
    {
        auto in = complete_input();
        in.capture.current.buffer_index =
            in.capture.previous.buffer_index;  // same buffer twice
        // Keep generated distinct from both to isolate capture.
        expect_only_blocker(
            in, FrameGenPresentationBlocker::
                    coherent_two_frame_capture_missing);
    }
    {
        auto in = complete_input();
        in.capture.current.sequence = 44;  // gap: not consecutive
        expect_only_blocker(
            in, FrameGenPresentationBlocker::
                    coherent_two_frame_capture_missing);
    }
    {
        auto in = complete_input();
        in.capture.current.coherent = false;  // torn capture
        expect_only_blocker(
            in, FrameGenPresentationBlocker::
                    coherent_two_frame_capture_missing);
    }
    {
        auto in = complete_input();
        in.capture.current.registration_generation = 6;  // stale
        expect_only_blocker(
            in, FrameGenPresentationBlocker::
                    coherent_two_frame_capture_missing);
    }
    {
        auto in = complete_input();
        in.capture.current.timestamp_us =
            in.capture.previous.timestamp_us + 200000;  // 5 FPS
        expect_only_blocker(
            in, FrameGenPresentationBlocker::
                    coherent_two_frame_capture_missing);
    }
    {
        auto in = complete_input();
        in.generated_surface.buffer_index = 1;  // game's buffer
        expect_only_blocker(
            in, FrameGenPresentationBlocker::generated_surface_missing);
    }
    {
        // Third registered buffer (index 2 of 0..2): distinct
        // from display/capture, but game-owned -- not an owned
        // generated surface.
        auto in = complete_input();
        in.generated_surface.buffer_index = 2;
        expect_only_blocker(
            in, FrameGenPresentationBlocker::generated_surface_missing);
    }
    {
        // Capture interval != decision interval: stale pair.
        auto in = complete_input();
        in.capture.current.timestamp_us += 1000;
        expect_only_blocker(
            in, FrameGenPresentationBlocker::
                    coherent_two_frame_capture_missing);
    }
    {
        auto in = complete_input();
        in.generated_surface.owned = false;
        expect_only_blocker(
            in, FrameGenPresentationBlocker::generated_surface_missing);
    }
    {
        auto in = complete_input();
        in.own_flip.flip_proven = false;
        expect_only_blocker(
            in, FrameGenPresentationBlocker::own_flip_unproven);
    }
    {
        auto in = complete_input();
        // Generated not halfway: pacing arithmetic fails.
        in.own_flip.generated_present_us += 8000;
        in.fallback.fallback_decision_by_us =
            in.own_flip.generated_present_us;
        expect_only_blocker(
            in, FrameGenPresentationBlocker::own_pacing_unproven);
    }
    {
        auto in = complete_input();
        in.own_flip.now_us = in.own_flip.generated_present_us + 1;
        in.fallback.fallback_decision_by_us = in.own_flip.now_us;
        // Deadline past also breaks fallback decidability.
        const auto v = frame_generator_presentation_evaluate(in);
        assert(v.blockers &
               bit(FrameGenPresentationBlocker::own_pacing_unproven));
        assert(!v.may_present_generated && v.fallback_plain_flip);
    }
    {
        auto in = complete_input();
        in.fallback.plain_flip_fallback_proven = false;
        expect_only_blocker(
            in, FrameGenPresentationBlocker::fallback_unproven);
    }
    {
        auto in = complete_input();
        in.fallback.fallback_decision_by_us =
            in.own_flip.generated_present_us + 1;  // too late
        expect_only_blocker(
            in, FrameGenPresentationBlocker::fallback_unproven);
    }
    // Copy weights never count as generated: 1000/0 and
    // 0/1000 reproduce one real frame exactly, 999/1 is a
    // near-copy, and any non-midpoint split mislabels the
    // presented phase. Only exact 500/500 closes.
    for (const auto weights :
         {std::pair{1000u, 0u}, std::pair{0u, 1000u},
          std::pair{999u, 1u}, std::pair{250u, 750u}}) {
        auto in = complete_input();
        in.decision.previous_weight_permille = weights.first;
        in.decision.current_weight_permille = weights.second;
        expect_only_blocker(
            in, FrameGenPresentationBlocker::fg_decision_blocked);
    }
    {
        auto in = complete_input();
        in.decision.generate = false;
        in.decision.plain_flip = true;
        in.decision.presentation_interval_us = 16666;
        expect_only_blocker(
            in, FrameGenPresentationBlocker::fg_decision_blocked);
    }

    // Blocker strings: distinct, non-empty.
    {
        const FrameGenPresentationBlocker all[] = {
            FrameGenPresentationBlocker::display_identity_unproven,
            FrameGenPresentationBlocker::display_surface_unqualified,
            FrameGenPresentationBlocker::
                coherent_two_frame_capture_missing,
            FrameGenPresentationBlocker::generated_surface_missing,
            FrameGenPresentationBlocker::own_flip_unproven,
            FrameGenPresentationBlocker::own_pacing_unproven,
            FrameGenPresentationBlocker::fallback_unproven,
            FrameGenPresentationBlocker::fg_decision_blocked,
            FrameGenPresentationBlocker::
                presentation_executor_unimplemented,
            FrameGenPresentationBlocker::substitute_opt_in_missing,
            FrameGenPresentationBlocker::substitute_unproven,
        };
        for (const auto b : all) {
            const char* s = frame_gen_presentation_blocker_string(b);
            assert(s && s[0] && std::strcmp(s, "unknown") != 0);
        }
    }

    // ---- Flip identity correlation (device sequence) ----------
    {
        // Real burst, build 8e79b8e, 2026-12-10: submitted
        // 0/1/2 rotating, arg 3037..3066, pending=3, mode=1,
        // current==submitted except arg=3058 (one-step skew, current ahead).
        std::vector<FrameGenFlipStatusSample> seq;
        for (int i = 0; i < 30; ++i) {
            FrameGenFlipStatusSample s;
            s.status_result = 0;
            s.submitted_index = i % 3;
            s.current_buffer = s.submitted_index;
            s.flip_arg = 3037 + i;
            s.num_flip_pending = 3;
            s.flip_mode = 1;
            seq.push_back(s);
        }
        seq[21].current_buffer = 1;  // arg=3058, submitted=0
        const auto id =
            frame_gen_flip_identity_evaluate(seq.data(), seq.size(), 3);
        assert(id.correlated && id.samples == 30);
        assert(id.matches == 29 && id.skew_mismatches == 1);
        assert(id.invalid_samples == 0);

        // Correlation clears no blocker by itself: plan over
        // default input still falls back with identity named.
        const auto plan = frame_generator_presentation_plan(
            FrameGenPresentationInput{}, seq.data(), seq.size(), 3);
        assert(plan.identity.correlated);
        assert(!plan.verdict.may_present_generated);
        assert(plan.verdict.fallback_plain_flip);
        assert(plan.verdict.blockers &
               bit(FrameGenPresentationBlocker::
                       display_identity_unproven));

        // Fail-closed variants.
        assert(!frame_gen_flip_identity_evaluate(seq.data(), 29, 3)
                    .correlated);  // too few
        assert(!frame_gen_flip_identity_evaluate(nullptr, 30, 3)
                    .correlated);
        assert(!frame_gen_flip_identity_evaluate(seq.data(), 30, 1)
                    .correlated);
        assert(!frame_gen_flip_identity_evaluate(
                    seq.data(), 30, 0x80000000u)
                    .correlated);  // count overflow fails closed
        auto bad = seq;
        bad[10].flip_arg += 1;  // arg gap
        assert(!frame_gen_flip_identity_evaluate(bad.data(), 30, 3)
                    .correlated);
        bad = seq;
        bad[10].submitted_index = 0;  // rotation break
        bad[10].current_buffer = 0;
        assert(!frame_gen_flip_identity_evaluate(bad.data(), 30, 3)
                    .correlated);
        bad = seq;
        bad[10].current_buffer = 3;  // outside the rotation
        assert(!frame_gen_flip_identity_evaluate(bad.data(), 30, 3)
                    .correlated);
        bad = seq;
        bad[10].status_result = -1;
        assert(!frame_gen_flip_identity_evaluate(bad.data(), 30, 3)
                    .correlated);
        bad = seq;
        bad[10].num_flip_pending = 4;  // beyond buffer count
        assert(!frame_gen_flip_identity_evaluate(bad.data(), 30, 3)
                    .correlated);
        bad = seq;
        for (int i = 0; i < 30; i += 3)
            bad[i].current_buffer = (bad[i].submitted_index + 2) % 3;
        // Repeated skew beyond one-in-ten is not correlation.
        assert(!frame_gen_flip_identity_evaluate(bad.data(), 30, 3)
                    .correlated);
    }

    // ---- A2R10G10B10 pack/unpack + conversion ------------------
    {
        std::uint32_t packed = 0xdeadbeefu;
        assert(a2r10_pack(A2R10Pixel{3, 1023, 0, 512}, &packed));
        assert(packed == (3u << 30 | 1023u << 20 | 512u));
        const A2R10Pixel px = a2r10_unpack(packed);
        assert(px.alpha2 == 3 && px.r10 == 1023 && px.g10 == 0 &&
               px.b10 == 512);
        packed = 0xdeadbeefu;
        assert(!a2r10_pack(A2R10Pixel{4, 0, 0, 0}, &packed));
        assert(!a2r10_pack(A2R10Pixel{0, 1024, 0, 0}, &packed));
        assert(packed == 0xdeadbeefu);  // untouched on failure
        assert(!a2r10_pack(A2R10Pixel{}, nullptr));
    }
    // RGB round-trips exactly for all 256 values; alpha levels.
    for (int v = 0; v < 256; ++v) {
        std::uint8_t r = 0, g = 0, b = 0, a = 0;
        a2r10_to_rgba8(a2r10_from_rgba8(
                           static_cast<std::uint8_t>(v),
                           static_cast<std::uint8_t>(255 - v),
                           static_cast<std::uint8_t>(v), 255),
                       &r, &g, &b, &a);
        assert(r == v && g == 255 - v && b == v && a == 255);
    }
    for (int level = 0; level < 4; ++level) {
        std::uint8_t r = 0, g = 0, b = 0, a = 0;
        a2r10_to_rgba8(a2r10_from_rgba8(
                           0, 0, 0,
                           static_cast<std::uint8_t>(level * 85)),
                       &r, &g, &b, &a);
        assert(a == level * 85);
    }
    // Matches the overlay's evidenced pack for opaque pixels.
    assert(a2r10_from_rgba8(255, 0, 0, 255) ==
           display_pack_pixel(
               static_cast<std::int32_t>(0x88000000u), 0xff0000ffu));

    // Whole-image conversion with pitch padding untouched.
    {
        std::vector<std::uint8_t> rgba(4 * 2 * 4, 0);
        for (std::size_t i = 0; i < 8; ++i) {
            rgba[i * 4] = static_cast<std::uint8_t>(i * 30);
            rgba[i * 4 + 1] = static_cast<std::uint8_t>(200 - i * 20);
            rgba[i * 4 + 2] = 77;
            rgba[i * 4 + 3] = 255;
        }
        std::vector<std::uint32_t> packed(6 * 2, 0xdeadbeefu);
        const FrameImageView src{rgba.data(), 4, 2, 16,
                                 FramePixelFormat::rgba8};
        const A2R10ImageMutableView dst{packed.data(), 4, 2, 6};
        assert(a2r10_convert_from_rgba8(src, dst) ==
               A2R10Result::ok);
        assert(packed[4] == 0xdeadbeefu && packed[5] == 0xdeadbeefu);
        std::vector<std::uint8_t> back(4 * 2 * 4, 0);
        const A2R10ImageView psrc{packed.data(), 4, 2, 6};
        const FrameImageMutableView bdst{back.data(), 4, 2, 16,
                                         FramePixelFormat::rgba8};
        assert(a2r10_convert_to_rgba8(psrc, bdst) ==
               A2R10Result::ok);
        assert(back == rgba);
        // Fail-closed: bad format / geometry / alias, untouched.
        std::vector<std::uint32_t> guard(6 * 2, 0x12345678u);
        const A2R10ImageMutableView gdst{guard.data(), 4, 2, 6};
        FrameImageView bad = src;
        bad.format = FramePixelFormat::unknown;
        assert(a2r10_convert_from_rgba8(bad, gdst) ==
               A2R10Result::invalid_format);
        bad = src;
        bad.width = 3;
        bad.stride_bytes = 12;
        assert(a2r10_convert_from_rgba8(bad, gdst) ==
               A2R10Result::geometry_mismatch);
        for (const std::uint32_t v : guard) assert(v == 0x12345678u);
        const A2R10ImageMutableView alias{
            reinterpret_cast<std::uint32_t*>(rgba.data()), 4, 2, 4};
        assert(a2r10_convert_from_rgba8(src, alias) ==
               A2R10Result::output_aliases_input);
    }

    // ---- A2R10 synthesis reference -----------------------------
    {
        // 4x1: previous black alpha0, current white alpha3.
        std::vector<std::uint32_t> prev(4, 0u);
        std::vector<std::uint32_t> curr(
            4, 3u << 30 | 1023u << 20 | 1023u << 10 | 1023u);
        std::vector<std::uint32_t> out(4, 0xdeadbeefu);
        const A2R10ImageView pv{prev.data(), 4, 1, 4};
        const A2R10ImageView cv{curr.data(), 4, 1, 4};
        const A2R10ImageMutableView ov{out.data(), 4, 1, 4};
        assert(a2r10_synthesize(pv, cv, ov, 0, 0, 500, 500) ==
               A2R10Result::ok);
        // (0*500 + 1023*500 + 500)/1000 = 512; alpha (3*500+500)/1000=2.
        const A2R10Pixel mid = a2r10_unpack(out[0]);
        assert(mid.r10 == 512 && mid.g10 == 512 && mid.b10 == 512 &&
               mid.alpha2 == 2);
        // Full previous weight reproduces previous exactly.
        assert(a2r10_synthesize(pv, cv, ov, 0, 0, 1000, 0) ==
               A2R10Result::ok);
        assert(out[0] == 0u);
    }
    {
        // Warp: offset +1 reads previous at x+1, current at x-1
        // (edge-clamped), so a 1px-shifted ramp interpolates to
        // the unshifted ramp at full previous... verified via
        // distinct markers instead: prev = [0,100,200,300] in
        // r10, curr = same; offset 1, weights 1000/0 gives
        // [100,200,300,300] (clamped right edge).
        std::vector<std::uint32_t> frame(4, 0);
        for (std::uint32_t i = 0; i < 4; ++i) {
            std::uint32_t p = 0;
            assert(a2r10_pack(
                A2R10Pixel{3, static_cast<std::uint16_t>(i * 100), 0,
                           0},
                &p));
            frame[i] = p;
        }
        // Distinct buffers, identical content: the warp math
        // is verified per side, and the same buffer twice is
        // not a pair (see the aliasing rejection below).
        std::vector<std::uint32_t> frame2 = frame;
        std::vector<std::uint32_t> out(4, 0);
        const A2R10ImageView fv{frame.data(), 4, 1, 4};
        const A2R10ImageView fv2{frame2.data(), 4, 1, 4};
        const A2R10ImageMutableView ov{out.data(), 4, 1, 4};
        assert(a2r10_synthesize(fv, fv2, ov, 1, 0, 1000, 0) ==
               A2R10Result::ok);
        const std::uint16_t expect_prev[4] = {100, 200, 300, 300};
        for (int i = 0; i < 4; ++i)
            assert(a2r10_unpack(out[i]).r10 == expect_prev[i]);
        assert(a2r10_synthesize(fv, fv2, ov, 1, 0, 0, 1000) ==
               A2R10Result::ok);
        const std::uint16_t expect_curr[4] = {0, 0, 100, 200};
        for (int i = 0; i < 4; ++i)
            assert(a2r10_unpack(out[i]).r10 == expect_curr[i]);

        // Fail-closed, output untouched.
        std::vector<std::uint32_t> guard(4, 0x12345678u);
        const A2R10ImageMutableView gv{guard.data(), 4, 1, 4};
        assert(a2r10_synthesize(fv, fv, gv, 0, 0, 400, 400) ==
               A2R10Result::invalid_weights);
        assert(a2r10_synthesize(fv, fv, gv, 99, 0, 500, 500) ==
               A2R10Result::invalid_offset);
        const A2R10ImageView bad_geo{frame.data(), 2, 1, 2};
        assert(a2r10_synthesize(bad_geo, fv, gv, 0, 0, 500, 500) ==
               A2R10Result::geometry_mismatch);
        const A2R10ImageMutableView alias{frame.data(), 4, 1, 4};
        assert(a2r10_synthesize(fv, fv, alias, 0, 0, 500, 500) ==
               A2R10Result::output_aliases_input);
        // Aliased previous/current: one frame, not a pair --
        // rejected with the output untouched, in both the
        // global path and the block path.
        assert(a2r10_synthesize(fv, fv, gv, 0, 0, 500, 500) ==
               A2R10Result::invalid_argument);
        {
            A2R10BlockSynthesisRequest block_req;
            block_req.previous = fv;
            block_req.current = fv;
            block_req.output = gv;
            block_req.offset_x_pixels = 0;
            block_req.offset_y_pixels = 0;
            block_req.previous_weight_permille = 500;
            block_req.current_weight_permille = 500;
            assert(a2r10_synthesize_blocks(block_req) ==
                   A2R10Result::invalid_argument);
            block_req.previous = fv;
            block_req.current = fv2;
            block_req.output = ov;  // ok path writes: not guard
            assert(a2r10_synthesize_blocks(block_req) ==
                   A2R10Result::ok);
        }
        for (const std::uint32_t v : guard) assert(v == 0x12345678u);
        assert(std::strcmp(a2r10_result_string(A2R10Result::ok),
                           "ok") == 0);
    }

    std::printf("frame_generator_presentation ok\n");
    return 0;
}
