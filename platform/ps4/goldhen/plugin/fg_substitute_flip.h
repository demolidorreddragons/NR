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
// Fail-closed, one-shot per proof stage, then continuous:
// stage 1 (raw-copy proof) and stage 2 (first synthesized
// frame) are one-shot each; only after a synthesized DONE
// proof has closed (may_present_generated) may stage 3
// re-arm synthesized content repeatedly, every arm
// re-judged against the full evidence below. Before that
// proof nothing here can present twice, and any latch
// (queue order, pacing, flip failure) ends FG for the load
// exactly as before -- continuous operation is earned by
// the closed proof, never assumed. Each substitution still
// queues one extra flip, so the pending-depth arm gate
// (pending_now <= observed max_pending) is also the
// queue-growth brake: if the queue deepens beyond evidenced
// depth, arming blocks by name instead of adding latency.
// - Opt-in via its exact-token file (absent by default, test
//   override) or, since 0.22, the menu Frame Gen x2/auto
//   mode (pne_fg_opt_ins_resolve; Off disarms, including a
//   published arm at the hook). With no opt-in nothing is
//   armed and the submit hook is a pure passthrough.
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
//   pacing only, not generated content. Synthesized content
//   additionally requires that prior raw-copy proof in the
//   same load/generation (stage 2 below): synthesis without
//   a proven queue-order/pacing/fallback path never arms,
//   and the one-shot rule is per stage, not per load, so the
//   proof is reachable instead of circular (previously
//   may_present_generated required a proof the one-shot arm
//   could never produce twice).
// - Arm evidence includes the phase-bucketed pending verdict
//   (coverage proven across all phases and never-zero, not
//   just flip-instant samples), max/current pending depth
//   (room in the queue for the extra flip), vsync class when
//   a display period is evidenced (synthesized stage: period
//   class or the prior proof's observed half-interval
//   pacing), and sequence/freshness of the content pair
//   (gen(N-2,N-1) at submit N, fg_pipeline.h).
// - A failed real flip behind the generated one is retried
//   (bounded) instead of dropping the real frame; only
//   exhausting the retries latches.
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
// Bounded arm retries: an arm published from the flip thread
// can miss its exact submit N when the submit phase races the
// present phase (the hook then passes the game flip through
// untouched -- safe, nothing was substituted). Latching on
// that race burned the one-shot proof for a scheduling
// artifact, so a missed/expired arm returns to IDLE for a
// bounded number of re-arms per stage; every other mismatch
// (handle/index/mode) still latches. Exhausting retries
// latches with the miss blocker.
#define PNE_FG_SUBSTITUTE_MAX_ARM_MISSES 8u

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
  PNE_FG_SUB_REAL_RETRY = 6,  // real flip failed: retry it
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
  // Both flip results were actually recorded by the hook.
  // DONE reached by presents alone (record_submit racing
  // behind two vsyncs) must not close the proof: the
  // observed real present could be a later game submit of
  // the same index, not the flip queued behind generated.
  int submit_recorded;
  int content_synthesized;
  // Stage bookkeeping: a completed raw-copy proof (stage 1)
  // is retained across the synthesized re-arm (stage 2).
  int prior_substitute_proven;
  uint32_t attempts;
  uint32_t arm_misses;  // bounded re-arms after submit races
  // Present timeout scaled by queue depth at arm time: the
  // generated flip queues behind pending_now game flips, so a
  // fixed 4-interval timeout latched deep queues before the
  // generated present could physically arrive.
  uint64_t present_timeout_us;
  uint32_t real_retry_count;
  int generated_present_seen;  // during REAL_RETRY
  // Content pair identity (fg_pipeline.h): gen(prev,current)
  // presented at submit_sequence.
  uint64_t previous_sequence;
  uint64_t current_sequence;
  uint64_t submit_sequence;
  // Closed synthesized DONE proofs in this load (stage 2 +
  // every stage-3 presentation). Retained across re-arms and
  // race-missed arms; the caller resets its bounded
  // synthesis-attempt budget when this advances, so the
  // pre-proof attempt cap cannot stop continuous FG after
  // 30 frames while a never-proven path stays capped.
  uint32_t proven_presentations;
  int proof_counted;  // this DONE already counted above
} PneFgSubstituteExec;
#define PNE_FG_SUBSTITUTE_MAX_REAL_RETRIES 3u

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

// Defined below (proof judge); arm_decide needs the verdict
// to tell a proven DONE (stage-3 re-armable) from a DONE
// whose pacing/record never closed (never re-armable).
static inline const char* pne_fg_substitute_proof_blocker(
    const PneFgSubstituteExec* x);
static inline void pne_fg_substitute_note_proof_closed(
    PneFgSubstituteExec* x);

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
  // Phase/depth evidence (fg_pending_diag.h verdict computed
  // by the caller; zero is the honest default and blocks).
  int phase_coverage_proven;
  int phase_never_zero_proven;
  int32_t max_pending;
  int32_t pending_now;
  // Evidenced display period; 0 = unproven. Raw-copy stage
  // may arm without it (its proof is what evidences pacing);
  // synthesized stage requires period class or prior proof.
  uint64_t vsync_period_us;
  int prior_substitute_proven;
  // Content pair identity/freshness (fg_pipeline.h).
  uint64_t previous_sequence;
  uint64_t current_sequence;
  uint64_t submit_sequence;
  uint64_t previous_present_us;
  uint64_t current_present_us;
  uint64_t synthesized_at_us;  // synthesized content only
} PneFgSubstituteArmInput;

// "none" only when the next game flip may be substituted.
// Every input is evidence the caller actually holds; zero is
// the honest default and blocks.
static inline const char* pne_fg_substitute_arm_decide(
    const PneFgSubstituteExec* x,
    const PneFgSubstituteArmInput* in) {
  if (!x || !in) return "fg_substitute_input_missing";
  if (x->state == PNE_FG_SUB_LATCHED) return x->latch_blocker;
  // One shot per proof stage: IDLE arms the raw-copy proof;
  // DONE with a raw-copy proof re-arms exactly once with
  // synthesized content (stage 2); DONE with a CLOSED
  // synthesized proof (may_present_generated) re-arms
  // synthesized content repeatedly in the same generation
  // (stage 3, continuous FG), each arm fully re-judged
  // below. A DONE whose proof never closed (pacing invalid,
  // submit unrecorded) re-arms nothing: its blocker is
  // returned by name. A registration generation change
  // voids the DONE proof (it describes the old buffers), so
  // a proven DONE (raw or synthesized) may re-arm only the
  // raw stage-1 proof in the new generation -- otherwise
  // one re-registration killed FG presentation for the load
  // with no named blocker. Synthesized content still needs
  // the prior proof in THIS generation (checked below).
  const int done_proven =
      x->state == PNE_FG_SUB_DONE &&
      !strcmp(pne_fg_substitute_proof_blocker(x), "none");
  const int stage2_rearm =
      x->state == PNE_FG_SUB_DONE && !x->content_synthesized &&
      in->content_synthesized;
  const int stage3_rearm =
      done_proven && x->content_synthesized &&
      in->content_synthesized && x->generation &&
      in->generation && x->generation == in->generation;
  const int stage1_rearm_new_generation =
      done_proven && !in->content_synthesized &&
      x->generation && in->generation &&
      x->generation != in->generation;
  if (x->state == PNE_FG_SUB_DONE && !done_proven)
    return pne_fg_substitute_proof_blocker(x);
  if (done_proven && in->content_synthesized &&
      x->generation && in->generation &&
      x->generation != in->generation && !stage2_rearm)
    return "fg_substitute_prior_proof_unproven";
  if (x->state != PNE_FG_SUB_IDLE && !stage2_rearm &&
      !stage3_rearm && !stage1_rearm_new_generation)
    return "fg_substitute_already_attempted";
  // Synthesized content on IDLE is only the bounded re-arm
  // after a submit race consumed the DONE proof state; it
  // still requires the prior proof claim, judged below.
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
  // Flip-instant samples alone cannot prove the queue never
  // drains (phase bias): require full phase coverage with a
  // never-zero verdict, and consistent depth evidence: the
  // observed max bounds the current depth, and an unbounded
  // queue (max beyond any buffer ring) is not evidence the
  // generated flip can present paced behind it.
  if (!in->phase_coverage_proven ||
      !in->phase_never_zero_proven)
    return "fg_substitute_phase_evidence_unproven";
  if (in->max_pending < in->min_pending ||
      in->max_pending > 16 || in->pending_now < 1 ||
      in->pending_now > in->max_pending)
    return "fg_substitute_pending_depth_unproven";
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
  // Raw-copy content is the stage-1 proof frame, labelled as
  // such with may_present_generated=0; it may arm even with
  // the synthesis opt-in on (otherwise enabling both opt-ins
  // could never produce the prior proof stage 2 requires).
  // After that proof, only synthesized content may arm.
  if (in->synthesis_opt_in && !in->content_synthesized &&
      in->prior_substitute_proven)
    return "fg_substitute_synthesis_blocked";
  if (in->content_synthesized && !in->synthesis_opt_in)
    return "fg_substitute_synthesis_opt_in_missing";
  if (!in->now_us) return "fg_substitute_clock_unproven";
  // Sequence/freshness: content is gen(N-2,N-1) for submit
  // N (fg_pipeline.h). Raw-copy proof content carries the
  // same pair identity so its proof is temporally labelled;
  // synthesized content additionally must be fresh.
  if (!in->previous_sequence ||
      in->current_sequence != in->previous_sequence + 1 ||
      in->submit_sequence != in->current_sequence + 1 ||
      !in->previous_present_us ||
      in->current_present_us <= in->previous_present_us ||
      in->current_present_us - in->previous_present_us >
          in->interval_us + in->interval_us / 8 ||
      in->current_present_us - in->previous_present_us <
          in->interval_us - in->interval_us / 8 ||
      (in->now_us > in->current_present_us &&
       in->now_us - in->current_present_us >
           2 * in->interval_us) ||
      (in->current_present_us > in->now_us &&
       in->current_present_us - in->now_us > in->interval_us))
    return "fg_substitute_content_stale";
  if (in->content_synthesized) {
    // Stage 2 only after the stage-1 proof, same generation.
    if (!in->prior_substitute_proven ||
        ((x->state == PNE_FG_SUB_DONE ||
          x->prior_substitute_proven) &&
         x->generation && x->generation != in->generation))
      return "fg_substitute_prior_proof_unproven";
    if (!in->synthesized_at_us ||
        in->synthesized_at_us < in->previous_present_us ||
        in->now_us < in->synthesized_at_us ||
        in->now_us - in->synthesized_at_us > in->interval_us)
      return "fg_substitute_content_stale";
  }
  // Vsync class: half the interval must land on the display
  // grid. With an evidenced period, check it directly; the
  // synthesized stage may instead rely on the prior proof's
  // observed half-interval pacing. Raw stage with no period
  // arms as the pacing probe and claims no vsync class.
  if (in->vsync_period_us) {
    const uint64_t half = in->interval_us / 2;
    const uint64_t rem = half % in->vsync_period_us;
    const uint64_t skew =
        rem > in->vsync_period_us / 2
            ? in->vsync_period_us - rem
            : rem;
    if (in->interval_us < 2 * in->vsync_period_us -
                              in->vsync_period_us / 8 ||
        skew > in->interval_us / 8)
      return "fg_substitute_between_vsyncs";
  } else if (in->content_synthesized &&
             !in->prior_substitute_proven) {
    return "fg_substitute_vsync_unproven";
  }
  return "none";
}

// Arm the one-shot substitution. Returns the decide blocker;
// on "none" the exec is ARMED until expires_us.
static inline const char* pne_fg_substitute_arm(
    PneFgSubstituteExec* x,
    const PneFgSubstituteArmInput* in) {
  const char* blocker = pne_fg_substitute_arm_decide(x, in);
  if (strcmp(blocker, "none") != 0) return blocker;
  // Prior proof carries into synthesized arms (stage 2 from
  // the raw DONE, stage 3 from a proven synthesized DONE).
  // A raw re-arm in a new generation starts stage 1 over:
  // retaining the old generation's proof here would let a
  // race-missed arm resurrect it as prior proof for buffers
  // it never proved. proven_presentations is load history,
  // retained across every re-arm.
  const int prior_proven =
      x->state == PNE_FG_SUB_DONE && in->content_synthesized;
  const uint32_t attempts = x->attempts;
  const uint32_t arm_misses =
      x->state == PNE_FG_SUB_DONE ? 0 : x->arm_misses;
  const uint32_t presentations = x->proven_presentations;
  pne_fg_substitute_init(x);
  x->prior_substitute_proven = prior_proven;
  x->attempts = attempts + 1;
  x->arm_misses = arm_misses;
  x->proven_presentations = presentations;
  // Generated presents after the queued game flips plus its
  // own slot, each half an interval apart on the vsync grid,
  // with two intervals of slack; never below the old floor.
  {
    const uint64_t depth =
        in->pending_now > 0 ? (uint64_t)in->pending_now : 1;
    const uint64_t scaled =
        (depth + 2) * (in->interval_us / 2) +
        2 * in->interval_us;
    const uint64_t floor =
        PNE_FG_SUBSTITUTE_PRESENT_TIMEOUT_INTERVALS *
        in->interval_us;
    x->present_timeout_us = scaled > floor ? scaled : floor;
  }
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
  x->previous_sequence = in->previous_sequence;
  x->current_sequence = in->current_sequence;
  x->submit_sequence = in->submit_sequence;
  return "none";
}

typedef struct PneFgSubstituteHookInput {
  int32_t handle;
  int32_t display_index;   // game's index for this flip
  int flip_mode_is_vsync;  // caller compares the constant
  uint64_t now_us;
  uint64_t submit_sequence;  // this submit's sequence (N)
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
  else if (in->submit_sequence != x->submit_sequence)
    // A different submit than the armed N: the content pair
    // is stale for this slot, never substitute it anyway.
    blocker = "fg_substitute_submit_sequence_mismatch";
  if (blocker) {
    // Submit-phase race only: the armed submit already passed
    // (or the arm expired before it) and the game flip goes
    // through untouched. Re-arm bounded times instead of
    // burning the stage proof; identity mismatches latch.
    const int race =
        !strcmp(blocker, "fg_substitute_arm_expired") ||
        !strcmp(blocker,
                "fg_substitute_submit_sequence_mismatch");
    if (race && x->arm_misses < PNE_FG_SUBSTITUTE_MAX_ARM_MISSES) {
      const int prior = x->prior_substitute_proven;
      const int synthesized = x->content_synthesized;
      const uint32_t attempts = x->attempts;
      const uint32_t misses = x->arm_misses + 1;
      const uint64_t generation = x->generation;
      const uint32_t presentations = x->proven_presentations;
      pne_fg_substitute_init(x);
      x->proven_presentations = presentations;
      // Stage-2 re-arm needs the DONE raw proof retained:
      // restore it as prior proof on an IDLE exec; arm_decide
      // accepts synthesized content on IDLE only with
      // prior_substitute_proven set (checked there).
      x->prior_substitute_proven = prior || synthesized;
      x->attempts = attempts;
      x->arm_misses = misses;
      x->generation = generation;
      x->latch_blocker = blocker;
      return blocker;
    }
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
  // SUBMITTED (just consumed), PRESENTED (the generated
  // present was observed before the hook finished recording)
  // or DONE (both presents raced ahead of the recording):
  // either way the results are recorded, and a failure still
  // latches over an early present. Previously DONE silently
  // dropped the recording, so a failed flip could still
  // close the proof on presents alone.
  if (!x || (x->state != PNE_FG_SUB_SUBMITTED &&
             x->state != PNE_FG_SUB_PRESENTED &&
             x->state != PNE_FG_SUB_DONE))
    return;
  if (x->submit_recorded) return;
  x->submit_recorded = 1;
  // Keep the hook-decide submit instant: the recording time
  // can race behind the presents it is meant to precede.
  if (submit_us && !x->submit_us) x->submit_us = submit_us;
  x->generated_flip_result = generated_flip_result;
  x->real_flip_result = real_flip_result;
  if (generated_flip_result == 0 && real_flip_result == 0) {
    // Keep SUBMITTED, PRESENTED or DONE, whichever observe
    // reached; the proof judge below requires this recording.
    pne_fg_substitute_note_proof_closed(x);
  } else if (x->state == PNE_FG_SUB_DONE) {
    // Presents already closed the sequence but a flip had
    // actually failed: those presents were not this
    // substitution. Latch instead of retrying a real index
    // whose buffer may already have been recycled.
    pne_fg_substitute_latch(
        x, generated_flip_result != 0 && real_flip_result != 0
               ? "fg_substitute_both_flips_failed"
               : generated_flip_result != 0
                     ? "fg_substitute_generated_flip_failed"
                     : "fg_substitute_real_flip_failed");
  } else if (real_flip_result != 0) {
    // The real frame must not be dropped: enter bounded
    // retry; the caller re-submits the real index as a plain
    // flip and records each attempt below. Generated failure
    // is judged once the real frame is safe.
    x->generated_present_seen =
        x->state == PNE_FG_SUB_PRESENTED;
    x->state = PNE_FG_SUB_REAL_RETRY;
  } else {
    pne_fg_substitute_latch(
        x, "fg_substitute_generated_flip_failed");
  }
}

// Record one real-flip retry attempt. Success returns to the
// proof path (pacing is still judged on observed presents,
// so a late retry honestly fails pacing); exhausting the
// bounded retries latches with the dropped-frame blocker.
static inline void pne_fg_substitute_record_real_retry(
    PneFgSubstituteExec* x, int real_flip_result) {
  if (!x || x->state != PNE_FG_SUB_REAL_RETRY) return;
  ++x->real_retry_count;
  x->real_flip_result = real_flip_result;
  if (real_flip_result == 0) {
    if (x->generated_flip_result != 0) {
      pne_fg_substitute_latch(
          x, "fg_substitute_generated_flip_failed");
    } else {
      x->state = x->generated_present_seen
                     ? PNE_FG_SUB_PRESENTED
                     : PNE_FG_SUB_SUBMITTED;
    }
  } else if (x->real_retry_count >=
             PNE_FG_SUBSTITUTE_MAX_REAL_RETRIES) {
    pne_fg_substitute_latch(
        x, x->generated_flip_result != 0
               ? "fg_substitute_both_flips_failed"
               : "fg_substitute_real_flip_failed");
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
             x->state != PNE_FG_SUB_PRESENTED &&
             x->state != PNE_FG_SUB_REAL_RETRY))
    return 0;
  if (!generation || generation != x->generation) {
    pne_fg_substitute_latch(x, "fg_substitute_stale_generation");
    return 1;
  }
  if (!event_us) return 0;
  if (x->state == PNE_FG_SUB_REAL_RETRY) {
    // Record the generated present if it lands while the
    // real flip is being retried; proof resumes after.
    if (status_result == 0 &&
        current_buffer == x->generated_index &&
        !x->generated_present_seen) {
      x->generated_present_us = event_us;
      x->generated_present_seen = 1;
      return 1;
    }
    return 0;
  }
  if (x->state == PNE_FG_SUB_SUBMITTED) {
    if (status_result == 0 &&
        current_buffer == x->generated_index) {
      x->generated_present_us = event_us;
      x->state = PNE_FG_SUB_PRESENTED;
      return 1;
    }
    if (x->interval_us && event_us > x->submit_us &&
        event_us - x->submit_us >
            (x->present_timeout_us
                 ? x->present_timeout_us
                 : PNE_FG_SUBSTITUTE_PRESENT_TIMEOUT_INTERVALS *
                       x->interval_us)) {
      pne_fg_substitute_latch(x, "fg_substitute_present_timeout");
      return 1;
    }
    return 0;
  }
  // PRESENTED: next present must be the substituted real.
  if (status_result == 0 && current_buffer == x->real_index) {
    x->real_present_us = event_us;
    x->state = PNE_FG_SUB_DONE;
    pne_fg_substitute_note_proof_closed(x);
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
  if (x->state == PNE_FG_SUB_REAL_RETRY)
    return "fg_substitute_real_retry_pending";
  if (!x->submit_recorded)
    return "fg_substitute_awaiting_submit_record";
  if (x->generated_flip_result != 0 ||
      x->real_flip_result != 0)
    return "fg_substitute_generated_flip_failed";
  if (!x->interval_us || !x->generated_present_us ||
      !x->submit_us ||
      x->generated_present_us <= x->submit_us ||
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
// Generation-aware form for status/arm decisions in a later
// registration: a DONE synthesized proof describes the old
// buffers, so it must not read as may_present_generated=1
// for the new generation (the plain form above is the
// historical proof verdict at the observe instant).
static inline int
pne_fg_substitute_may_present_generated_for_generation(
    const PneFgSubstituteExec* x, uint64_t generation) {
  return generation && x && x->generation == generation &&
         pne_fg_substitute_may_present_generated(x);
}
// Count a synthesized presentation exactly once, when its
// DONE proof actually closes (presents observed in order,
// both flip results recorded, half-interval pacing). Raw
// proof frames never count: they are not generated frames.
static inline void pne_fg_substitute_note_proof_closed(
    PneFgSubstituteExec* x) {
  if (!x || x->proof_counted || !x->content_synthesized)
    return;
  if (!pne_fg_substitute_may_present_generated(x)) return;
  x->proof_counted = 1;
  ++x->proven_presentations;
}
#ifdef __cplusplus
}
#endif
