// FG synthesis executor: fail-closed; presents only via
// substitute-mode gate authorization (zero blockers).
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#include "frame_generator_executor.h"

using namespace pne::gcn8;

namespace {
constexpr std::uint32_t kW = 128, kH = 64;

FrameGenExecutorInput complete_input(
    std::vector<std::uint32_t>& prev,
    std::vector<std::uint32_t>& curr,
    std::vector<std::uint32_t>& gen) {
    FrameGenExecutorInput in;
    auto& p = in.presentation;
    p.decision.generate = true;
    p.decision.plain_flip = false;
    p.decision.previous_weight_permille = 500;
    p.decision.current_weight_permille = 500;
    p.decision.frame_interval_us = 33332;
    p.decision.presentation_interval_us = 16666;
    const DisplaySurface surface{
        static_cast<std::int32_t>(0x88000000u), 0,
        static_cast<std::int32_t>(kW),
        static_cast<std::int32_t>(kH),
        static_cast<std::int32_t>(kW)};
    p.identity.scanout_identity_proven = true;
    p.identity.layout_proven = true;
    p.identity.layout = DisplayGpuMode::neo;
    p.identity.registration_generation = 7;
    p.identity.registered_buffer_count = 3;
    p.identity.display_buffer_index = 1;
    p.identity.surface = surface;
    p.capture.previous = {true, true, 41, 1000000, 0, 7, surface};
    p.capture.current = {true, true, 42, 1033332, 1, 7, surface};
    p.generated_surface.owned = true;
    p.generated_surface.buffer_index = 3;
    p.generated_surface.registration_generation = 7;
    p.generated_surface.surface = surface;
    p.own_flip.flip_proven = true;
    p.own_flip.pacing_proven = true;
    p.own_flip.proof_generation = 7;
    p.own_flip.now_us = 1034000;
    p.own_flip.previous_present_us = 1033332;
    p.own_flip.generated_present_us = 1033332 + 16666;
    p.own_flip.current_present_us = 1033332 + 33332;
    p.fallback.plain_flip_fallback_proven = true;
    p.fallback.proof_generation = 7;
    p.fallback.fallback_decision_by_us =
        p.own_flip.generated_present_us;
    in.pixels_coherent = true;
    in.previous = {prev.data(), kW, kH, kW};
    in.current = {curr.data(), kW, kH, kW};
    in.generated = {gen.data(), kW, kH, kW};
    in.now_us = 1034000;
    // v15 gates: arbitrary fixture values, NOT measured on any
    // device. synthesis_cost_us=1000, cadence_intervals=40 and
    // cadence_jitter_us=100 exist only to satisfy the gate
    // thresholds in this host test (>= 30 intervals, jitter
    // within 1/8 of the interval and <= 2000 us, mirroring the
    // own-flip planner). Never copy these numbers into
    // production or quote them as measured cost/cadence:
    // production defaults are 0/0/0 and fail closed
    // (fallback_cost_unproven / fallback_cadence_unstable)
    // until real on-device measurements are recorded.
    in.synthesis_cost_us = 1000;
    in.cadence_intervals = 40;
    in.cadence_jitter_us = 100;
    return in;
}
}  // namespace

int main() {
    std::vector<std::uint32_t> prev(kW * kH, 0u);
    std::vector<std::uint32_t> curr(
        kW * kH, 3u << 30 | 1023u << 20 | 1023u << 10 | 1023u);
    std::vector<std::uint32_t> gen(kW * kH, 0xdeadbeefu);

    // Complete evidence: synthesizes (block-motion path runs:
    // 32 blocks), never presents. The fixture is a fade --
    // uniform black prev, uniform white curr -- so no motion
    // vector can explain any block (symmetric SAD ~1023 per
    // channel, far over the 80 gate) and every block honestly
    // takes the global-blend fallback; synthesis still
    // succeeds and the output is the exact 50/50 blend
    // (r10 == 512). A translating pattern that matches is
    // covered by test_fg_block_synthesis.
    FrameGenExecutorState state;
    auto in = complete_input(prev, curr, gen);
    auto out = frame_generator_executor_execute(&state, in);
    assert(out.result ==
           FrameGenExecutorResult::synthesized_not_presented);
    assert(out.synthesized && !out.may_present_generated);
    assert(out.fallback_plain_flip);
    assert(a2r10_unpack(gen[0]).r10 == 512);
    assert(state.synthesized_count == 1);
    // 128x64 at 16px blocks: 8x4 blocks, all via fallback.
    assert(out.stats.blocks_total == 32 &&
           out.stats.blocks_matched == 0 &&
           out.stats.blocks_fallback == 32);

    // Copy weights (1000/0) with otherwise complete
    // evidence: a byte copy of the previous frame must
    // never synthesize, count, or present as generated.
    for (const auto weights :
         {std::pair{1000u, 0u}, std::pair{0u, 1000u}}) {
        gen.assign(kW * kH, 0xdeadbeefu);
        auto copy = complete_input(prev, curr, gen);
        copy.presentation.decision.previous_weight_permille =
            weights.first;
        copy.presentation.decision.current_weight_permille =
            weights.second;
        FrameGenExecutorState fresh;
        const auto o =
            frame_generator_executor_execute(&fresh, copy);
        assert(o.result ==
               FrameGenExecutorResult::fallback_blocked);
        assert(!o.synthesized && !o.may_present_generated);
        assert(fresh.synthesized_count == 0);
        assert(gen[0] == 0xdeadbeefu);
    }

    // Substitute mode, complete evidence + opt-in + executed
    // proof: synthesis authorized to present via the plugin
    // substitute-next-flip hook. Host-fabricated proof only.
    {
        gen.assign(kW * kH, 0xdeadbeefu);
        auto sub = complete_input(prev, curr, gen);
        auto& p = sub.presentation;
        p.mode = FrameGenPresentationMode::substitute_next_flip;
        p.own_flip.generated_present_us =
            p.own_flip.previous_present_us + 33332;
        p.own_flip.current_present_us =
            p.own_flip.generated_present_us + 16666;
        p.fallback.fallback_decision_by_us =
            p.own_flip.generated_present_us;
        p.substitute.opt_in = true;
        p.substitute.executed_proven = true;
        p.substitute.pacing_proven = true;
        p.substitute.real_flip_after_proven = true;
        p.substitute.proof_generation = 7;
        p.substitute.substituted_real_index = 1;
        FrameGenExecutorState fresh;
        const auto o = frame_generator_executor_execute(&fresh, sub);
        assert(o.synthesized && o.may_present_generated);
        assert(!o.fallback_plain_flip && o.blockers == 0);

        // Opt-in off: blocked, surface untouched.
        gen.assign(kW * kH, 0xdeadbeefu);
        sub.generated.pixels = gen.data();
        sub.presentation.substitute.opt_in = false;
        FrameGenExecutorState fresh2;
        const auto o2 =
            frame_generator_executor_execute(&fresh2, sub);
        assert(o2.result ==
               FrameGenExecutorResult::fallback_blocked);
        assert(!o2.synthesized && !o2.may_present_generated);
        assert(gen[0] == 0xdeadbeefu);

        // Synthesis finishing after the arm deadline
        // (fallback_decision_by) but before the generated
        // present instant is a deadline miss in substitute mode.
        gen.assign(kW * kH, 0xdeadbeefu);
        auto late = complete_input(prev, curr, gen);
        auto& lp = late.presentation;
        lp.mode = FrameGenPresentationMode::substitute_next_flip;
        lp.own_flip.generated_present_us =
            lp.own_flip.previous_present_us + 33332;
        lp.own_flip.current_present_us =
            lp.own_flip.generated_present_us + 16666;
        lp.fallback.fallback_decision_by_us = late.now_us + 500;
        lp.substitute.opt_in = true;
        lp.substitute.executed_proven = true;
        lp.substitute.pacing_proven = true;
        lp.substitute.real_flip_after_proven = true;
        lp.substitute.proof_generation = 7;
        lp.substitute.substituted_real_index = 1;
        FrameGenExecutorState fresh3;
        const auto o3 =
            frame_generator_executor_execute(&fresh3, late);
        assert(o3.result ==
               FrameGenExecutorResult::fallback_deadline);
        assert(!o3.synthesized && gen[0] == 0xdeadbeefu);
    }

    // Replay of the same pair: fallback, surface untouched.
    gen.assign(kW * kH, 0xdeadbeefu);
    out = frame_generator_executor_execute(&state, in);
    assert(out.result == FrameGenExecutorResult::fallback_replay);
    assert(!out.synthesized && gen[0] == 0xdeadbeefu);

    // Each fail-closed path, fresh state, untouched surface.
    const auto expect_fallback = [&](FrameGenExecutorInput bad,
                                     FrameGenExecutorResult want) {
        gen.assign(kW * kH, 0xdeadbeefu);
        bad.generated.pixels = gen.data();
        FrameGenExecutorState fresh;
        const auto o =
            frame_generator_executor_execute(&fresh, bad);
        assert(o.result == want && !o.synthesized);
        assert(!o.may_present_generated && o.fallback_plain_flip);
        assert(gen[0] == 0xdeadbeefu);
        assert(fresh.fallback_count == 1);
    };
    {
        auto bad = complete_input(prev, curr, gen);
        bad.presentation.identity.scanout_identity_proven = false;
        expect_fallback(bad,
                        FrameGenExecutorResult::fallback_blocked);
    }
    {
        auto bad = complete_input(prev, curr, gen);
        bad.pixels_coherent = false;
        expect_fallback(
            bad, FrameGenExecutorResult::fallback_pixels_unproven);
    }
    {
        auto bad = complete_input(prev, curr, gen);
        bad.now_us = bad.presentation.own_flip.generated_present_us;
        expect_fallback(bad,
                        FrameGenExecutorResult::fallback_deadline);
    }
    {
        auto bad = complete_input(prev, curr, gen);
        bad.now_us = bad.presentation.own_flip.now_us - 1;
        expect_fallback(bad,
                        FrameGenExecutorResult::fallback_deadline);
    }
    {
        auto bad = complete_input(prev, curr, gen);
        bad.generated.width = kW / 2;
        expect_fallback(
            bad, FrameGenExecutorResult::fallback_invalid_surface);
    }
    {
        // Generated view pitch differs from the qualified
        // surface pitch scanout reads: rows would scramble.
        std::vector<std::uint32_t> wide(kW * 2 * kH, 0u);
        auto bad = complete_input(prev, curr, gen);
        bad.generated.pixels = wide.data();
        bad.generated.pitch_pixels = kW * 2;
        FrameGenExecutorState fresh;
        const auto o =
            frame_generator_executor_execute(&fresh, bad);
        assert(o.result ==
               FrameGenExecutorResult::fallback_invalid_surface);
        assert(!o.synthesized && !o.may_present_generated);
    }
    {
        // Stale generation after a newer synthesis: replay
        // guard must not reset for old buffers.
        FrameGenExecutorState fresh;
        auto good = complete_input(prev, curr, gen);
        assert(frame_generator_executor_execute(&fresh, good)
                   .synthesized);
        auto stale = complete_input(prev, curr, gen);
        stale.presentation.identity.registration_generation = 6;
        stale.presentation.capture.previous.registration_generation = 6;
        stale.presentation.capture.current.registration_generation = 6;
        stale.presentation.generated_surface.registration_generation = 6;
        stale.presentation.own_flip.proof_generation = 6;
        stale.presentation.fallback.proof_generation = 6;
        stale.presentation.capture.previous.sequence = 51;
        stale.presentation.capture.current.sequence = 52;
        const auto o =
            frame_generator_executor_execute(&fresh, stale);
        assert(o.result == FrameGenExecutorResult::fallback_replay);
        assert(!o.synthesized);
    }
    {
        auto bad = complete_input(prev, curr, gen);
        bad.generated.pixels = curr.data();  // aliases input
        FrameGenExecutorState fresh;
        const auto o =
            frame_generator_executor_execute(&fresh, bad);
        assert(o.result ==
               FrameGenExecutorResult::fallback_synthesis_failed);
        assert(!o.synthesized);
    }
    {
        // Previous and current sharing one buffer is a single
        // frame, not a pair: the executor-level alias check
        // falls back with fallback_pair_aliased, the
        // generated surface stays untouched, and nothing may
        // be presented.
        auto bad = complete_input(prev, curr, gen);
        bad.current.pixels = prev.data();
        expect_fallback(
            bad, FrameGenExecutorResult::fallback_pair_aliased);
    }
    {
        // Partial overlap: current starts inside previous.
        std::vector<std::uint32_t> big(kW * kH * 2, 0u);
        auto bad = complete_input(prev, curr, gen);
        bad.previous.pixels = big.data();
        bad.current.pixels = big.data() + 10;
        expect_fallback(
            bad, FrameGenExecutorResult::fallback_pair_aliased);
    }
    // v15 gates: uncalibrated cost, cost that does not fit
    // before the midpoint instant, and missing/unstable
    // cadence all fall back with the surface untouched.
    {
        auto bad = complete_input(prev, curr, gen);
        bad.synthesis_cost_us = 0;
        expect_fallback(bad,
                        FrameGenExecutorResult::fallback_cost_unproven);
    }
    {
        auto bad = complete_input(prev, curr, gen);
        // now + cost passes generated_present_us (1033332 +
        // 16666 = 1049998): 1034000 + 20000 > 1049998.
        bad.synthesis_cost_us = 20000;
        expect_fallback(bad,
                        FrameGenExecutorResult::fallback_deadline);
    }
    {
        auto bad = complete_input(prev, curr, gen);
        bad.cadence_intervals = 5;  // below the 30 minimum
        expect_fallback(
            bad, FrameGenExecutorResult::fallback_cadence_unstable);
    }
    {
        auto bad = complete_input(prev, curr, gen);
        bad.cadence_jitter_us = 5000;  // above 2000 us and
        // above interval/8 (33332/8 = 4166)
        expect_fallback(
            bad, FrameGenExecutorResult::fallback_cadence_unstable);
    }
    {
        auto bad = complete_input(prev, curr, gen);
        bad.cadence_jitter_us = 2000;  // exactly the 2000 us
        // cap (and within interval/8 = 4166): still synthesizes.
        FrameGenExecutorState fresh;
        const auto o =
            frame_generator_executor_execute(&fresh, bad);
        assert(o.result == FrameGenExecutorResult::
                               synthesized_not_presented);
        assert(o.synthesized);
    }
    {
        // Global-translation mode keeps the legacy path:
        // same output, zero block stats.
        auto global_in = complete_input(prev, curr, gen);
        global_in.motion_estimation =
            A2R10MotionEstimation::global_translation;
        gen.assign(kW * kH, 0xdeadbeefu);
        FrameGenExecutorState fresh;
        const auto o =
            frame_generator_executor_execute(&fresh, global_in);
        assert(o.result == FrameGenExecutorResult::
                               synthesized_not_presented);
        assert(o.stats.blocks_total == 0);
        assert(a2r10_unpack(gen[0]).r10 == 512);
    }
    // Null state never synthesizes.
    out = frame_generator_executor_execute(
        nullptr, complete_input(prev, curr, gen));
    assert(!out.synthesized && !out.may_present_generated);
    assert(std::strcmp(frame_gen_executor_result_string(
                           FrameGenExecutorResult::
                               synthesized_not_presented),
                       "synthesized_not_presented") == 0);
    std::printf("frame_generator_executor ok\n");
    return 0;
}
