#pragma once
#include <stdint.h>
#include <string.h>
#ifdef __cplusplus
extern "C" {
#endif
// One-frame-delayed FG pipeline for substitute presentation.
//
// Why the delay: at the SubmitAndFlip hook for frame N, frame
// N has not been rendered yet (its command buffers execute
// before the flip presents, not before the hook runs), so a
// synthesized gen(N-1,N) cannot exist at that instant without
// reading an incoherent buffer. The newest pair that can
// honestly be synthesized is gen(N-2,N-1): both frames have
// presented, their pixels are final, and synthesis runs
// between the present of N-1 and the submit of N. At submit
// N the generated surface takes N's queue slot and the real
// N is queued immediately behind it (fg_substitute_flip.h).
// Display order is therefore ..., N-2, N-1, gen(N-2,N-1), N:
// a one-frame-delayed interpolation, not a midpoint between
// N-1 and N, and the log/docs must say so. The alternative
// order (gen synthesized from the frame being submitted) is
// the inverted/coherence-broken one this pipeline replaces.
//
// This header is the temporal bookkeeping only: present
// sequence window, synthesis marking, and the submit decide
// with sequence + freshness checks. It authorizes nothing by
// itself; arming still requires every fg_substitute_flip.h
// gate and synthesis still requires fg_synthesis_gate.h.

typedef struct PneFgPipeline {
  uint64_t generation;
  // Last two presented real frames (the synthesis pair).
  uint64_t previous_sequence;
  uint64_t current_sequence;
  int32_t previous_index;
  int32_t current_index;
  uint64_t previous_present_us;
  uint64_t current_present_us;
  // Synthesis of gen(previous,current) finished at this time.
  uint64_t synthesized_at_us;
  int content_ready;
  uint64_t last_submit_sequence;
} PneFgPipeline;

static inline void pne_fg_pipeline_init(PneFgPipeline* p) {
  if (!p) return;
  memset(p, 0, sizeof(*p));
  p->previous_index = -1;
  p->current_index = -1;
}

// Feed one presented real frame. Sequences must advance by
// exactly one within a generation; a gap, replay or
// generation change resets the pair (evidence never mixes
// registrations or skips a frame silently). Returns 1 when
// the pair window now holds (sequence-1, sequence).
static inline int pne_fg_pipeline_on_present(
    PneFgPipeline* p, uint64_t generation, uint64_t sequence,
    int32_t buffer_index, uint64_t present_us) {
  if (!p || !generation || !sequence || buffer_index < 0 ||
      !present_us)
    return 0;
  if (p->generation != generation ||
      sequence != p->current_sequence + 1 ||
      present_us <= p->current_present_us ||
      // Same buffer twice is one frame, not a pair: without
      // this the pipeline marked gen(N-1,N) synthesized from
      // a single surface and decided its submit.
      (p->current_sequence && buffer_index == p->current_index)) {
    const uint64_t last_submit = p->last_submit_sequence;
    pne_fg_pipeline_init(p);
    p->generation = generation;
    p->last_submit_sequence = last_submit;
    p->current_sequence = sequence;
    p->current_index = buffer_index;
    p->current_present_us = present_us;
    return 0;
  }
  p->previous_sequence = p->current_sequence;
  p->previous_index = p->current_index;
  p->previous_present_us = p->current_present_us;
  p->current_sequence = sequence;
  p->current_index = buffer_index;
  p->current_present_us = present_us;
  // A new pair invalidates any earlier synthesized content:
  // gen(N-3,N-2) must never be presented at submit N.
  p->content_ready = 0;
  p->synthesized_at_us = 0;
  return p->previous_sequence != 0;
}

// Mark gen(previous,current) synthesized. Only the exact
// current pair counts. The current frame is the queued
// N-1: its timestamp is its scheduled present, synthesis
// may finish before that instant (its pixels are final
// once coherent capture is proven, which the synthesis
// gate separately requires), but never before the previous
// frame presented.
static inline const char* pne_fg_pipeline_mark_synthesized(
    PneFgPipeline* p, uint64_t previous_sequence,
    uint64_t current_sequence, uint64_t synthesized_at_us) {
  if (!p) return "fg_pipeline_input_missing";
  if (!p->previous_sequence ||
      previous_sequence != p->previous_sequence ||
      current_sequence != p->current_sequence)
    return "fg_pipeline_pair_mismatch";
  if (!synthesized_at_us ||
      synthesized_at_us < p->previous_present_us)
    return "fg_pipeline_synthesis_stale";
  p->synthesized_at_us = synthesized_at_us;
  p->content_ready = 1;
  return "none";
}

// Decide at submit: "none" only for submit N = current+1
// presenting fresh gen(N-2,N-1) synthesized within the last
// interval and no more than two intervals after N-1
// presented. Consumes the content on success so the same
// generated frame can never be substituted twice.
static inline const char* pne_fg_pipeline_decide_submit(
    PneFgPipeline* p, uint64_t submit_sequence, uint64_t now_us,
    uint64_t interval_us) {
  if (!p) return "fg_pipeline_input_missing";
  if (!p->content_ready) return "fg_pipeline_content_missing";
  if (!interval_us || !now_us) return "fg_pipeline_clock_unproven";
  if (submit_sequence != p->current_sequence + 1)
    return "fg_pipeline_submit_sequence_mismatch";
  if (submit_sequence <= p->last_submit_sequence)
    return "fg_pipeline_submit_replay";
  if (now_us < p->synthesized_at_us ||
      now_us - p->synthesized_at_us > interval_us ||
      (now_us > p->current_present_us &&
       now_us - p->current_present_us > 2 * interval_us) ||
      (p->current_present_us > now_us &&
       p->current_present_us - now_us > interval_us))
    return "fg_pipeline_content_stale";
  p->last_submit_sequence = submit_sequence;
  p->content_ready = 0;
  return "none";
}
#ifdef __cplusplus
}
#endif
