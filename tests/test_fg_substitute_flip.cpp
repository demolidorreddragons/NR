// FG substitute-next-flip presentation: arm/hook/record/
// observe/proof, fail-closed at every step. Device state this
// path exists for: pending never zero (min_pending=1,
// max_zero_streak=0), so the midpoint insertion cannot present
// and the generated frame takes the next game flip's slot.
#include <cassert>
#include <cstdint>
#include <cstring>
#include <initializer_list>

#include "fg_substitute_flip.h"
#include "fg_synthesis_gate.h"

namespace {
bool eq(const char* a, const char* b) {
  return std::strcmp(a, b) == 0;
}

// Complete evidenced arm input (30 fps title, queue never
// drains, qualified surface at start+num, raw-copy proof
// content, synthesis opt-in off).
PneFgSubstituteArmInput arm_input() {
  PneFgSubstituteArmInput in{};
  in.opt_in = 1;
  in.submit_flip_resolved = 1;
  in.surface_qualified = 1;
  in.generation = 7;
  in.handle = 3;
  in.game_start = 0;
  in.game_num = 3;
  in.generated_index = 3;
  in.current_buffer = 1;
  in.cadence_intervals = 40;
  in.interval_us = 33332;
  in.jitter_us = 500;
  in.pending_samples = 60;
  in.min_pending = 1;
  in.max_zero_streak = 0;
  in.measured_copy_us = 2000;
  in.synthesis_opt_in = 0;
  in.content_synthesized = 0;
  in.now_us = 1000000;
  in.phase_coverage_proven = 1;
  in.phase_never_zero_proven = 1;
  in.max_pending = 2;
  in.pending_now = 1;
  in.vsync_period_us = 0;  // raw stage: pacing probe
  in.prior_substitute_proven = 0;
  in.previous_sequence = 10;
  in.current_sequence = 11;
  in.submit_sequence = 12;
  in.previous_present_us = 1000000 - 33332;
  in.current_present_us = 1000000;
  in.synthesized_at_us = 0;
  return in;
}

PneFgSubstituteExec armed() {
  PneFgSubstituteExec x;
  pne_fg_substitute_init(&x);
  const auto in = arm_input();
  assert(eq(pne_fg_substitute_arm(&x, &in), "none"));
  assert(x.state == PNE_FG_SUB_ARMED);
  return x;
}

PneFgSubstituteExec submitted() {
  PneFgSubstituteExec x = armed();
  const PneFgSubstituteHookInput hook{3, 2, 1, 1010000, 12};
  assert(eq(pne_fg_substitute_hook_decide(&x, &hook), "none"));
  assert(x.real_index == 2);
  pne_fg_substitute_record_submit(&x, 1010000, 0, 0);
  assert(x.state == PNE_FG_SUB_SUBMITTED);
  return x;
}
}  // namespace

int main() {
  // Opt-in: exact token only, absent/garbage is off.
  assert(pne_fg_substitute_opt_in_parse(
      "fg_substitute_flip_opt_in=1", 27));
  assert(pne_fg_substitute_opt_in_parse(
      "fg_substitute_flip_opt_in=1\n", 28));
  assert(!pne_fg_substitute_opt_in_parse(
      "fg_substitute_flip_opt_in=0", 27));
  assert(!pne_fg_substitute_opt_in_parse(
      " fg_substitute_flip_opt_in=1", 28));
  assert(!pne_fg_substitute_opt_in_parse("", 0));
  assert(!pne_fg_substitute_opt_in_parse(nullptr, 27));

  // Default: nothing armed, hook passes through, no proof.
  {
    PneFgSubstituteExec x;
    pne_fg_substitute_init(&x);
    const PneFgSubstituteHookInput hook{3, 2, 1, 1000000};
    assert(eq(pne_fg_substitute_hook_decide(&x, &hook),
              "fg_substitute_not_armed"));
    assert(eq(pne_fg_substitute_proof_blocker(&x),
              "fg_substitute_not_executed"));
    assert(!pne_fg_substitute_may_present_generated(&x));
  }

  // Every arm gate blocks by name (default-off first).
  {
    const struct {
      void (*mutate)(PneFgSubstituteArmInput*);
      const char* blocker;
    } cases[] = {
        {[](PneFgSubstituteArmInput* i) { i->opt_in = 0; },
         "fg_substitute_opt_in_missing"},
        {[](PneFgSubstituteArmInput* i) {
           i->submit_flip_resolved = 0;
         },
         "fg_substitute_symbol_unresolved"},
        {[](PneFgSubstituteArmInput* i) { i->generation = 0; },
         "fg_substitute_registration_unproven"},
        {[](PneFgSubstituteArmInput* i) {
           i->cadence_intervals = 29;
         },
         "fg_substitute_cadence_unstable"},
        {[](PneFgSubstituteArmInput* i) { i->jitter_us = 5000; },
         "fg_substitute_cadence_unstable"},
        {[](PneFgSubstituteArmInput* i) {
           i->interval_us = 16666;
         },
         "fg_substitute_interval_too_short"},
        // Queue drains: midpoint path owns presentation.
        {[](PneFgSubstituteArmInput* i) { i->min_pending = 0; },
         "fg_substitute_pending_evidence_unproven"},
        {[](PneFgSubstituteArmInput* i) {
           i->max_zero_streak = 1;
         },
         "fg_substitute_pending_evidence_unproven"},
        {[](PneFgSubstituteArmInput* i) {
           i->pending_samples = 29;
         },
         "fg_substitute_pending_evidence_unproven"},
        {[](PneFgSubstituteArmInput* i) {
           i->surface_qualified = 0;
         },
         "fg_substitute_generated_surface_missing"},
        {[](PneFgSubstituteArmInput* i) {
           i->generated_index = 2;  // game-owned buffer
         },
         "fg_substitute_surface_invalid"},
        {[](PneFgSubstituteArmInput* i) {
           i->current_buffer = 3;
         },
         "fg_substitute_surface_invalid"},
        {[](PneFgSubstituteArmInput* i) {
           i->measured_copy_us = 0;  // unmeasured
         },
         "fg_substitute_copy_budget_unproven"},
        {[](PneFgSubstituteArmInput* i) {
           i->measured_copy_us = 20000;  // over half interval
         },
         "fg_substitute_copy_budget_unproven"},
        // After the prior proof, raw copy may not re-arm.
        {[](PneFgSubstituteArmInput* i) {
           i->synthesis_opt_in = 1;
           i->prior_substitute_proven = 1;
         },
         "fg_substitute_synthesis_blocked"},
        {[](PneFgSubstituteArmInput* i) {
           i->phase_coverage_proven = 0;
         },
         "fg_substitute_phase_evidence_unproven"},
        {[](PneFgSubstituteArmInput* i) {
           i->phase_never_zero_proven = 0;
         },
         "fg_substitute_phase_evidence_unproven"},
        {[](PneFgSubstituteArmInput* i) {
           i->max_pending = 0;
         },
         "fg_substitute_pending_depth_unproven"},
        {[](PneFgSubstituteArmInput* i) {
           i->pending_now = 3;  // beyond observed max
         },
         "fg_substitute_pending_depth_unproven"},
        {[](PneFgSubstituteArmInput* i) {
           i->vsync_period_us = 11111;  // half off-grid
         },
         "fg_substitute_between_vsyncs"},
        {[](PneFgSubstituteArmInput* i) {
           i->submit_sequence = 13;  // not current+1
         },
         "fg_substitute_content_stale"},
        {[](PneFgSubstituteArmInput* i) {
           i->current_present_us -= 20000;  // pair not cadence
         },
         "fg_substitute_content_stale"},
        // Synthesized without prior proof / opt-in / freshness.
        {[](PneFgSubstituteArmInput* i) {
           i->synthesis_opt_in = 1;
           i->content_synthesized = 1;
           i->synthesized_at_us = i->now_us;
         },
         "fg_substitute_prior_proof_unproven"},
        {[](PneFgSubstituteArmInput* i) {
           i->content_synthesized = 1;
           i->prior_substitute_proven = 1;
           i->synthesized_at_us = i->now_us;
         },
         "fg_substitute_synthesis_opt_in_missing"},
        {[](PneFgSubstituteArmInput* i) {
           i->synthesis_opt_in = 1;
           i->content_synthesized = 1;
           i->prior_substitute_proven = 1;
           i->synthesized_at_us = i->now_us - 40000;
         },
         "fg_substitute_content_stale"},
        {[](PneFgSubstituteArmInput* i) { i->now_us = 0; },
         "fg_substitute_clock_unproven"},
    };
    for (const auto& c : cases) {
      PneFgSubstituteExec x;
      pne_fg_substitute_init(&x);
      auto in = arm_input();
      c.mutate(&in);
      assert(eq(pne_fg_substitute_arm(&x, &in), c.blocker));
      assert(x.state == PNE_FG_SUB_IDLE);
    }
  }

  // Synthesis on + synthesized content may arm.
  {
    PneFgSubstituteExec x;
    pne_fg_substitute_init(&x);
    auto in = arm_input();
    in.synthesis_opt_in = 1;
    in.content_synthesized = 1;
    in.prior_substitute_proven = 1;
    in.synthesized_at_us = in.now_us;
    in.vsync_period_us = 16666;
    assert(eq(pne_fg_substitute_arm(&x, &in), "none"));
    // One-shot: a second arm is refused.
    assert(eq(pne_fg_substitute_arm(&x, &in),
              "fg_substitute_already_attempted"));
  }

  // Hook mismatches pass the game flip through and latch.
  {
    const struct {
      PneFgSubstituteHookInput hook;
      const char* blocker;
    } cases[] = {
        {{3, 2, 1, 1000000 + 3 * 33332, 12},
         "fg_substitute_arm_expired"},
        {{4, 2, 1, 1010000, 12},
         "fg_substitute_handle_mismatch"},
        {{3, 3, 1, 1010000, 12},
         "fg_substitute_index_out_of_range"},
        {{3, -1, 1, 1010000, 12},
         "fg_substitute_index_out_of_range"},
        {{3, 2, 0, 1010000, 12},
         "fg_substitute_flip_mode_unproven"},
        // Wrong submit slot: content pair is stale for it.
        {{3, 2, 1, 1010000, 13},
         "fg_substitute_submit_sequence_mismatch"},
    };
    for (const auto& c : cases) {
      PneFgSubstituteExec x = armed();
      assert(eq(pne_fg_substitute_hook_decide(&x, &c.hook),
                c.blocker));
      // Submit-phase races (expiry / wrong slot) pass through
      // and re-arm bounded times; identity mismatches latch.
      const bool race =
          eq(c.blocker, "fg_substitute_arm_expired") ||
          eq(c.blocker,
             "fg_substitute_submit_sequence_mismatch");
      if (race) {
        assert(x.state == PNE_FG_SUB_IDLE);
        assert(x.arm_misses == 1);
      } else {
        assert(x.state == PNE_FG_SUB_LATCHED);
        assert(eq(pne_fg_substitute_proof_blocker(&x),
                  c.blocker));
      }
    }
  }

  // Submission outcomes: only both-ok reaches SUBMITTED.
  {
    PneFgSubstituteExec x = armed();
    const PneFgSubstituteHookInput hook{3, 2, 1, 1010000, 12};
    assert(eq(pne_fg_substitute_hook_decide(&x, &hook), "none"));
    pne_fg_substitute_record_submit(&x, 1010000, -1, 0);
    assert(eq(pne_fg_substitute_proof_blocker(&x),
              "fg_substitute_generated_flip_failed"));
  }
  // Real flip failure: bounded retry, never drop the frame.
  {
    PneFgSubstituteExec x = armed();
    const PneFgSubstituteHookInput hook{3, 2, 1, 1010000, 12};
    assert(eq(pne_fg_substitute_hook_decide(&x, &hook), "none"));
    pne_fg_substitute_record_submit(&x, 1010000, 0, -1);
    assert(x.state == PNE_FG_SUB_REAL_RETRY);
    assert(eq(pne_fg_substitute_proof_blocker(&x),
              "fg_substitute_real_retry_pending"));
    pne_fg_substitute_record_real_retry(&x, -1);
    assert(x.state == PNE_FG_SUB_REAL_RETRY);
    pne_fg_substitute_record_real_retry(&x, 0);
    assert(x.state == PNE_FG_SUB_SUBMITTED);
    assert(pne_fg_substitute_observe(&x, 7, 0, 3, 1066664));
    assert(pne_fg_substitute_observe(&x, 7, 0, 2, 1083330));
    assert(pne_fg_substitute_proven(&x));
  }
  {
    PneFgSubstituteExec x = armed();
    const PneFgSubstituteHookInput hook{3, 2, 1, 1010000, 12};
    assert(eq(pne_fg_substitute_hook_decide(&x, &hook), "none"));
    pne_fg_substitute_record_submit(&x, 1010000, 0, -1);
    for (int i = 0; i < 3; ++i)
      pne_fg_substitute_record_real_retry(&x, -1);
    assert(eq(pne_fg_substitute_proof_blocker(&x),
              "fg_substitute_real_flip_failed"));
  }
  {
    PneFgSubstituteExec x = armed();
    const PneFgSubstituteHookInput hook{3, 2, 1, 1010000, 12};
    assert(eq(pne_fg_substitute_hook_decide(&x, &hook), "none"));
    pne_fg_substitute_record_submit(&x, 1010000, -1, -1);
    assert(x.state == PNE_FG_SUB_REAL_RETRY);
    pne_fg_substitute_record_real_retry(&x, 0);
    assert(eq(pne_fg_substitute_proof_blocker(&x),
              "fg_substitute_generated_flip_failed"));
  }

  // Full proof: queued game present ahead is ignored, then
  // generated, then the substituted real half an interval
  // later. Raw-copy content: substitution proven, generated
  // presentation still not authorized.
  {
    PneFgSubstituteExec x = submitted();
    assert(!pne_fg_substitute_observe(&x, 7, 0, 0, 1033332));
    assert(pne_fg_substitute_observe(&x, 7, 0, 3, 1066664));
    assert(x.state == PNE_FG_SUB_PRESENTED);
    assert(pne_fg_substitute_observe(&x, 7, 0, 2, 1083330));
    assert(x.state == PNE_FG_SUB_DONE);
    assert(pne_fg_substitute_proven(&x));
    assert(!pne_fg_substitute_may_present_generated(&x));
  }

  // Same proof over synthesized content authorizes generated
  // presentation through this path.
  {
    PneFgSubstituteExec x;
    pne_fg_substitute_init(&x);
    auto in = arm_input();
    in.synthesis_opt_in = 1;
    in.content_synthesized = 1;
    in.prior_substitute_proven = 1;
    in.synthesized_at_us = in.now_us;
    in.vsync_period_us = 16666;
    assert(eq(pne_fg_substitute_arm(&x, &in), "none"));
    // Armed synthesized content is not yet authorized:
    // may_present_generated rises only on the closed DONE
    // proof below, never at arm/submit/present alone.
    assert(!pne_fg_substitute_may_present_generated(&x));
    const PneFgSubstituteHookInput hook{3, 2, 1, 1010000, 12};
    assert(eq(pne_fg_substitute_hook_decide(&x, &hook), "none"));
    pne_fg_substitute_record_submit(&x, 1010000, 0, 0);
    assert(!pne_fg_substitute_may_present_generated(&x));
    assert(pne_fg_substitute_observe(&x, 7, 0, 3, 1066664));
    assert(!pne_fg_substitute_may_present_generated(&x));
    assert(pne_fg_substitute_observe(&x, 7, 0, 2, 1083330));
    assert(pne_fg_substitute_may_present_generated(&x));
  }

  // Pacing failures: real a full interval after generated
  // (generated held two vsyncs) and real too soon both fail.
  for (const std::uint64_t real_us :
       {1066664 + 33332, 1066664 + 4000}) {
    PneFgSubstituteExec x = submitted();
    assert(pne_fg_substitute_observe(&x, 7, 0, 3, 1066664));
    assert(pne_fg_substitute_observe(&x, 7, 0, 2, real_us));
    assert(eq(pne_fg_substitute_proof_blocker(&x),
              "fg_substitute_pacing_invalid"));
    assert(!pne_fg_substitute_proven(&x));
  }

  // Queue order broken / timeouts / stale generation latch.
  {
    PneFgSubstituteExec x = submitted();
    assert(pne_fg_substitute_observe(&x, 7, 0, 3, 1066664));
    assert(pne_fg_substitute_observe(&x, 7, 0, 0, 1083330));
    assert(eq(pne_fg_substitute_proof_blocker(&x),
              "fg_substitute_queue_order_broken"));
  }
  {
    PneFgSubstituteExec x = submitted();
    assert(pne_fg_substitute_observe(
        &x, 7, 0, 0, 1010000 + 5 * 33332));
    assert(eq(pne_fg_substitute_proof_blocker(&x),
              "fg_substitute_present_timeout"));
  }
  {
    PneFgSubstituteExec x = submitted();
    assert(pne_fg_substitute_observe(&x, 7, 0, 3, 1066664));
    assert(pne_fg_substitute_observe(
        &x, 7, -1, -1, 1066664 + 5 * 33332));
    assert(eq(pne_fg_substitute_proof_blocker(&x),
              "fg_substitute_real_timeout"));
  }
  {
    PneFgSubstituteExec x = submitted();
    assert(pne_fg_substitute_observe(&x, 8, 0, 3, 1066664));
    assert(eq(pne_fg_substitute_proof_blocker(&x),
              "fg_substitute_stale_generation"));
  }

  // Consumed arm leaves ARMED immediately (arm-expiry latch
  // cannot race the in-flight submission), and a generated
  // present observed before record_submit still records.
  {
    PneFgSubstituteExec x = armed();
    const PneFgSubstituteHookInput hook{3, 2, 1, 1010000, 12};
    assert(eq(pne_fg_substitute_hook_decide(&x, &hook), "none"));
    assert(x.state == PNE_FG_SUB_SUBMITTED);
    assert(pne_fg_substitute_observe(&x, 7, 0, 3, 1066664));
    pne_fg_substitute_record_submit(&x, 1010000, 0, 0);
    assert(x.state == PNE_FG_SUB_PRESENTED);
    assert(pne_fg_substitute_observe(&x, 7, 0, 2, 1083330));
    assert(pne_fg_substitute_proven(&x));
  }

  // Stage 2 re-arm: raw-copy proof DONE, then synthesized
  // content arms in the same load/generation and its proof
  // authorizes generated presentation. Stage 3: only that
  // closed synthesized proof earns continuous re-arm --
  // each further synthesized arm is fully re-judged, raw
  // content never re-arms in the same generation, and
  // proven_presentations counts each closed presentation
  // exactly once (the caller's attempt-budget refund).
  {
    PneFgSubstituteExec x = submitted();
    assert(pne_fg_substitute_observe(&x, 7, 0, 3, 1066664));
    assert(pne_fg_substitute_observe(&x, 7, 0, 2, 1083330));
    assert(pne_fg_substitute_proven(&x));
    assert(!pne_fg_substitute_may_present_generated(&x));
    auto in = arm_input();
    in.synthesis_opt_in = 1;
    in.content_synthesized = 1;
    in.prior_substitute_proven = 1;
    in.synthesized_at_us = in.now_us;
    in.previous_sequence = 20;
    in.current_sequence = 21;
    in.submit_sequence = 22;
    assert(eq(pne_fg_substitute_arm(&x, &in), "none"));
    assert(x.prior_substitute_proven && x.attempts == 2);
    const PneFgSubstituteHookInput hook{3, 2, 1, 1010000, 22};
    assert(eq(pne_fg_substitute_hook_decide(&x, &hook), "none"));
    pne_fg_substitute_record_submit(&x, 1010000, 0, 0);
    assert(pne_fg_substitute_observe(&x, 7, 0, 3, 1066664));
    assert(pne_fg_substitute_observe(&x, 7, 0, 2, 1083330));
    assert(pne_fg_substitute_may_present_generated(&x));
    assert(x.proven_presentations == 1);
    // Raw content after the proof: refused.
    auto raw = in;
    raw.content_synthesized = 0;
    raw.synthesized_at_us = 0;
    assert(eq(pne_fg_substitute_arm_decide(&x, &raw),
              "fg_substitute_already_attempted"));
    // Continuous stage 3: two more synthesized presentations
    // in the same generation, fresh pair each time.
    for (std::uint64_t seq = 30; seq <= 40; seq += 10) {
      auto next = in;
      next.previous_sequence = seq;
      next.current_sequence = seq + 1;
      next.submit_sequence = seq + 2;
      assert(eq(pne_fg_substitute_arm(&x, &next), "none"));
      assert(x.prior_substitute_proven);
      const PneFgSubstituteHookInput hook{3, 2, 1, 1010000,
                                          seq + 2};
      assert(eq(pne_fg_substitute_hook_decide(&x, &hook),
                "none"));
      pne_fg_substitute_record_submit(&x, 1010000, 0, 0);
      assert(pne_fg_substitute_observe(&x, 7, 0, 3, 1066664));
      assert(pne_fg_substitute_observe(&x, 7, 0, 2, 1083330));
      assert(pne_fg_substitute_may_present_generated(&x));
    }
    assert(x.proven_presentations == 3);
    assert(x.attempts == 4);
    // Opt-out still wins over continuous operation.
    auto off = in;
    off.opt_in = 0;
    off.previous_sequence = 50;
    off.current_sequence = 51;
    off.submit_sequence = 52;
    assert(eq(pne_fg_substitute_arm_decide(&x, &off),
              "fg_substitute_opt_in_missing"));
    // Synthesized content in a new generation: prior proof
    // describes old buffers, refused by name; the raw
    // stage-1 proof may re-arm there instead.
    auto regen = in;
    regen.generation = 8;
    regen.previous_sequence = 50;
    regen.current_sequence = 51;
    regen.submit_sequence = 52;
    assert(eq(pne_fg_substitute_arm_decide(&x, &regen),
              "fg_substitute_prior_proof_unproven"));
    regen.content_synthesized = 0;
    regen.prior_substitute_proven = 0;
    regen.synthesized_at_us = 0;
    assert(eq(pne_fg_substitute_arm(&x, &regen), "none"));
    assert(x.state == PNE_FG_SUB_ARMED && x.generation == 8);
    assert(!x.prior_substitute_proven);
    assert(x.proven_presentations == 3);  // load history kept
    assert(!pne_fg_substitute_may_present_generated(&x));
  }

  // A synthesized DONE whose proof never closed (real a
  // full interval after generated: pacing invalid) earns
  // no stage-3 re-arm and counts no presentation; the
  // refusal names the proof blocker. Same for a raw DONE
  // with invalid pacing arming stage 2.
  {
    PneFgSubstituteExec x;
    pne_fg_substitute_init(&x);
    auto in = arm_input();
    in.synthesis_opt_in = 1;
    in.content_synthesized = 1;
    in.prior_substitute_proven = 1;
    in.synthesized_at_us = in.now_us;
    assert(eq(pne_fg_substitute_arm(&x, &in), "none"));
    const PneFgSubstituteHookInput hook{3, 2, 1, 1010000, 12};
    assert(eq(pne_fg_substitute_hook_decide(&x, &hook), "none"));
    pne_fg_substitute_record_submit(&x, 1010000, 0, 0);
    assert(pne_fg_substitute_observe(&x, 7, 0, 3, 1066664));
    assert(pne_fg_substitute_observe(&x, 7, 0, 2,
                                     1066664 + 33332));
    assert(x.state == PNE_FG_SUB_DONE);
    assert(!pne_fg_substitute_may_present_generated(&x));
    assert(x.proven_presentations == 0);
    auto next = in;
    next.previous_sequence = 20;
    next.current_sequence = 21;
    next.submit_sequence = 22;
    assert(eq(pne_fg_substitute_arm_decide(&x, &next),
              "fg_substitute_pacing_invalid"));
  }

  // Re-registration between stage 1 and stage 2: the DONE
  // raw proof describes the old buffers, so synthesized
  // content in the new generation is refused by name, but
  // the raw stage-1 proof may re-arm there instead of FG
  // dying for the load. The old proof is not retained.
  {
    PneFgSubstituteExec x = submitted();
    assert(pne_fg_substitute_observe(&x, 7, 0, 3, 1066664));
    assert(pne_fg_substitute_observe(&x, 7, 0, 2, 1083330));
    assert(pne_fg_substitute_proven(&x));
    auto in = arm_input();
    in.generation = 8;
    in.synthesis_opt_in = 1;
    in.content_synthesized = 1;
    in.prior_substitute_proven = 1;
    in.synthesized_at_us = in.now_us;
    in.previous_sequence = 20;
    in.current_sequence = 21;
    in.submit_sequence = 22;
    assert(eq(pne_fg_substitute_arm_decide(&x, &in),
              "fg_substitute_prior_proof_unproven"));
    in.content_synthesized = 0;
    in.prior_substitute_proven = 0;
    assert(eq(pne_fg_substitute_arm(&x, &in), "none"));
    assert(x.state == PNE_FG_SUB_ARMED && x.generation == 8);
    assert(!x.prior_substitute_proven);
    assert(!pne_fg_substitute_may_present_generated(&x));
  }

  // Submit-phase race: arm misses its exact submit, game
  // flip passes through, exec returns to IDLE for a bounded
  // re-arm instead of latching the stage proof away.
  {
    PneFgSubstituteExec x = armed();
    const PneFgSubstituteHookInput late{3, 2, 1, 1010000, 13};
    assert(eq(pne_fg_substitute_hook_decide(&x, &late),
              "fg_substitute_submit_sequence_mismatch"));
    assert(x.state == PNE_FG_SUB_IDLE && x.arm_misses == 1);
    auto in = arm_input();
    in.previous_sequence = 12;
    in.current_sequence = 13;
    in.submit_sequence = 14;
    assert(eq(pne_fg_substitute_arm(&x, &in), "none"));
    assert(x.arm_misses == 1);
    // Identity mismatch still latches.
    const PneFgSubstituteHookInput wrong{9, 2, 1, 1010000, 14};
    assert(eq(pne_fg_substitute_hook_decide(&x, &wrong),
              "fg_substitute_handle_mismatch"));
    assert(x.state == PNE_FG_SUB_LATCHED);
  }
  // Present timeout scales with queue depth at arm time.
  {
    auto in = arm_input();
    in.pending_now = 8;
    in.max_pending = 8;
    PneFgSubstituteExec x;
    pne_fg_substitute_init(&x);
    assert(eq(pne_fg_substitute_arm(&x, &in), "none"));
    assert(x.present_timeout_us > 4 * in.interval_us);
  }

  // DONE by presents alone, before record_submit: the proof
  // does not close and may_present stays 0 until both flip
  // results are recorded; a late failed recording latches
  // instead of being silently dropped.
  {
    PneFgSubstituteExec x;
    pne_fg_substitute_init(&x);
    auto in = arm_input();
    in.synthesis_opt_in = 1;
    in.content_synthesized = 1;
    in.prior_substitute_proven = 1;
    in.synthesized_at_us = in.now_us;
    assert(eq(pne_fg_substitute_arm(&x, &in), "none"));
    const PneFgSubstituteHookInput hook{3, 2, 1, 1010000, 12};
    assert(eq(pne_fg_substitute_hook_decide(&x, &hook), "none"));
    assert(pne_fg_substitute_observe(&x, 7, 0, 3, 1066664));
    assert(pne_fg_substitute_observe(&x, 7, 0, 2, 1083330));
    assert(x.state == PNE_FG_SUB_DONE);
    assert(eq(pne_fg_substitute_proof_blocker(&x),
              "fg_substitute_awaiting_submit_record"));
    assert(!pne_fg_substitute_may_present_generated(&x));
    pne_fg_substitute_record_submit(&x, 1090000, 0, 0);
    assert(pne_fg_substitute_may_present_generated(&x));
    assert(pne_fg_substitute_may_present_generated_for_generation(
        &x, 7));
    assert(!pne_fg_substitute_may_present_generated_for_generation(
        &x, 8));
  }
  {
    PneFgSubstituteExec x = armed();
    const PneFgSubstituteHookInput hook{3, 2, 1, 1010000, 12};
    assert(eq(pne_fg_substitute_hook_decide(&x, &hook), "none"));
    assert(pne_fg_substitute_observe(&x, 7, 0, 3, 1066664));
    assert(pne_fg_substitute_observe(&x, 7, 0, 2, 1083330));
    pne_fg_substitute_record_submit(&x, 1090000, -1, -1);
    assert(x.state == PNE_FG_SUB_LATCHED);
    assert(eq(pne_fg_substitute_proof_blocker(&x),
              "fg_substitute_both_flips_failed"));
    assert(!pne_fg_substitute_may_present_generated(&x));
  }
  // Synthesis gate / decision / calibration accounting:
  // inconsistent matched counts, a 60 fps interval that can
  // never arm substitute, unqualified geometry, and
  // pre-measurement calibration blockers.
  {
    PneFgDecisionInput d{};
    d.config_mode = 1;
    d.substitute_opt_in = 1;
    d.synthesis_opt_in = 1;
    d.cadence_intervals = 40;
    d.cadence_jitter_us = 100;
    d.interval_us = 33332;
    d.synthesis_cost_us = 1000;
    d.calibration_blocks_total = 100;
    d.calibration_blocks_matched = 80;
    assert(pne_fg_decision_authorized(&d));
    auto bad = d;
    bad.calibration_blocks_matched = 101;  // matched > total
    assert(eq(pne_fg_decision_blocker(&bad),
              "fg_decision_motion_unproven"));
    bad = d;
    bad.interval_us = 16666;  // 60 fps: half off-vsync
    bad.synthesis_cost_us = 1000;
    assert(eq(pne_fg_decision_blocker(&bad),
              "fg_substitute_interval_too_short"));
    assert(!pne_fg_calibration_attempt_counts(
        "fg_synthesis_opt_in_missing"));
    assert(!pne_fg_calibration_attempt_counts(
        "fg_stage2_waiting_stage1_proof"));
    assert(!pne_fg_calibration_attempt_counts(
        "fg_cost_already_calibrated"));
    assert(pne_fg_calibration_attempt_counts("none"));
    assert(eq(pne_fg_calibration_blocker(1, 1, 1, 0, 3840, 2160,
                                         3840, 0, 1),
              "none"));
    assert(eq(pne_fg_calibration_blocker(1, 1, 1, 0, 3840, 2160,
                                         3841, 0, 1),
              "fg_synthesis_geometry_invalid"));  // tiled pitch
    assert(eq(pne_fg_calibration_blocker(1, 1, 1, 0, 100000,
                                         2160, 100000, 1, 1),
              "fg_synthesis_geometry_invalid"));
  }
  // Midpoint path untouched: its pending==0 requirement is
  // exactly as before (regression guard for this front).
  {
    PneFlipCadence cadence;
    pne_flip_cadence_reset(&cadence, 7);
    for (int i = 0; i < 40; ++i)
      pne_flip_cadence_add(&cadence, 7,
                           1000000 + (std::uint64_t)i * 33332);
    const PneOwnFlipPlanInput plan_in{
        1, &cadence, 7, 1, 1, 1, cadence.last_event_us + 1000};
    assert(eq(pne_own_flip_plan(&plan_in).blocker,
              "own_flip_pending_flips"));
  }
  return 0;
}
