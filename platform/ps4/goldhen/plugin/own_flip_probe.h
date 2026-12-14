#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
// Own-flip pacing evidence + submission planner. The v9 proof
// verifier only judged an executed flip after the fact and
// nothing measured whether a midpoint flip is even schedulable
// on this title, so own_flip stayed a blind "not executed".
// This tracker measures real flip-event cadence on device
// (same generation, sane intervals only) and the planner
// authorizes a midpoint submission only when every input is
// evidenced: SubmitFlip symbol resolved, >=30 stable intervals,
// no flips already pending, a distinct generated surface ready,
// and explicit opt-in. It never flips by itself and never
// relaxes the v9 executed-flip proof: planning ready is not
// presentation proven, and flipping a game buffer blind (the
// flicker Deniz rejected) stays impossible through this path.
#define PNE_OWN_FLIP_MIN_INTERVALS 30u
#define PNE_OWN_FLIP_MIN_INTERVAL_US 4000ull
#define PNE_OWN_FLIP_MAX_INTERVAL_US 50000ull
#define PNE_OWN_FLIP_SUBMIT_GUARD_US 1000ull

// Recent-window cadence: avg/jitter are judged on the last
// PNE_OWN_FLIP_MIN_INTERVALS intervals only. Device
// 2026-12-14: cumulative max-min jitter reached 16063 us
// from one hitch and could never decay, so cadence stayed
// unstable for the whole generation, the FG surface never
// prepared and substitute never armed -- a permanent latch
// from transient evidence. Same stability thresholds,
// judged on current pacing; a fresh hitch still blocks
// until it leaves the window.
#define PNE_FLIP_CADENCE_WINDOW 30u
typedef struct PneFlipCadence {
  uint64_t generation;
  uint64_t last_event_us;
  uint32_t intervals;
  uint64_t window[PNE_FLIP_CADENCE_WINDOW];
  uint32_t window_count;
  uint32_t window_head;
} PneFlipCadence;

static inline void pne_flip_cadence_reset(PneFlipCadence* c,
                                          uint64_t generation) {
  if (!c) return;
  c->generation = generation;
  c->last_event_us = 0;
  c->intervals = 0;
  c->window_count = 0;
  c->window_head = 0;
  for (uint32_t i = 0; i < PNE_FLIP_CADENCE_WINDOW; ++i)
    c->window[i] = 0;
}
// Feed one flip event. Generation change or an insane interval
// (loading hitch, menu, HDR transition) resets the streak:
// cadence evidence must be steady-state gameplay only.
static inline void pne_flip_cadence_add(PneFlipCadence* c,
                                        uint64_t generation,
                                        uint64_t event_us) {
  if (!c || !event_us) return;
  if (c->generation != generation) {
    pne_flip_cadence_reset(c, generation);
    c->last_event_us = event_us;
    return;
  }
  if (!c->last_event_us) {
    c->last_event_us = event_us;
    return;
  }
  if (event_us <= c->last_event_us) {
    pne_flip_cadence_reset(c, generation);
    c->last_event_us = event_us;
    return;
  }
  const uint64_t interval = event_us - c->last_event_us;
  c->last_event_us = event_us;
  if (interval < PNE_OWN_FLIP_MIN_INTERVAL_US ||
      interval > PNE_OWN_FLIP_MAX_INTERVAL_US) {
    pne_flip_cadence_reset(c, generation);
    c->last_event_us = event_us;
    return;
  }
  c->window[c->window_head] = interval;
  c->window_head =
      (c->window_head + 1u) % PNE_FLIP_CADENCE_WINDOW;
  if (c->window_count < PNE_FLIP_CADENCE_WINDOW)
    ++c->window_count;
  c->intervals++;
}
static inline uint64_t pne_flip_cadence_avg_us(
    const PneFlipCadence* c) {
  if (!c || !c->window_count) return 0;
  uint64_t sum = 0;
  for (uint32_t i = 0; i < c->window_count; ++i)
    sum += c->window[i];
  return sum / c->window_count;
}
static inline uint64_t pne_flip_cadence_jitter_us(
    const PneFlipCadence* c) {
  if (!c || !c->window_count) return 0;
  uint64_t lo = c->window[0], hi = c->window[0];
  for (uint32_t i = 1; i < c->window_count; ++i) {
    if (c->window[i] < lo) lo = c->window[i];
    if (c->window[i] > hi) hi = c->window[i];
  }
  return hi - lo;
}

typedef struct PneOwnFlipPlanInput {
  int submit_flip_resolved;
  const PneFlipCadence* cadence;
  uint64_t generation;
  int32_t num_flip_pending;
  int generated_surface_ready;
  int opt_in;
  uint64_t now_us;
} PneOwnFlipPlanInput;
typedef struct PneOwnFlipPlan {
  const char* blocker;
  uint64_t interval_us;
  uint64_t jitter_us;
  uint64_t midpoint_us;
  uint64_t submit_by_us;
} PneOwnFlipPlan;

static inline PneOwnFlipPlan pne_own_flip_plan(
    const PneOwnFlipPlanInput* in) {
  PneOwnFlipPlan p = {"own_flip_symbol_unresolved", 0, 0, 0, 0};
  if (!in || !in->submit_flip_resolved) return p;
  const PneFlipCadence* c = in->cadence;
  p.interval_us = pne_flip_cadence_avg_us(c);
  p.jitter_us = pne_flip_cadence_jitter_us(c);
  if (!c || !in->generation ||
      c->generation != in->generation ||
      c->intervals < PNE_OWN_FLIP_MIN_INTERVALS ||
      !p.interval_us) {
    p.blocker = "own_flip_cadence_unproven";
    return p;
  }
  // Stable = jitter within 1/8 of the frame interval and
  // 2 ms absolute; a midpoint flip inside worse jitter would
  // land visibly off-pace (flicker), so it stays blocked.
  if (p.jitter_us > p.interval_us / 8 || p.jitter_us > 2000ull) {
    p.blocker = "own_flip_cadence_unstable";
    return p;
  }
  if (in->num_flip_pending != 0) {
    p.blocker = "own_flip_pending_flips";
    return p;
  }
  if (!in->generated_surface_ready) {
    p.blocker = "own_flip_generated_surface_missing";
    return p;
  }
  if (!in->opt_in) {
    p.blocker = "own_flip_opt_in_missing";
    return p;
  }
  p.midpoint_us = c->last_event_us + p.interval_us / 2;
  p.submit_by_us =
      p.midpoint_us > PNE_OWN_FLIP_SUBMIT_GUARD_US
          ? p.midpoint_us - PNE_OWN_FLIP_SUBMIT_GUARD_US
          : 0;
  if (!in->now_us || in->now_us > p.submit_by_us) {
    p.blocker = "own_flip_midpoint_missed";
    return p;
  }
  p.blocker = "none";
  return p;
}
#ifdef __cplusplus
}
#endif
