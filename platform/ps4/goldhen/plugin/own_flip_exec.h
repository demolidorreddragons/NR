#pragma once
#include <stdint.h>
#include <string.h>
#include "own_flip_probe.h"
#include "neural_fg_proofs.h"
#ifdef __cplusplus
extern "C" {
#endif
// Own-flip executor: preparation, one-shot submission decision
// and executed-flip proof assembly. Wired into the flip-event
// thread in main.c (v12): opt-in file read once per load,
// pending evidence logged per generation, surface prepared
// only behind opt-in + planner generated_surface_missing, one
// submission only when decide closes. With pending=3 observed
// on device nothing is allocated, registered or flipped.
// Pure logic shared by
// plugin main.c and host tests; it never calls VideoOut.
//
// Why this layer exists: the v10 planner could only name
// own_flip_pending_flips / generated_surface_missing /
// opt_in_missing forever, because nothing could ever supply
// the surface or the opt-in, and nothing recorded how deep
// the game's flip queue actually stays. This header supplies
// the missing evidence machinery, fail-closed at each step:
//
// - Opt-in is an exact-token file, absent by default. The
//   render-config store is NOT reused: an unknown key there
//   would read as corrupt and reset Deniz's profile.
// - Pending evidence tracks min/max numFlipPending and
//   numGpuFlipPending per generation. Device evidence so far
//   is pending=3 at flip events: a SubmitFlip queued behind
//   three pending game flips cannot present at the midpoint,
//   so the planner's pending==0 requirement is NOT relaxed.
//   If min_pending never reaches 0, that log line is the
//   exact blocker for this title's presentation path.
// - The generated surface is qualified only outside the
//   game's registered index range, with the game's exact
//   attribute, a distinct address and a size covering
//   pitch*height*4. Preparation (alloc/copy/register on the
//   game handle) is itself gated: main.c only prepares when
//   the planner already reports generated_surface_missing,
//   which implies symbol resolved, stable cadence and
//   pending==0 at that event, plus opt-in. With pending=3
//   nothing is allocated, registered or flipped.
// - Submission is one-shot per load: after one attempt (or a
//   generation change) the executor latches and never flips
//   again, so a wrong queue assumption costs at most one
//   duplicated frame, never a flicker loop. Content is by
//   default a raw copy of the currently displayed buffer
//   (same attribute / tiling, byte copy); synthesized
//   content replaces it only behind the separate FG
//   synthesis opt-in with every synthesis gate closed
//   (fg_synthesis_gate.h), and a blocked synthesis aborts
//   instead of falling back to the copy. Either way this
//   midpoint attempt is a flip/pacing proof only:
//   may_present_generated stays 0 for raw-copy and
//   synthesized content alike (substitute mode is the only
//   generated-presentation authorization), and the proof
//   below never counts the copy as a generated frame or
//   as FPS. Refreshed at the attempt event and only
//   submitted if the measured refresh fits before the
//   planner's submit_by deadline. A stale or blank surface
//   is never flipped.
// - Proof is assembled only from observed flip events:
//   previous game present, generated present
//   (currentBuffer == generated index), next game present
//   (plain-flip fallback). The v9 verifier in
//   neural_fg_proofs.h judges it unchanged; submitting is
//   not proof, and a VSYNC-mode flip presenting at the next
//   vblank instead of the midpoint correctly fails pacing.

#define PNE_OWN_FLIP_OPT_IN_TOKEN "own_flip_opt_in=1"
// Distinct flipArg so status correlation can tell our flip
// apart from the game's sequence in the log.
#define PNE_OWN_FLIP_ARG 0x4e520001ll
// Generated present must be observed within this many frame
// intervals after submission, else the attempt times out
// (queued behind game flips / never presented) and latches.
#define PNE_OWN_FLIP_PRESENT_TIMEOUT_INTERVALS 3ull

// Exact token only, optional single trailing newline. Any
// other content (including "own_flip_opt_in=0", extra keys,
// whitespace) is not opt-in.
static inline int pne_own_flip_opt_in_parse(const char* text,
                                            uint32_t length) {
  if (!text || !length) return 0;
  const uint32_t token_len =
      (uint32_t)(sizeof(PNE_OWN_FLIP_OPT_IN_TOKEN) - 1);
  if (length == token_len + 1 && text[token_len] == '\n')
    length = token_len;
  if (length != token_len) return 0;
  return memcmp(text, PNE_OWN_FLIP_OPT_IN_TOKEN, token_len) == 0;
}

// Per-generation flip-queue depth evidence, fed at flip
// events from GetFlipStatus. min_pending is the number that
// decides whether a midpoint own flip is even schedulable
// on this title; it is reported, never assumed.
typedef struct PneOwnFlipPendingEvidence {
  uint64_t generation;
  uint32_t samples;
  int32_t min_pending;
  int32_t max_pending;
  int32_t min_gpu_pending;
  int32_t max_gpu_pending;
  uint32_t zero_streak;
  uint32_t max_zero_streak;
} PneOwnFlipPendingEvidence;
static inline void pne_own_flip_pending_reset(
    PneOwnFlipPendingEvidence* e, uint64_t generation) {
  if (!e) return;
  e->generation = generation;
  e->samples = 0;
  e->min_pending = -1;
  e->max_pending = -1;
  e->min_gpu_pending = -1;
  e->max_gpu_pending = -1;
  e->zero_streak = 0;
  e->max_zero_streak = 0;
}
static inline void pne_own_flip_pending_add(
    PneOwnFlipPendingEvidence* e, uint64_t generation,
    int32_t status_result, int32_t num_pending,
    int32_t num_gpu_pending) {
  if (!e || status_result != 0 || num_pending < 0 ||
      num_gpu_pending < 0)
    return;
  if (e->generation != generation)
    pne_own_flip_pending_reset(e, generation);
  if (!e->samples || num_pending < e->min_pending)
    e->min_pending = num_pending;
  if (num_pending > e->max_pending) e->max_pending = num_pending;
  if (!e->samples || num_gpu_pending < e->min_gpu_pending)
    e->min_gpu_pending = num_gpu_pending;
  if (num_gpu_pending > e->max_gpu_pending)
    e->max_gpu_pending = num_gpu_pending;
  ++e->samples;
  if (num_pending == 0 && num_gpu_pending == 0) {
    ++e->zero_streak;
    if (e->zero_streak > e->max_zero_streak)
      e->max_zero_streak = e->zero_streak;
  } else {
    e->zero_streak = 0;
  }
}

// Generated-surface qualification. Attribute fields are
// compared field-by-field against the game's captured
// attribute by the caller into attr_exact; addresses are
// compared there too (never logged). Here: index strictly
// outside [game_start, game_start+game_num), bounded so the
// proof's registered_count stays sane, size covering the
// exact surface bytes with overflow checks, same generation
// as the registration it will flip beside.
typedef struct PneOwnFlipSurfaceInput {
  int32_t generated_index;
  int32_t game_start;
  int32_t game_num;
  int attr_exact;
  int address_distinct;
  int register_result;
  uint32_t pitch;
  uint32_t height;
  uint64_t surface_bytes;
  uint64_t generation;
  uint64_t surface_generation;
} PneOwnFlipSurfaceInput;
static inline uint64_t pne_own_flip_surface_bytes(
    uint32_t pitch, uint32_t height) {
  if (!pitch || !height) return 0;
  const uint64_t px = (uint64_t)pitch * (uint64_t)height;
  if (px > UINT64_MAX / 4ull) return 0;
  return px * 4ull;
}
static inline const char* pne_own_flip_surface_blocker(
    const PneOwnFlipSurfaceInput* in) {
  if (!in || in->game_start < 0 || in->game_num < 2 ||
      in->game_num > 16)
    return "own_flip_surface_invalid";
  if (in->generated_index != in->game_start + in->game_num ||
      in->generated_index >= 32)
    return "own_flip_surface_index_invalid";
  if (!in->generation ||
      in->generation != in->surface_generation)
    return "own_flip_surface_stale_generation";
  if (!in->attr_exact) return "own_flip_surface_attr_mismatch";
  if (!in->address_distinct)
    return "own_flip_surface_address_alias";
  const uint64_t need =
      pne_own_flip_surface_bytes(in->pitch, in->height);
  if (!need || in->surface_bytes < need)
    return "own_flip_surface_too_small";
  if (in->register_result != 0)
    return "own_flip_surface_register_failed";
  return "none";
}
static inline int pne_own_flip_surface_qualified(
    const PneOwnFlipSurfaceInput* in) {
  const char* b = pne_own_flip_surface_blocker(in);
  return b[0] == 'n' && b[1] == 'o' && b[2] == 'n' && b[3] == 'e';
}

// The attempt refreshes the surface with a raw copy of the
// displayed buffer between the flip event and submit_by.
// That is only schedulable if a measured prepare-time copy
// of the same byte count fits in half the frame interval
// minus the planner guard. Unmeasured (0) never authorizes.
static inline int pne_own_flip_copy_budget_ok(
    uint64_t measured_copy_us, uint64_t interval_us) {
  // Subtraction form: measured + guard overflowed for a
  // near-UINT64_MAX measured value and read as in-budget.
  const uint64_t half = interval_us / 2;
  return measured_copy_us != 0 &&
         half > PNE_OWN_FLIP_SUBMIT_GUARD_US &&
         measured_copy_us <
             half - PNE_OWN_FLIP_SUBMIT_GUARD_US;
}

typedef enum PneOwnFlipExecState {
  PNE_OWN_FLIP_IDLE = 0,       // no attempt yet this load
  PNE_OWN_FLIP_SUBMITTED = 1,  // flip submitted, awaiting present
  PNE_OWN_FLIP_PRESENTED = 2,  // generated seen, awaiting fallback
  PNE_OWN_FLIP_DONE = 3,       // proof assembled (judge separately)
  PNE_OWN_FLIP_LATCHED = 4,    // failed/aborted: never flip again
} PneOwnFlipExecState;

typedef struct PneOwnFlipExec {
  PneOwnFlipExecState state;
  const char* latch_blocker;
  uint64_t generation;
  int32_t generated_index;
  int32_t previous_index;
  int32_t current_index;
  uint32_t registered_count;
  // Game registration range recorded at submit time, so the
  // assembled proof can be judged start-aware (see
  // neural_fg_proofs.h): -1/0 means "never recorded", which
  // the proof then fails closed instead of assuming start 0.
  int32_t game_start;
  int32_t game_num;
  int flip_result;
  uint64_t interval_us;
  uint64_t previous_present_us;
  uint64_t submit_us;
  uint64_t generated_present_us;
  uint64_t current_present_us;
  int fallback_observed;
  int content_synthesized;  // 0 = raw-copy proof frame
} PneOwnFlipExec;

static inline void pne_own_flip_exec_init(PneOwnFlipExec* x) {
  if (!x) return;
  memset(x, 0, sizeof(*x));
  x->state = PNE_OWN_FLIP_IDLE;
  x->latch_blocker = "none";
  x->generated_index = -1;
  x->previous_index = -1;
  x->current_index = -1;
  x->game_start = -1;
  x->game_num = 0;
}
static inline void pne_own_flip_exec_latch(PneOwnFlipExec* x,
                                           const char* blocker) {
  if (!x) return;
  x->state = PNE_OWN_FLIP_LATCHED;
  x->latch_blocker = blocker;
}

typedef struct PneOwnFlipExecInput {
  PneOwnFlipPlan plan;      // planner verdict at this event
  int surface_qualified;
  int opt_in;
  int status_ok;            // GetFlipStatus result == 0 now
  int32_t current_buffer;   // status currentBuffer now
  int32_t game_start;
  int32_t game_num;
  int32_t num_gpu_pending;
  uint64_t measured_copy_us;
  uint64_t generation;
} PneOwnFlipExecInput;

// Authorize exactly one submission. The planner already
// required symbol/cadence/pending==0/surface/opt-in/deadline;
// this adds the executor-only guards. Any doubt: named
// blocker, no flip, plain-flip fallback (game flips on).
static inline const char* pne_own_flip_exec_decide(
    const PneOwnFlipExec* x, const PneOwnFlipExecInput* in) {
  if (!x || !in) return "own_flip_exec_input_missing";
  if (x->state == PNE_OWN_FLIP_LATCHED) return x->latch_blocker;
  if (x->state != PNE_OWN_FLIP_IDLE)
    return "own_flip_already_attempted";
  if (!in->plan.blocker ||
      strcmp(in->plan.blocker, "none") != 0)
    return in->plan.blocker ? in->plan.blocker
                             : "own_flip_plan_missing";
  if (!in->opt_in) return "own_flip_opt_in_missing";
  if (!in->surface_qualified)
    return "own_flip_generated_surface_missing";
  if (!in->status_ok) return "own_flip_status_failed";
  if (!in->generation) return "own_flip_stale_generation";
  if (in->game_start < 0 || in->game_num < 2 ||
      in->game_num > 16 ||
      in->current_buffer < in->game_start ||
      in->current_buffer >= in->game_start + in->game_num)
    return "own_flip_current_out_of_range";
  if (in->num_gpu_pending != 0) return "own_flip_gpu_pending";
  if (!pne_own_flip_copy_budget_ok(in->measured_copy_us,
                                   in->plan.interval_us))
    return "own_flip_copy_budget_unproven";
  return "none";
}

// Record the submission attempt. Called once, immediately
// around the real sceVideoOutSubmitFlip in main.c; a failed
// flip latches (no retry loop against an unknown queue).
// game_start/game_num are the registration range at submit
// time and are carried into the assembled proof, so the v9
// judge can verify the generated index is outside the game
// range even when the range does not start at 0.
static inline void pne_own_flip_exec_record_submit(
    PneOwnFlipExec* x, uint64_t generation,
    int32_t generated_index, int32_t previous_index,
    uint32_t registered_count, int32_t game_start,
    int32_t game_num, uint64_t interval_us,
    uint64_t previous_present_us, uint64_t submit_us,
    int flip_result) {
  // One-shot: a second recording must not overwrite the
  // assembled proof (or resurrect a DONE/LATCHED executor
  // into SUBMITTED with fresh indices and timestamps).
  if (!x || x->state != PNE_OWN_FLIP_IDLE) return;
  x->generation = generation;
  x->generated_index = generated_index;
  x->previous_index = previous_index;
  x->registered_count = registered_count;
  x->game_start = game_start;
  x->game_num = game_num;
  x->interval_us = interval_us;
  x->previous_present_us = previous_present_us;
  x->submit_us = submit_us;
  x->flip_result = flip_result;
  if (flip_result != 0) {
    pne_own_flip_exec_latch(x, "own_flip_failed");
    return;
  }
  x->state = PNE_OWN_FLIP_SUBMITTED;
}

// Feed one flip event after submission. Returns 1 when the
// event changed executor state (caller logs), else 0.
// Generation change at any point latches: the registered
// surface belongs to the old registration and must never
// flip beside a new one. Timeout latches too: a generated
// frame queued behind game flips is not midpoint evidence
// and must not be retried blind. The timeout is clock-based,
// not status-based: a failed GetFlipStatus must not stall
// the executor past the deadline. A failed status only means
// the reported buffer is untrustworthy (no present/fallback
// is accepted from it); the event clock still advances, so a
// SUBMITTED executor times out and a PRESENTED executor
// times out on the missing fallback instead of waiting
// forever. With no event clock at all (event_us == 0) there
// is nothing to time out against, so the event is ignored.
static inline int pne_own_flip_exec_observe(
    PneOwnFlipExec* x, uint64_t generation,
    int32_t status_result, int32_t current_buffer,
    int32_t game_start, int32_t game_num, uint64_t event_us) {
  if (!x) return 0;
  if (x->state == PNE_OWN_FLIP_DONE) {
    // A closed proof describes its registration's buffers:
    // a generation change after DONE stales it, instead of
    // the proof reading proven forever for later titles.
    if (!generation || generation != x->generation) {
      pne_own_flip_exec_latch(x, "own_flip_stale_generation");
      return 1;
    }
    return 0;
  }
  if (x->state != PNE_OWN_FLIP_SUBMITTED &&
      x->state != PNE_OWN_FLIP_PRESENTED)
    return 0;
  if (!generation || generation != x->generation) {
    pne_own_flip_exec_latch(x, "own_flip_stale_generation");
    return 1;
  }
  // Overflow-safe "event is more than N intervals after t":
  // subtraction, never t + N * interval.
  const int has_clock = event_us != 0;
  if (x->state == PNE_OWN_FLIP_SUBMITTED) {
    if (status_result == 0 && event_us &&
        current_buffer == x->generated_index) {
      x->generated_present_us = event_us;
      x->state = PNE_OWN_FLIP_PRESENTED;
      return 1;
    }
    if (has_clock && x->interval_us &&
        event_us > x->submit_us &&
        event_us - x->submit_us >
            PNE_OWN_FLIP_PRESENT_TIMEOUT_INTERVALS *
                x->interval_us) {
      pne_own_flip_exec_latch(x, "own_flip_present_timeout");
      return 1;
    }
    return 0;
  }
  // PRESENTED: the next game-range present is the plain-flip
  // fallback observation. Anything else (generated again,
  // out of range) is contradictory evidence: latch.
  if (status_result == 0 && event_us &&
      current_buffer >= game_start &&
      current_buffer < game_start + game_num &&
      current_buffer != x->generated_index) {
    x->current_index = current_buffer;
    x->current_present_us = event_us;
    x->fallback_observed = 1;
    x->state = PNE_OWN_FLIP_DONE;
    return 1;
  }
  if (has_clock && x->interval_us &&
      x->generated_present_us &&
      event_us > x->generated_present_us &&
      event_us - x->generated_present_us >
          PNE_OWN_FLIP_PRESENT_TIMEOUT_INTERVALS * x->interval_us) {
    pne_own_flip_exec_latch(x, "own_flip_fallback_timeout");
    return 1;
  }
  if (status_result != 0 || !event_us) return 0;
  pne_own_flip_exec_latch(x, "own_flip_fallback_unproven");
  return 1;
}

// Record what the attempt actually flipped, before submit:
// 1 only for gate-closed FG synthesis, 0 for the raw-copy
// proof frame. Labelling only; it authorizes nothing.
static inline void pne_own_flip_exec_set_content(
    PneOwnFlipExec* x, int content_synthesized) {
  // Labelling is decided before submit; relabelling a raw
  // copy as synthesized after the fact must not stick.
  if (x && x->state == PNE_OWN_FLIP_IDLE)
    x->content_synthesized = content_synthesized != 0;
}
// Midpoint own-flip never authorizes generated
// presentation, whatever the content: raw copy is a proof
// frame, synthesized content here is still only the
// one-shot pacing proof. Generated presentation is
// authorized solely by a closed substitute proof over
// synthesized content (fg_substitute_flip.h).
static inline int pne_own_flip_may_present_generated(
    const PneOwnFlipExec* x) {
  (void)x;
  return 0;
}

// Assemble the v9 proof input from observed evidence only.
// Midpoint tolerance: 1/8 of the measured interval, the same
// stability bound the planner required of the cadence.
static inline PneOwnFlipProofInput pne_own_flip_exec_proof(
    const PneOwnFlipExec* x) {
  PneOwnFlipProofInput p;
  memset(&p, 0, sizeof(p));
  if (!x || x->state == PNE_OWN_FLIP_IDLE) return p;
  p.executed = x->submit_us != 0;
  p.flip_result = x->flip_result;
  p.generated_index = x->generated_index;
  p.previous_index = x->previous_index;
  p.current_index = x->current_index;
  p.registered_count = x->registered_count;
  p.generation = x->generation;
  p.proof_generation = x->generation;
  p.game_start = x->game_start;
  p.game_num = x->game_num;
  p.previous_present_us = x->previous_present_us;
  p.generated_present_us = x->generated_present_us;
  p.current_present_us = x->current_present_us;
  p.midpoint_tolerance_us =
      x->interval_us ? x->interval_us / 8 : 0;
  p.fallback_observed = x->fallback_observed;
  return p;
}
// Generation-aware proof verdict: pne_own_flip_exec_proof
// stamps proof_generation from the executor itself, so a
// caller judging a later registration must compare against
// the current generation explicitly (or feed observe(),
// which now latches a DONE proof on generation change).
static inline int pne_own_flip_exec_proven_for_generation(
    const PneOwnFlipExec* x, uint64_t generation) {
  if (!x || !generation || x->generation != generation ||
      x->state != PNE_OWN_FLIP_DONE)
    return 0;
  const PneOwnFlipProofInput p = pne_own_flip_exec_proof(x);
  return pne_own_flip_proven(&p);
}
// Executor-level blocker for the log: latch reason wins,
// then the v9 verifier over assembled proof. DONE with a
// pacing failure reports own_flip_pacing_invalid, which is
// real evidence about VSYNC-mode presentation timing.
static inline const char* pne_own_flip_exec_blocker(
    const PneOwnFlipExec* x) {
  if (!x || x->state == PNE_OWN_FLIP_IDLE)
    return "own_flip_not_executed";
  if (x->state == PNE_OWN_FLIP_LATCHED) return x->latch_blocker;
  if (x->state == PNE_OWN_FLIP_SUBMITTED)
    return "own_flip_awaiting_present";
  if (x->state == PNE_OWN_FLIP_PRESENTED)
    return "own_flip_awaiting_fallback";
  const PneOwnFlipProofInput p = pne_own_flip_exec_proof(x);
  return pne_own_flip_proof_blocker(&p);
}
#ifdef __cplusplus
}
#endif
