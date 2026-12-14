#pragma once
#include <stdint.h>
#include <string.h>
#include "own_flip_probe.h"
#ifdef __cplusplus
extern "C" {
#endif
// Submit-history index identity for FG pair selection.
//
// Root cause this fixes: the substitute synthesis pair used
// to be (currentBuffer, currentBuffer+1 mod num) labelled
// with submit sequences next_submit-2/next_submit-1. With a
// flip queue that never drains (pending>=1, device pending=3)
// those are different frames: currentBuffer is the frame
// presenting now (submitted pending-depth frames ago), the
// rel+1 buffer is an assumption about ring order, and the
// generated frame inserted at submit N queues behind every
// pending flip, presenting after N-1. Labelling presented
// buffers with submit sequences made the pair identity false
// by exactly the queue depth, so gen(N-2,N-1) was neither
// the pair synthesized nor the slot it presented in.
//
// The pair for submit N is the last two *submitted* real
// frames (N-2, N-1): their indices come from this history,
// recorded in the SubmitAndFlip hook after the game's submit
// returns, never from ring arithmetic. No history, a gap, a
// handle/generation change, a failed submit or a stale pair
// blocks by name; nothing is assumed about index rotation
// (a title may submit any in-range index sequence).
//
// Coherence is separate evidence: a submitted frame's pixels
// are final only once its GPU work completed. This header
// proves identity/order only; pixels_coherent still needs
// its own proof and stays 0 until then.

// 64 records: pair identity needs the newest two, FG
// cadence (below) needs 30+ intervals from submit-hook
// timestamps; 8 records could never prove cadence.
#define PNE_FG_SUBMIT_HISTORY_CAP 64u

typedef struct PneFgSubmitRecord {
  uint64_t sequence;    // submit sequence (hook counter)
  uint64_t generation;  // registration generation, 0 unknown
  int32_t handle;
  int32_t index;        // absolute display buffer index
  int flip_mode_is_vsync;
  uint64_t submit_us;
} PneFgSubmitRecord;

typedef struct PneFgSubmitHistory {
  PneFgSubmitRecord records[PNE_FG_SUBMIT_HISTORY_CAP];
  uint32_t head;   // next write slot
  uint32_t count;  // valid records, <= cap
} PneFgSubmitHistory;

static inline void pne_fg_submit_history_init(
    PneFgSubmitHistory* h) {
  if (!h) return;
  memset(h, 0, sizeof(*h));
}

// Record one successful game submit. Sequences must advance
// by exactly one; a gap/replay/handle or generation change
// resets the history to just this record (evidence never
// mixes registrations or skips a frame silently). Failed
// submits (result != 0) and unknown identity record nothing
// and break consecutiveness, so a later pair cannot claim
// frames either side of a dropped flip are consecutive.
static inline void pne_fg_submit_history_add(
    PneFgSubmitHistory* h, int32_t submit_result,
    uint64_t sequence, uint64_t generation, int32_t handle,
    int32_t index, int flip_mode_is_vsync, uint64_t submit_us) {
  if (!h) return;
  if (submit_result != 0 || !sequence || handle <= 0 ||
      index < 0 || !submit_us) {
    pne_fg_submit_history_init(h);
    return;
  }
  if (h->count) {
    const PneFgSubmitRecord* last =
        &h->records[(h->head + PNE_FG_SUBMIT_HISTORY_CAP - 1) %
                    PNE_FG_SUBMIT_HISTORY_CAP];
    if (sequence != last->sequence + 1 ||
        handle != last->handle ||
        (generation && last->generation &&
         generation != last->generation) ||
        submit_us < last->submit_us) {
      pne_fg_submit_history_init(h);
    }
  }
  PneFgSubmitRecord* r = &h->records[h->head];
  r->sequence = sequence;
  r->generation = generation;
  r->handle = handle;
  r->index = index;
  r->flip_mode_is_vsync = flip_mode_is_vsync;
  r->submit_us = submit_us;
  h->head = (h->head + 1) % PNE_FG_SUBMIT_HISTORY_CAP;
  if (h->count < PNE_FG_SUBMIT_HISTORY_CAP) ++h->count;
}

typedef struct PneFgSubmitPair {
  PneFgSubmitRecord previous;  // N-2
  PneFgSubmitRecord current;   // N-1
  uint64_t submit_sequence;    // N = current.sequence + 1
} PneFgSubmitPair;

// The pair gen(N-2,N-1) for the next submit N, or a named
// blocker. The pair must be the two newest records, distinct
// in-range indices, same handle/generation as the caller,
// VSYNC flips, and fresh: current submitted within the last
// two intervals (a stalled title's pair is stale content for
// the next slot, however correct its identity).
static inline const char* pne_fg_submit_history_pair(
    const PneFgSubmitHistory* h, uint64_t generation,
    int32_t handle, int32_t game_start, int32_t game_num,
    uint64_t interval_us, uint64_t now_us,
    PneFgSubmitPair* out) {
  if (!h || !out) return "fg_submit_history_missing";
  if (h->count < 2) return "fg_submit_history_missing";
  const PneFgSubmitRecord* cur =
      &h->records[(h->head + PNE_FG_SUBMIT_HISTORY_CAP - 1) %
                  PNE_FG_SUBMIT_HISTORY_CAP];
  const PneFgSubmitRecord* prev =
      &h->records[(h->head + PNE_FG_SUBMIT_HISTORY_CAP - 2) %
                  PNE_FG_SUBMIT_HISTORY_CAP];
  if (cur->sequence != prev->sequence + 1)
    return "fg_submit_history_gap";
  if (handle <= 0 || cur->handle != handle ||
      prev->handle != handle)
    return "fg_submit_history_handle_mismatch";
  if (!generation || (cur->generation &&
                      cur->generation != generation) ||
      (prev->generation && prev->generation != generation))
    return "fg_submit_history_generation_mismatch";
  if (game_start < 0 || game_num < 2 || game_num > 16 ||
      prev->index < game_start ||
      prev->index >= game_start + game_num ||
      cur->index < game_start ||
      cur->index >= game_start + game_num ||
      prev->index == cur->index)
    return "fg_submit_history_index_invalid";
  if (!prev->flip_mode_is_vsync || !cur->flip_mode_is_vsync)
    return "fg_submit_history_flip_mode_unproven";
  if (!interval_us || !now_us || now_us < cur->submit_us ||
      now_us - cur->submit_us > 2 * interval_us ||
      cur->submit_us <= prev->submit_us ||
      // A burst pair (catch-up submits after a hitch,
      // spacing near zero) is not a cadence pair: block it
      // here instead of burning a bounded synthesis attempt
      // on content the arm judge then rejects as stale.
      cur->submit_us - prev->submit_us >
          interval_us + interval_us / 2 ||
      cur->submit_us - prev->submit_us < interval_us / 2)
    return "fg_submit_history_stale";
  out->previous = *prev;
  out->current = *cur;
  out->submit_sequence = cur->sequence + 1;
  return "none";
}

// FG cadence from submit-hook timestamps (0.25): the flip
// thread's wake times are not frame cadence -- a heavy
// overlay draw starved it and reset the streak, so FG never
// reached 30 intervals on device. Submit timestamps are
// recorded in the hook for every real frame regardless of
// flip-thread load. Same thresholds/window as flip cadence
// (pne_flip_cadence_add); only exact-generation records
// feed it. Returns intervals in the rebuilt cadence.
static inline uint32_t pne_fg_submit_cadence(
    const PneFgSubmitHistory* h, uint64_t generation,
    PneFlipCadence* out) {
  if (!out) return 0;
  pne_flip_cadence_reset(out, generation);
  if (!h || !generation) return 0;
  for (uint32_t i = 0; i < h->count; ++i) {
    const PneFgSubmitRecord* r =
        &h->records[(h->head + PNE_FG_SUBMIT_HISTORY_CAP -
                     h->count + i) %
                    PNE_FG_SUBMIT_HISTORY_CAP];
    if (r->generation != generation) {
      pne_flip_cadence_reset(out, generation);
      continue;
    }
    pne_flip_cadence_add(out, generation, r->submit_us);
  }
  return out->intervals;
}
#ifdef __cplusplus
}
#endif
