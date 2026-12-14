#pragma once
#include <stdint.h>
#include <string.h>
#include "own_flip_exec.h"
#ifdef __cplusplus
extern "C" {
#endif
// FG pending-depth diagnosis + midpoint-phase decision (v13).
//
// Why pending=3 blocked the midpoint in v12, exactly: every
// pending sample was phase-locked to a flip instant (submit
// hook after the game's flip, flip-event thread at the event),
// and the planner was only evaluated at that same phase. So
// min_pending=3 proved "queue depth 3 at flip instants" and
// nothing about the rest of the interval: a queue that drains
// before the midpoint was indistinguishable from one that
// never drains, and even a drained queue could never be used
// because no decision ran between events. Surface preparation
// was also gated behind pending==0 at the event, so the
// generated surface could never exist before a midpoint
// window opened. None of that is evidence that midpoint
// presentation is impossible; it is missing phase evidence.
//
// This header supplies it, fail-closed, without relaxing any
// v12 requirement (submission still needs pending==0 AND
// gpu_pending==0 at the actual submit instant, stable cadence,
// qualified distinct surface, opt-in, copy budget, deadline):
//
// - Phase-bucketed pending evidence: samples are bucketed by
//   phase within the measured frame interval (0:event,
//   1:quarter, 2:midpoint, 3:three-quarter). The verdict
//   separates sampling-phase bias (coverage unproven) from a
//   queue that never drains at any phase (exact blocker:
//   inserting our flip queues behind the game's flips and
//   cannot present at the midpoint; the remaining FG paths
//   would be replacing/holding a game flip or rewriting the
//   repeated scanout frame in place, both unevidenced and NOT
//   implemented here) from a real zero window before the
//   midpoint that the phase decision below can use.
// - Surface preparation is decoupled from pending: preparing
//   (alloc/copy/register, no flip) is allowed once symbol +
//   stable cadence + opt-in hold, which the planner blockers
//   own_flip_pending_flips / generated_surface_missing already
//   imply. Presentation is unchanged.
// - Midpoint-phase decision: re-runs the unchanged planner +
//   executor decide with pending sampled at the quarter phase
//   (before submit_by), additionally requiring the displayed
//   buffer to be the same one the flip event reported, so the
//   proof's previous-present timestamp stays honest.
// - Midpoint/vsync arithmetic: a VSYNC flip can only present
//   on the vsync grid, so midpoint presentation additionally
//   needs interval/2 on that grid (e.g. 33.3 ms interval on a
//   16.7 ms grid). The grid period is not evidenced in this
//   repo, so it is an explicit input: 0 reports unproven and
//   nothing assumes 60 Hz.

#define PNE_FG_PHASE_BUCKETS 4u
#define PNE_FG_PHASE_MIN_SAMPLES 10u

typedef struct PneFgPendingPhase {
  uint64_t generation;
  uint32_t samples[PNE_FG_PHASE_BUCKETS];
  int32_t min_pending[PNE_FG_PHASE_BUCKETS];
  int32_t max_pending[PNE_FG_PHASE_BUCKETS];
  int32_t min_gpu_pending[PNE_FG_PHASE_BUCKETS];
  uint32_t total_samples;
  int32_t constant_pending;  // -1 once any sample differs
} PneFgPendingPhase;

static inline void pne_fg_pending_phase_reset(
    PneFgPendingPhase* d, uint64_t generation) {
  if (!d) return;
  memset(d, 0, sizeof(*d));
  d->generation = generation;
  d->constant_pending = -1;
  for (uint32_t i = 0; i < PNE_FG_PHASE_BUCKETS; ++i) {
    d->min_pending[i] = -1;
    d->max_pending[i] = -1;
    d->min_gpu_pending[i] = -1;
  }
}

// Phase bucket for a sample, or -1 when the sample cannot be
// placed honestly (no interval, before the event, or at/after
// the next expected event: that sample belongs to a later
// interval whose event we have not processed).
static inline int32_t pne_fg_phase_bucket(uint64_t last_event_us,
                                          uint64_t interval_us,
                                          uint64_t now_us) {
  if (!last_event_us || !interval_us || now_us < last_event_us)
    return -1;
  const uint64_t offset = now_us - last_event_us;
  if (offset >= interval_us) return -1;
  return (int32_t)((offset * PNE_FG_PHASE_BUCKETS) / interval_us);
}

// Feed one GetFlipStatus sample. Returns the bucket fed, or
// -1 when rejected (failed status, negative pending, stale
// generation sample outside the interval). Generation change
// resets: evidence never mixes registrations.
static inline int32_t pne_fg_pending_phase_add(
    PneFgPendingPhase* d, uint64_t generation,
    int32_t status_result, int32_t num_pending,
    int32_t num_gpu_pending, uint64_t last_event_us,
    uint64_t interval_us, uint64_t now_us) {
  if (!d || !generation || status_result != 0 ||
      num_pending < 0 || num_gpu_pending < 0)
    return -1;
  const int32_t bucket =
      pne_fg_phase_bucket(last_event_us, interval_us, now_us);
  if (bucket < 0) return -1;
  if (d->generation != generation)
    pne_fg_pending_phase_reset(d, generation);
  if (!d->samples[bucket] ||
      num_pending < d->min_pending[bucket])
    d->min_pending[bucket] = num_pending;
  if (num_pending > d->max_pending[bucket])
    d->max_pending[bucket] = num_pending;
  if (!d->samples[bucket] ||
      num_gpu_pending < d->min_gpu_pending[bucket])
    d->min_gpu_pending[bucket] = num_gpu_pending;
  ++d->samples[bucket];
  if (!d->total_samples)
    d->constant_pending = num_pending;
  else if (d->constant_pending != num_pending)
    d->constant_pending = -1;
  ++d->total_samples;
  return bucket;
}

static inline int pne_fg_pending_phase_coverage_proven(
    const PneFgPendingPhase* d) {
  if (!d) return 0;
  for (uint32_t i = 0; i < PNE_FG_PHASE_BUCKETS; ++i)
    if (d->samples[i] < PNE_FG_PHASE_MIN_SAMPLES) return 0;
  return 1;
}

// Exact named verdict for the log. A zero in bucket 1 or 2 is
// a usable pre-midpoint window; zero only at the event or
// three-quarter phase cannot feed a midpoint submission.
// v15: a distinct verdict when the flip-event bucket alone
// has enough samples but buckets 1-3 have none at all --
// that proves the inter-event (equeue-timeout wakeup) path
// never fired on device, which is a different fact from
// "samples exist but are sparse" (coverage_unproven). The
// v13 klog (coverage_unproven, min_pending=1) cannot
// distinguish the two: min_pending=1 may be bucket 0 alone.
// No verdict here relaxes pending==0 at submit.
static inline const char* pne_fg_pending_phase_verdict(
    const PneFgPendingPhase* d) {
  if (!pne_fg_pending_phase_coverage_proven(d)) {
    if (d && d->samples[0] >= PNE_FG_PHASE_MIN_SAMPLES &&
        d->samples[1] == 0 && d->samples[2] == 0 &&
        d->samples[3] == 0)
      return "fg_pending_phase_no_inter_event_samples";
    return "fg_pending_phase_coverage_unproven";
  }
  if (d->min_pending[1] == 0 || d->min_pending[2] == 0)
    return "fg_pending_zero_window_observed";
  if (d->min_pending[0] == 0 || d->min_pending[3] == 0)
    return "fg_pending_zero_only_outside_window";
  return "fg_pending_never_zero_queue_blocks_midpoint";
}

// Next phase-sample target inside the current interval:
// quarter, midpoint, three-quarter (bucket 0 is the event
// sample itself). sampled_mask bit i = bucket i already fed
// this interval. Returns 0 when no target remains / inputs
// cannot place one; the caller then waits for the next event.
static inline uint64_t pne_fg_phase_next_target_us(
    uint64_t last_event_us, uint64_t interval_us,
    uint32_t sampled_mask) {
  if (!last_event_us || !interval_us) return 0;
  for (uint32_t bucket = 1; bucket < PNE_FG_PHASE_BUCKETS;
       ++bucket) {
    if (sampled_mask & (1u << bucket)) continue;
    // Ceil so the target lands inside its bucket despite
    // integer truncation of interval/4.
    return last_event_us +
           (interval_us * bucket + PNE_FG_PHASE_BUCKETS - 1) /
               PNE_FG_PHASE_BUCKETS;
  }
  return 0;
}

// Surface preparation gate (no flip): opt-in, executor idle,
// not already prepared, and the planner already passed symbol
// + cadence (its pending/surface blockers are only reached
// after those checks). Pending depth does not gate preparing
// the surface; it still gates submitting it, unchanged.
static inline int pne_fg_surface_prep_allowed(
    const char* plan_blocker, int opt_in, int exec_idle,
    int already_prepared) {
  if (!plan_blocker || !opt_in || !exec_idle ||
      already_prepared)
    return 0;
  return strcmp(plan_blocker, "own_flip_pending_flips") == 0 ||
         strcmp(plan_blocker,
                "own_flip_generated_surface_missing") == 0;
}

// Midpoint on the vsync grid? period_us is evidenced display
// period input; 0 = unproven (never assumed). Aligned means
// interval/2 lands within interval/8 of a grid point and the
// interval spans at least two periods (a one-period interval's
// midpoint is between vsyncs by construction).
static inline const char* pne_fg_midpoint_vsync_class(
    uint64_t interval_us, uint64_t period_us) {
  if (!interval_us) return "fg_midpoint_interval_unproven";
  if (!period_us) return "fg_midpoint_vsync_period_unproven";
  if (interval_us < 2 * period_us - period_us / 8)
    return "fg_midpoint_between_vsyncs";
  const uint64_t midpoint = interval_us / 2;
  const uint64_t rem = midpoint % period_us;
  const uint64_t skew =
      rem > period_us / 2 ? period_us - rem : rem;
  return skew <= interval_us / 8
             ? "fg_midpoint_on_vsync_grid"
             : "fg_midpoint_between_vsyncs";
}

typedef struct PneFgMidpointInput {
  PneOwnFlipPlanInput plan;  // pending sampled at this phase
  int surface_qualified;
  int status_ok;
  int32_t current_buffer;    // displayed now (phase sample)
  int32_t event_current;     // displayed at the flip event
  int32_t game_start;
  int32_t game_num;
  int32_t num_gpu_pending;
  uint64_t measured_copy_us;
} PneFgMidpointInput;

// Authorize the one-shot submission from a pre-midpoint phase
// sample. This is the unchanged planner + executor decide,
// evaluated where a drained queue can actually be observed;
// every v12 requirement still applies at this instant, plus
// one phase-fit rule the shared executor budget cannot express:
// the executor's copy budget (copy + guard < interval/2) is
// exact for a submit at the flip event, but this decide runs
// at the quarter phase, where only submit_by - now remains.
// A copy that fits interval/2 yet not the remaining window
// would be authorized here and then aborted in
// own_flip_attempt_submit (and latch after 3 aborts), so the
// decide must not promise a submission it cannot deliver.
// The planner already proved now <= submit_by (else
// own_flip_midpoint_missed), so the subtraction cannot
// underflow; the submit-time check in main.c stays as the
// backstop against a slower-than-measured refresh copy.
static inline const char* pne_fg_midpoint_decide(
    const PneOwnFlipExec* x, const PneFgMidpointInput* in,
    PneOwnFlipPlan* plan_out) {
  if (!x || !in) return "fg_midpoint_input_missing";
  const PneOwnFlipPlan plan = pne_own_flip_plan(&in->plan);
  if (plan_out) *plan_out = plan;
  if (strcmp(plan.blocker, "none") != 0) return plan.blocker;
  if (!in->status_ok) return "own_flip_status_failed";
  if (in->current_buffer != in->event_current)
    return "fg_midpoint_current_advanced";
  const PneOwnFlipExecInput exec_in = {
      plan, in->surface_qualified, in->plan.opt_in,
      in->status_ok, in->current_buffer, in->game_start,
      in->game_num, in->num_gpu_pending,
      in->measured_copy_us, in->plan.generation};
  const char* decide = pne_own_flip_exec_decide(x, &exec_in);
  if (strcmp(decide, "none") != 0) return decide;
  if (in->measured_copy_us >
      plan.submit_by_us - in->plan.now_us)
    return "own_flip_copy_budget_unproven";
  return "none";
}
#ifdef __cplusplus
}
#endif
