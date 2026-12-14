// Host tests for fg_pending_diag.h: phase-bucketed pending
// evidence, surface-prep decoupling, midpoint/vsync arithmetic
// and the pre-midpoint phase decision. Synthetic samples only:
// they prove the diagnosis/decision logic, never presentation
// on the console. pending==0 at submit is never relaxed.
#include "fg_pending_diag.h"
#include <cassert>
#include <cstdint>
#include <cstring>
namespace {
bool eq(const char* a, const char* b) { return std::strcmp(a, b) == 0; }
constexpr uint64_t kInterval = 33332;  // 30 fps title shape
void feed(PneFgPendingPhase* d, uint64_t gen, int32_t pending,
          int32_t gpu, uint64_t last, uint64_t now) {
  assert(pne_fg_pending_phase_add(d, gen, 0, pending, gpu, last,
                                  kInterval, now) >= 0);
}
void feed_all_phases(PneFgPendingPhase* d, int32_t p0, int32_t p1,
                     int32_t p2, int32_t p3) {
  for (uint32_t i = 0; i < PNE_FG_PHASE_MIN_SAMPLES; ++i) {
    const uint64_t last = 1000000 + i * kInterval;
    feed(d, 2, p0, 1, last, last);
    feed(d, 2, p1, 1, last, last + (kInterval + 3) / 4);
    feed(d, 2, p2, 1, last, last + kInterval / 2);
    feed(d, 2, p3, 1, last, last + (kInterval * 3) / 4);
  }
}
PneFlipCadence stable_cadence() {
  PneFlipCadence c{};
  pne_flip_cadence_reset(&c, 2);
  uint64_t t = 1000000;
  pne_flip_cadence_add(&c, 2, t);
  for (int i = 0; i < 40; ++i) {
    t += kInterval;
    pne_flip_cadence_add(&c, 2, t);
  }
  return c;
}
}  // namespace
int main() {
  // Phase bucketing: quarter boundaries, stale/future rejected.
  assert(pne_fg_phase_bucket(1000, kInterval, 1000) == 0);
  assert(pne_fg_phase_bucket(1000, kInterval,
                             1000 + (kInterval + 3) / 4) == 1);
  assert(pne_fg_phase_bucket(1000, kInterval,
                             1000 + kInterval / 2) == 2);
  assert(pne_fg_phase_bucket(1000, kInterval,
                             1000 + (kInterval * 3) / 4) == 3);
  assert(pne_fg_phase_bucket(1000, kInterval, 999) == -1);
  assert(pne_fg_phase_bucket(1000, kInterval,
                             1000 + kInterval) == -1);
  assert(pne_fg_phase_bucket(0, kInterval, 1000) == -1);
  assert(pne_fg_phase_bucket(1000, 0, 1000) == -1);

  // v12 evidence shape: pending=3 at flip instants only.
  // Under the v15 rule this is no_inter_event_samples, NOT
  // coverage_unproven: bucket 0 alone has >= 10 samples and
  // buckets 1-3 have none, which proves the inter-event
  // (timeout-wakeup) path never fired -- the same shape the
  // v15 scenario below pins with pending=1. Sparse
  // inter-event samples (next scenario) stay
  // coverage_unproven.
  PneFgPendingPhase event_only{};
  pne_fg_pending_phase_reset(&event_only, 2);
  for (uint32_t i = 0; i < 30; ++i) {
    const uint64_t last = 1000000 + i * kInterval;
    feed(&event_only, 2, 3, 1, last, last);
  }
  assert(eq(pne_fg_pending_phase_verdict(&event_only),
            "fg_pending_phase_no_inter_event_samples"));
  assert(event_only.constant_pending == 3);

  // v15: bucket 0 alone has >= 10 samples but buckets 1-3
  // have none: the inter-event (timeout-wakeup) path never
  // fired. That is a distinct verdict from sparse coverage --
  // it proves the sampling path itself is dead on device,
  // not that the queue merely drains slowly.
  PneFgPendingPhase event_only_v15{};
  pne_fg_pending_phase_reset(&event_only_v15, 2);
  for (uint32_t i = 0; i < 30; ++i) {
    const uint64_t last = 1000000 + i * kInterval;
    feed(&event_only_v15, 2, 1, 1, last, last);
  }
  assert(eq(pne_fg_pending_phase_verdict(&event_only_v15),
            "fg_pending_phase_no_inter_event_samples"));
  assert(event_only_v15.min_pending[0] == 1);

  // Sparse inter-event samples (some, but < 10 per bucket)
  // stay coverage-unproven, not no-inter-event-samples.
  PneFgPendingPhase sparse{};
  pne_fg_pending_phase_reset(&sparse, 2);
  for (uint32_t i = 0; i < 30; ++i) {
    const uint64_t last = 1000000 + i * kInterval;
    feed(&sparse, 2, 3, 1, last, last);
    if (i < 3)
      feed(&sparse, 2, 1, 1, last, last + (kInterval + 3) / 4);
  }
  assert(eq(pne_fg_pending_phase_verdict(&sparse),
            "fg_pending_phase_coverage_unproven"));

  // pending=3 at every phase: exact blocker, queue never
  // drains, midpoint insertion queues behind game flips.
  PneFgPendingPhase never_zero{};
  pne_fg_pending_phase_reset(&never_zero, 2);
  feed_all_phases(&never_zero, 3, 3, 3, 3);
  assert(pne_fg_pending_phase_coverage_proven(&never_zero));
  assert(eq(pne_fg_pending_phase_verdict(&never_zero),
            "fg_pending_never_zero_queue_blocks_midpoint"));
  assert(never_zero.constant_pending == 3);

  // Queue drains before the midpoint: usable zero window even
  // though the flip-instant sample is still pending=3.
  PneFgPendingPhase window{};
  pne_fg_pending_phase_reset(&window, 2);
  feed_all_phases(&window, 3, 0, 0, 2);
  assert(eq(pne_fg_pending_phase_verdict(&window),
            "fg_pending_zero_window_observed"));
  assert(window.constant_pending == -1);
  assert(window.min_pending[0] == 3 && window.min_pending[1] == 0);

  // Zero only after the midpoint cannot feed a submission.
  PneFgPendingPhase late{};
  pne_fg_pending_phase_reset(&late, 2);
  feed_all_phases(&late, 3, 2, 1, 0);
  assert(eq(pne_fg_pending_phase_verdict(&late),
            "fg_pending_zero_only_outside_window"));

  // Failed status / negative pending / generation change never
  // pollute or mix evidence.
  PneFgPendingPhase guard{};
  pne_fg_pending_phase_reset(&guard, 2);
  assert(pne_fg_pending_phase_add(&guard, 2, -1, 0, 0, 1000,
                                  kInterval, 1000) == -1);
  assert(pne_fg_pending_phase_add(&guard, 2, 0, -1, 0, 1000,
                                  kInterval, 1000) == -1);
  // Unknown registration (generation 0) is not evidence.
  assert(pne_fg_pending_phase_add(&guard, 0, 0, 0, 0, 1000,
                                  kInterval, 1000) == -1);
  feed(&guard, 2, 3, 1, 1000, 1000);
  feed(&guard, 3, 0, 0, 2000, 2000);
  assert(guard.generation == 3 && guard.total_samples == 1 &&
         guard.min_pending[0] == 0);

  // Phase-sample scheduler: quarter, midpoint, three-quarter.
  assert(pne_fg_phase_next_target_us(1000, kInterval, 1u << 0) ==
         1000 + (kInterval + 3) / 4);
  assert(pne_fg_phase_next_target_us(
             1000, kInterval, (1u << 0) | (1u << 1)) ==
         1000 + kInterval / 2);
  assert(pne_fg_phase_next_target_us(1000, kInterval, 0xfu) == 0);
  assert(pne_fg_phase_next_target_us(0, kInterval, 0) == 0);

  // Surface prep decoupled from pending, still opt-in + idle +
  // symbol/cadence already proven by the planner blocker.
  assert(pne_fg_surface_prep_allowed("own_flip_pending_flips", 1,
                                     1, 0));
  assert(pne_fg_surface_prep_allowed(
      "own_flip_generated_surface_missing", 1, 1, 0));
  assert(!pne_fg_surface_prep_allowed("own_flip_pending_flips", 0,
                                      1, 0));
  assert(!pne_fg_surface_prep_allowed("own_flip_pending_flips", 1,
                                      0, 0));
  assert(!pne_fg_surface_prep_allowed("own_flip_pending_flips", 1,
                                      1, 1));
  assert(!pne_fg_surface_prep_allowed(
      "own_flip_cadence_unstable", 1, 1, 0));
  assert(!pne_fg_surface_prep_allowed(
      "own_flip_symbol_unresolved", 1, 1, 0));
  assert(!pne_fg_surface_prep_allowed(nullptr, 1, 1, 0));

  // Midpoint/vsync arithmetic: period is evidence, not assumed.
  assert(eq(pne_fg_midpoint_vsync_class(33333, 0),
            "fg_midpoint_vsync_period_unproven"));
  assert(eq(pne_fg_midpoint_vsync_class(0, 16666),
            "fg_midpoint_interval_unproven"));
  assert(eq(pne_fg_midpoint_vsync_class(33332, 16666),
            "fg_midpoint_on_vsync_grid"));
  assert(eq(pne_fg_midpoint_vsync_class(16666, 16666),
            "fg_midpoint_between_vsyncs"));
  assert(eq(pne_fg_midpoint_vsync_class(49998, 16666),
            "fg_midpoint_between_vsyncs"));

  // Pre-midpoint phase decision: pending=3 at the event blocks
  // (unchanged), pending=0 sampled at the quarter phase with
  // every other gate closed authorizes the one-shot submit.
  PneFlipCadence cadence = stable_cadence();
  PneOwnFlipExec exec{};
  pne_own_flip_exec_init(&exec);
  PneFgMidpointInput in{};
  in.plan.submit_flip_resolved = 1;
  in.plan.cadence = &cadence;
  in.plan.generation = 2;
  in.plan.num_flip_pending = 3;
  in.plan.generated_surface_ready = 1;
  in.plan.opt_in = 1;
  in.plan.now_us = cadence.last_event_us + (kInterval + 3) / 4;
  in.surface_qualified = 1;
  in.status_ok = 1;
  in.current_buffer = 1;
  in.event_current = 1;
  in.game_start = 0;
  in.game_num = 3;
  in.num_gpu_pending = 0;
  in.measured_copy_us = 2000;
  PneOwnFlipPlan plan{};
  assert(eq(pne_fg_midpoint_decide(&exec, &in, &plan),
            "own_flip_pending_flips"));
  in.plan.num_flip_pending = 0;
  assert(eq(pne_fg_midpoint_decide(&exec, &in, &plan), "none"));
  assert(plan.midpoint_us ==
         cadence.last_event_us + kInterval / 2);
  assert(in.plan.now_us <= plan.submit_by_us);

  // Every other gate still blocks at the phase sample: gpu
  // pending, advanced current, missing opt-in/surface, copy
  // budget, missed deadline, latched executor.
  PneFgMidpointInput bad = in;
  bad.num_gpu_pending = 1;
  assert(eq(pne_fg_midpoint_decide(&exec, &bad, nullptr),
            "own_flip_gpu_pending"));
  bad = in;
  bad.current_buffer = 2;
  assert(eq(pne_fg_midpoint_decide(&exec, &bad, nullptr),
            "fg_midpoint_current_advanced"));
  bad = in;
  bad.plan.opt_in = 0;
  assert(eq(pne_fg_midpoint_decide(&exec, &bad, nullptr),
            "own_flip_opt_in_missing"));
  bad = in;
  bad.surface_qualified = 0;
  bad.plan.generated_surface_ready = 0;
  assert(eq(pne_fg_midpoint_decide(&exec, &bad, nullptr),
            "own_flip_generated_surface_missing"));
  bad = in;
  bad.measured_copy_us = 0;
  assert(eq(pne_fg_midpoint_decide(&exec, &bad, nullptr),
            "own_flip_copy_budget_unproven"));
  // Phase-fit: the shared executor budget (copy + guard <
  // interval/2) passes a 10000 us copy on a 33332 us interval,
  // but the quarter-phase sample leaves only submit_by - now
  // = 7333 us before the deadline, so the decide must block
  // instead of authorizing a submission the refresh copy
  // cannot finish in time. A copy of exactly the remaining
  // window still authorizes.
  bad = in;
  bad.measured_copy_us = 10000;
  assert(eq(pne_fg_midpoint_decide(&exec, &bad, nullptr),
            "own_flip_copy_budget_unproven"));
  bad = in;
  bad.measured_copy_us = 7333;
  assert(eq(pne_fg_midpoint_decide(&exec, &bad, nullptr),
            "none"));
  bad = in;
  bad.plan.now_us = cadence.last_event_us + kInterval / 2;
  assert(eq(pne_fg_midpoint_decide(&exec, &bad, nullptr),
            "own_flip_midpoint_missed"));
  bad = in;
  bad.status_ok = 0;
  assert(eq(pne_fg_midpoint_decide(&exec, &bad, nullptr),
            "own_flip_status_failed"));
  PneOwnFlipExec latched{};
  pne_own_flip_exec_init(&latched);
  pne_own_flip_exec_latch(&latched, "own_flip_failed");
  assert(eq(pne_fg_midpoint_decide(&latched, &in, nullptr),
            "own_flip_failed"));
  assert(eq(pne_fg_midpoint_decide(nullptr, &in, nullptr),
            "fg_midpoint_input_missing"));
  return 0;
}
