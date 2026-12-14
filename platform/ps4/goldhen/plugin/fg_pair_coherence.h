#pragma once
#include <stdint.h>
#include <string.h>
#ifdef __cplusplus
extern "C" {
#endif
// Coherent-capture proof for the FG synthesis pair
// gen(N-2,N-1) (fg_submit_history.h identity + this header).
//
// Root cause this fixes: pixels_coherent crossed into the
// synthesis gate as a hardcoded 0 in main.c, so stage 2
// could never synthesize on device however complete every
// other proof was -- a dead gate, not a fail-closed one:
// no evidence path existed that could ever set it. The
// pixels probe proves a presented consecutive pair, which
// is not the submitted pair synthesis reads: a submitted
// frame's pixels are final only once its GPU work finished
// and the buffer cannot be recycled as a render target
// while synthesis reads it.
//
// The proof is the conjunction, all at the synthesis
// instant in the flip thread, none of it assumed:
// - pair identity/order/freshness from submit history
//   (caller passes pair_ok; identity alone is not pixels);
// - the presented-pair pixels probe coherent in the same
//   registration generation/layout (capture path proven);
// - numGpuFlipPending == 0: the GPU has processed every
//   submitted flip, so the rendering command buffers ahead
//   of the pair's flips have completed -- the same
//   gpu_pending==0 evidence the own-flip submit instant
//   already requires, not a new semantics assumption. A
//   30 fps title on a 60 Hz display is exactly the shape
//   where flips wait for vsync after the GPU is done;
// - numFlipPending >= 2: both pair buffers are still in
//   the flip queue (the last two submitted flips), so
//   neither is the presenting buffer nor a render target
//   the title can write into during synthesis. With
//   pending < 2 the previous buffer may already present or
//   be recycled (num==2: it IS the next render target);
// - currentBuffer distinct from both pair indices and at
//   least 3 registered buffers, so presenting + queued
//   pair are three distinct surfaces;
// - bounded tile checksums of both pair buffers readable
//   now, and -- checked by the caller after synthesis,
//   before arming -- byte-identical across the synthesis
//   window (pne_fg_pair_checksums_stable). A writer the
//   queue evidence missed still has to leave five sampled
//   tiles per buffer untouched to pass, and any change
//   discards the synthesized content unarmed.
// Anything missing blocks by name; pixels_coherent stays 0
// and the synthesis gate keeps naming
// fg_synthesis_pixels_unproven. This header authorizes
// nothing by itself: opt-ins, stage-1 proof, layout,
// decision, cost and deadline gates are unchanged.

#define PNE_FG_PAIR_TILE 64u
#define PNE_FG_PAIR_TILES_PER_BUFFER 5u

typedef struct PneFgPairCoherenceInput {
  int pair_identity_ok;      // submit-history pair verdict
  int presented_probe_coherent;  // pixels probe, same gen
  int32_t game_start;
  int32_t game_num;
  int32_t previous_index;    // absolute, N-2
  int32_t current_index;     // absolute, N-1
  int32_t presenting_index;  // GetFlipStatus.currentBuffer
  int32_t flip_pending;      // numFlipPending
  int32_t gpu_flip_pending;  // numGpuFlipPending
  int checksums_readable;    // both buffers, all tiles
} PneFgPairCoherenceInput;

// "none" only when the queued pair's pixels are proven
// final and stable for a synthesis read at this instant.
static inline const char* pne_fg_pair_coherence_blocker(
    const PneFgPairCoherenceInput* in) {
  if (!in) return "fg_pair_coherence_input_missing";
  if (!in->pair_identity_ok)
    return "fg_pair_coherence_identity_unproven";
  if (!in->presented_probe_coherent)
    return "fg_pair_coherence_presented_probe_unproven";
  if (in->game_start < 0 || in->game_num < 3 ||
      in->game_num > 16 ||
      in->previous_index < in->game_start ||
      in->previous_index >= in->game_start + in->game_num ||
      in->current_index < in->game_start ||
      in->current_index >= in->game_start + in->game_num ||
      in->previous_index == in->current_index ||
      in->presenting_index < in->game_start ||
      in->presenting_index >= in->game_start + in->game_num ||
      in->presenting_index == in->previous_index ||
      in->presenting_index == in->current_index)
    return "fg_pair_coherence_index_invalid";
  if (in->gpu_flip_pending != 0)
    return "fg_pair_coherence_gpu_pending";
  if (in->flip_pending < 2 ||
      in->flip_pending > in->game_num)
    return "fg_pair_coherence_pair_not_queued";
  if (!in->checksums_readable)
    return "fg_pair_coherence_checksums_unreadable";
  return "none";
}

static inline int pne_fg_pair_coherent(
    const PneFgPairCoherenceInput* in) {
  return strcmp(pne_fg_pair_coherence_blocker(in), "none") ==
         0;
}

// Tile origins sampled per buffer: four corners + centre,
// clamped inside the surface. Geometry too small for the
// tile fails closed (returns 0) instead of sampling a
// partial tile the checksum helper would reject anyway.
static inline int pne_fg_pair_tile_origin(
    uint32_t width, uint32_t height, uint32_t tile,
    uint32_t* tile_x, uint32_t* tile_y) {
  if (!tile_x || !tile_y || width < PNE_FG_PAIR_TILE ||
      height < PNE_FG_PAIR_TILE ||
      tile >= PNE_FG_PAIR_TILES_PER_BUFFER)
    return 0;
  const uint32_t right = width - PNE_FG_PAIR_TILE;
  const uint32_t bottom = height - PNE_FG_PAIR_TILE;
  switch (tile) {
    case 0: *tile_x = 0; *tile_y = 0; break;
    case 1: *tile_x = right; *tile_y = 0; break;
    case 2: *tile_x = 0; *tile_y = bottom; break;
    case 3: *tile_x = right; *tile_y = bottom; break;
    default: *tile_x = right / 2; *tile_y = bottom / 2; break;
  }
  return 1;
}

// Post-synthesis stability: every sampled tile of both
// pair buffers identical before/after. Any difference (or
// a missing sample) discards the synthesized content; the
// caller must not arm it and must not count the attempt
// as synthesized.
static inline int pne_fg_pair_checksums_stable(
    const uint64_t before[PNE_FG_PAIR_TILES_PER_BUFFER * 2u],
    const uint64_t after[PNE_FG_PAIR_TILES_PER_BUFFER * 2u]) {
  if (!before || !after) return 0;
  for (uint32_t i = 0; i < PNE_FG_PAIR_TILES_PER_BUFFER * 2u;
       ++i)
    // A zero sample is a missing sample (the caller's arrays
    // are zero-initialized), not evidence of stability: two
    // never-filled arrays compared equal and passed. A real
    // FNV tile hash of exactly 0 discards this attempt and
    // retries on a later pair, fail-closed.
    if (!before[i] || !after[i] || before[i] != after[i])
      return 0;
  return 1;
}
#ifdef __cplusplus
}
#endif
