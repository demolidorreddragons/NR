#pragma once
#include <stdint.h>
#include <string.h>
#include "own_flip_exec.h"
#ifdef __cplusplus
extern "C" {
#endif
// FG presentation by substituting the next game flip.
//
// Why this path exists: on device the flip queue never drains
// (fg_pending_never_zero_queue_blocks_midpoint, min_pending=1,
// max_zero_streak=0), so an extra own flip submitted between
// game flips always queues behind the game's flips and cannot
// present at the midpoint. The midpoint planner's pending==0
// requirement is NOT relaxed here; this is a different
// presentation slot. Instead of inserting a flip into the
// queue, the generated surface takes the queue slot of the
// game's next flip: the SubmitAndFlip hook passes the
// generated index in place of the game's displayBufferIndex
// (the game's command buffers still execute first, rendering
// the real frame into the game's buffer), and the game's real
// index is submitted immediately behind it with
// sceVideoOutSubmitFlip. Queue order is therefore
// generated -> real regardless of queue depth, the generated
// frame presents in the slot the real frame would have taken,
// and the real frame presents one vsync later: a constant
// half-interval delay, the standard FG latency trade, instead
// of a midpoint insertion the queue depth makes impossible.
//
// Fail-closed, OFF by default, one-shot per load:
// - Its own exact-token opt-in file, absent by default,
//   separate from the own-flip and FG-synthesis opt-ins.
//   With no opt-in nothing is armed and the submit hook is a
//   pure passthrough (one atomic load).
// - Arming additionally requires: SubmitFlip resolved, >=30
//   stable cadence intervals, queue-never-zero evidence
//   (>=30 pending samples, min_pending>=1, no zero streak --
//   if the queue drains, the midpoint path is the right one
//   and substitution must not pre-empt it), a qualified owned
//   generated surface outside the game range, a measured
//   content-refresh copy inside half the interval, and an
//   interval long enough that half of it can land on a vsync
//   (>=25 ms; a 60 fps title's half interval is between
//   vsyncs by construction).
// - Content honesty: with the FG-synthesis opt-in on, only
//   actually synthesized content may be armed; a raw copy is
//   never presented as a generated frame. With synthesis off
//   the armed content is the raw-copy proof frame and
//   may_present_generated stays 0 even when the substitution
//   proof closes -- the proof then covers queue order and
//   pacing only, not generated content.
// - The arm expires after two intervals. Any mismatch at the
//   hook (handle, index range, flip mode, expiry) passes the
//   game's flip through untouched and latches: at most one
//   substitution attempt per load, never a flicker loop.
// - If the substituted flip fails, the caller submits the
//   real index as the plain-flip fallback; if the real flip
//   behind a successful generated flip fails, that is latched
//   as fg_substitute_real_flip_failed (the one outcome that
//   can drop a real frame, named loudly in the log).
// - Proof is assembled only from observed flip events:
//   generated present, then the substituted real index as the
//   very next present, spaced half an interval (+-1/8).
//   Submitting is not proof.

#define PNE_FG_SUBSTITUTE_OPT_IN_TOKEN \
  "fg_substitute_flip_opt_in=1"
// Distinct flipArg for the real flip queued behind the
// generated one, so status correlation can tell it apart.
#define PNE_FG_SUBSTITUTE_REAL_ARG 0x4e520002ll
#define PNE_FG_SUBSTITUTE_MIN_INTERVAL_US 25000ull
#define PNE_FG_SUBSTITUTE_MIN_PENDING_SAMPLES 30u
#define PNE_FG_SUBSTITUTE_ARM_EXPIRY_INTERVALS 2ull
#define PNE_FG_SUBSTITUTE_PRESENT_TIMEOUT_INTERVALS 4ull

// Exact token only, optional single trailing newline.
static inline int pne_fg_substitute_opt_in_parse(
    const char* text, uint32_t length) {
  if (!text || !length) return 0;
  const uint32_t token_len =
      (uint32_t)(sizeof(PNE_FG_SUBSTITUTE_OPT_IN_TOKEN) - 1);
  if (length == token_len + 1 && text[token_len] == '\n')
    length = token_len;
  if (length != token_len) return 0;
  return memcmp(text, PNE_FG_SUBSTITUTE_OPT_IN_TOKEN,
                token_len) == 0;
}

typedef enum PneFgSubstituteState {
  PNE_FG_SUB_IDLE = 0,
  PNE_FG_SUB_ARMED = 1,      // next game flip is substituted
  PNE_FG_SUB_SUBMITTED = 2,  // generated+real queued
  PNE_FG_SUB_PRESENTED = 3,  // generated seen, awaiting real
  PNE_FG_SUB_DONE = 4,       // proof assembled (judge below)
  PNE_FG_SUB_LATCHED = 5,    // failed/aborted: never again
} PneFgSubstituteState;

typedef struct PneFgSubstituteExec {
  PneFgSubstituteState state;
  const char* latch_blocker;
  uint64_t generation;
  int32_t handle;
  int32_t game_start;
  int32_t game_num;
  int32_t generated_index;
  int32_t real_index;  // substituted game index, -1 pre-hook
  int32_t previous_index;
  uint64_t interval_us;
  uint64_t arm_us;
  uint64_t expires_us;
  uint64_t submit_us;
  uint64_t generated_present_us;
  uint64_t real_present_us;
  int generated_flip_result;
  int real_flip_result;
  int content_synthesized;
} PneFgSubstituteExec;

static inline void pne_fg_substitute_init(
    PneFgSubstituteExec* x) {
  if (!x) return;
  memset(x, 0, sizeof(*x));
  x->state = PNE_FG_SUB_IDLE;
  x->latch_blocker = "none";
  x->generated_index = -1;
  x->real_index = -1;
  x->previous_index = -1;
}
static inline void pne_fg_substitute_latch(
    PneFgSubstituteExec* x, const char* blocker) {
  if (!x) return;
  x->state = PNE_FG_SUB_LATCHED;
  x->latch_blocker = blocker;
}

typedef struct PneFgSubstituteArmInput {
  int opt_in;
  int submit_flip_resolved;
  int surface_qualified;
  uint64_t generation;
  int32_t handle;
  int32_t game_start;
  int32_t game_num;
  int32_t generated_index;
  int32_t current_buffer;
  uint32_t cadence_intervals;
  uint64_t interval_us;
  uint64_t jitter_us;
  uint32_t pending_samples;
  int32_t min_pending;
  uint32_t max_zero_streak;
  uint64_t measured_copy_us;
  int synthesis_opt_in;
  int content_synthesized;
  uint64_t now_us;
} PneFgSubstituteArmInput;

// "none" only when the next game flip may be substituted.
// Every input is evidence the caller actually holds; zero is
// the honest default and blocks.
static inline const char* pne_fg_substitute_arm_decide(
    const PneFgSubstituteExec* x,
    const PneFgSubstituteArmInput* in) {
  if (!x || !in) return "fg_substitute_input_missing";
  if (x->state == PNE_FG_SUB_LATCHED) return x->latch_blocker;
  if (x->state != PNE_FG_SUB_IDLE)
    return "fg_substitute_already_attempted";
  if (!in->opt_in) return "fg_substitute_opt_in_missing";
  if (!in->submit_flip_resolved)
    return "fg_substitute_symbol_unresolved";
  if (!in->generation || in->handle <= 0)
    return "fg_substitute_registration_unproven";
  if (in->cadence_intervals < PNE_OWN_FLIP_MIN_INTERVALS ||
      !in->interval_us ||
      in->jitter_us > in->interval_us / 8 ||
      in->jitter_us > 2000ull)
    return "fg_substitute_cadence_unstable";
  if (in->interval_us < PNE_FG_SUBSTITUTE_MIN_INTERVAL_US)
    return "fg_substitute_interval_too_short";
  // Substitution is only for a queue that never drains. If
  // pending==0 was ever observed, the midpoint path owns
  // presentation and this path must not pre-empt it.
  if (in->pending_samples <
          PNE_FG_SUBSTITUTE_MIN_PENDING_SAMPLES ||
      in->min_pending < 1 || in->max_zero_streak != 0)
    return "fg_substitute_pending_evidence_unproven";
  if (!in->surface_qualified)
    return "fg_substitute_generated_surface_missing";
  if (in->game_start < 0 || in->game_num < 2 ||
      in->game_num > 16 ||
      in->generated_index != in->game_start + in->game_num ||
      in->current_buffer < in->game_start ||
      in->current_buffer >= in->game_start + in->game_num)
    return "fg_substitute_surface_invalid";
  if (!pne_own_flip_copy_budget_ok(in->measured_copy_us,
                                   in->interval_us))
    return "fg_substitute_copy_budget_unproven";
  if (in->synthesis_opt_in && !in->content_synthesized)
    return "fg_substitute_synthesis_blocked";
  if (!in->now_us) return "fg_substitute_clock_unproven";
  return "none";
}

// Arm the one-shot substitution. Returns the decide blocker;
// on "none" the exec is ARMED until expires_us.
static inline const char* pne_fg_substitute_arm(
    PneFgSubstituteExec* x,
    const PneFgSubstituteArmInput* in) {
  const char* blocker = pne_fg_substitute_arm_decide(x, in);
  if (strcmp(blocker, "none") != 0) return blocker;
  x->state = PNE_FG_SUB_ARMED;
  x->generation = in->generation;
  x->handle = in->handle;
  x->game_start = in->game_start;
  x->game_num = in->game_num;
  x->generated_index = in->generated_index;
  x->previous_index = in->current_buffer;
  x->interval_us = in->interval_us;
  x->arm_us = in->now_us;
  x->expires_us = in->now_us +
      PNE_FG_SUBSTITUTE_ARM_EXPIRY_INTERVALS * in->interval_us;
  x->content_synthesized = in->content_synthesized;
  return "none";
}

typedef struct PneFgSubstituteHookInput {
  int32_t handle;
  int32_t display_index;   // game's index for this flip
  int flip_mode_is_vsync;  // caller compares the constant
  uint64_t now_us;
} PneFgSubstituteHookInput;

// Decide at the SubmitAndFlip hook. "none" = substitute this
// flip (pass generated_index, then queue display_index
// behind it). Anything else = pass the game's flip through
// untouched; a mismatch also latches so a stale arm can never
// fire on a later, unrelated flip.
static inline const char* pne_fg_substitute_hook_decide(
    PneFgSubstituteExec* x,
    const PneFgSubstituteHookInput* in) {
  if (!x || !in) return "fg_substitute_input_missing";
  if (x->state == PNE_FG_SUB_LATCHED) return x->latch_blocker;
  if (x->state != PNE_FG_SUB_ARMED)
    return "fg_substitute_not_armed";
  const char* blocker = NULL;
  if (!in->now_us || in->now_us > x->expires_us)
    blocker = "fg_substitute_arm_expired";
  else if (in->handle != x->handle)
    blocker = "fg_substitute_handle_mismatch";
  else if (in->display_index < x->game_start ||
           in->display_index >= x->game_start + x->game_num ||
           in->display_index == x->generated_index)
    blocker = "fg_substitute_index_out_of_range";
  else if (!in->flip_mode_is_vsync)
    blocker = "fg_substitute_flip_mode_unproven";
  if (blocker) {
    pne_fg_substitute_latch(x, blocker);
    return blocker;
  }
  x->real_index = in->display_index;
  // Consumed: leave ARMED now so the flip thread's arm-expiry
  // latch cannot race the in-flight submission; record_submit
  // below only fills in the two results.
  x->state = PNE_FG_SUB_SUBMITTED;
  x->submit_us = in->now_us;
  return "none";
}

// Record both submission results from the hook. The caller
// always attempts the real flip: behind the generated flip
// on success, as the plain-flip fallback on failure.
static inline void pne_fg_substitute_record_submit(
    PneFgSubstituteExec* x, uint64_t submit_us,
    int generated_flip_result, int real_flip_result) {
  // SUBMITTED (just consumed) or PRESENTED (the generated
  // present was observed before the hook finished recording):
  // either way the results are recorded, and a failure still
  // latches over an early present.
  if (!x || (x->state != PNE_FG_SUB_SUBMITTED &&
             x->state != PNE_FG_SUB_PRESENTED))
    return;
  if (submit_us) x->submit_us = submit_us;
  x->generated_flip_result = generated_flip_result;
  x->real_flip_result = real_flip_result;
  if (generated_flip_result == 0 && real_flip_result == 0) {
    // Keep SUBMITTED or PRESENTED, whichever observe reached.
  } else if (generated_flip_result != 0 &&
             real_flip_result == 0) {
    pne_fg_substitute_latch(
        x, "fg_substitute_generated_flip_failed");
  } else if (generated_flip_result == 0) {
    pne_fg_substitute_latch(x, "fg_substitute_real_flip_failed");
  } else {
    pne_fg_substitute_latch(x, "fg_substitute_both_flips_failed");
  }
}

// Feed one flip event after submission. Returns 1 when the
// event changed state (caller logs / skips cadence), else 0.
// Game presents queued ahead of the generated flip are
// expected (pending>=1) and ignored until the timeout; the
// present immediately after the generated one must be the
// substituted real index, anything else breaks queue order.
static inline int pne_fg_substitute_observe(
    PneFgSubstituteExec* x, uint64_t generation,
    int32_t status_result, int32_t current_buffer,
    uint64_t event_us) {
  if (!x || (x->state != PNE_FG_SUB_SUBMITTED &&
             x->state != PNE_FG_SUB_PRESENTED))
    return 0;
  if (!generation || generation != x->generation) {
    pne_fg_substitute_latch(x, "fg_substitute_stale_generation");
    return 1;
  }
  if (!event_us) return 0;
  if (x->state == PNE_FG_SUB_SUBMITTED) {
    if (status_result == 0 &&
        current_buffer == x->generated_index) {
      x->generated_present_us = event_us;
      x->state = PNE_FG_SUB_PRESENTED;
      return 1;
    }
    if (x->interval_us && event_us > x->submit_us &&
        event_us - x->submit_us >
            PNE_FG_SUBSTITUTE_PRESENT_TIMEOUT_INTERVALS *
                x->interval_us) {
      pne_fg_substitute_latch(x, "fg_substitute_present_timeout");
      return 1;
    }
    return 0;
  }
  // PRESENTED: next present must be the substituted real.
  if (status_result == 0 && current_buffer == x->real_index) {
    x->real_present_us = event_us;
    x->state = PNE_FG_SUB_DONE;
    return 1;
  }
  if (x->interval_us &&
      event_us > x->generated_present_us &&
      event_us - x->generated_present_us >
          PNE_FG_SUBSTITUTE_PRESENT_TIMEOUT_INTERVALS *
              x->interval_us) {
    pne_fg_substitute_latch(x, "fg_substitute_real_timeout");
    return 1;
  }
  if (status_result != 0) return 0;
  pne_fg_substitute_latch(x, "fg_substitute_queue_order_broken");
  return 1;
}

// Proof verdict over observed evidence only: generated
// presented, substituted real presented immediately after,
// spaced half an interval within the cadence stability bound
// (1/8 interval). A VSYNC flip presenting the real frame a
// full interval later (generated held two vsyncs) correctly
// fails pacing.
static inline const char* pne_fg_substitute_proof_blocker(
    const PneFgSubstituteExec* x) {
  if (!x || x->state == PNE_FG_SUB_IDLE)
    return "fg_substitute_not_executed";
  if (x->state == PNE_FG_SUB_LATCHED) return x->latch_blocker;
  if (x->state == PNE_FG_SUB_ARMED)
    return "fg_substitute_awaiting_flip";
  if (x->state == PNE_FG_SUB_SUBMITTED)
    return "fg_substitute_awaiting_present";
  if (x->state == PNE_FG_SUB_PRESENTED)
    return "fg_substitute_awaiting_real";
  if (!x->interval_us || !x->generated_present_us ||
      x->real_present_us <= x->generated_present_us)
    return "fg_substitute_pacing_invalid";
  const uint64_t spacing =
      x->real_present_us - x->generated_present_us;
  const uint64_t half = x->interval_us / 2;
  const uint64_t tolerance = x->interval_us / 8;
  const uint64_t skew =
      spacing > half ? spacing - half : half - spacing;
  if (skew > tolerance) return "fg_substitute_pacing_invalid";
  return "none";
}
static inline int pne_fg_substitute_proven(
    const PneFgSubstituteExec* x) {
  const char* b = pne_fg_substitute_proof_blocker(x);
  return b[0] == 'n' && b[1] == 'o' && b[2] == 'n' && b[3] == 'e';
}
// Generated-content presentation is authorized only by a
// closed proof over synthesized content. A raw-copy proof
// frame proves queue order/pacing and nothing about FG.
static inline int pne_fg_substitute_may_present_generated(
    const PneFgSubstituteExec* x) {
  return x && x->content_synthesized &&
         pne_fg_substitute_proven(x);
}
#ifdef __cplusplus
}
#endif
