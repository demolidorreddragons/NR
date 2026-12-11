#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "neural_fg_device_gate.h"

// v15 pixels probe (device side): coherent capture of TWO
// CONSECUTIVE frames, one 64x64 tile checksum each.
//
// Why this exists: until v13 the only pixels_probe in main.c
// ran behind `pne_bubble_gate_ready()` (scanout + identity +
// layout + GPU fence). On the v13 klog the bubble gate never
// became ready, so `pixels_probe` never appeared in the log
// at all -- no evidence whether pixels were even readable.
// This probe is decoupled from the bubble gate and from the
// GPU fence: it runs on every flip event once its own
// preconditions hold (registration stored, layout qualified,
// scanout proven -- all in the same generation), and it logs
// its blocker once per generation so the klog shows exactly
// which precondition is missing instead of silence.
//
// What it proves (per generation):
//  - two flip events in a row presented consecutive ring
//    buffers (rel advances by exactly 1 mod num);
//  - both events are in the same registration generation
//    with the same layout fingerprint (pixel format, tiling,
//    width, height, pitch) and the same scanout evidence;
//  - the inter-event interval is (0, 100000] us, matching
//    the host `frame_capture_evidence` consecutiveness bound;
//  - a bounded 64x64 tile checksum read succeeded for each
//    frame (cur_ok/prev_ok), each checksum taken at that
//    frame's own flip instant. The previous checksum is
//    CACHED from the previous event, never re-read: with
//    num==2 the previous buffer may already be the game's
//    next render target, so a re-read could mix frames.
//
// What it does NOT prove (fail-closed, no relaxation):
//  - the tile checksum reads raw buffer bytes in pitch-linear
//    order (the same `pne_pixels_tile_checksum` the gate
//    already used). For tilingMode 0 those bytes are permuted
//    relative to RGBA8; the checksum proves the tile region
//    is readable and stable per frame, not a decoded RGBA8
//    tile. Decoded RGBA8 64x64 capture is proven host-side
//    by `frame_capture_evidence` / `display_read_tile_rgba8`.
//  - equal checksums are NOT required: a static screen
//    (menu, paused game) legitimately presents identical
//    consecutive frames. Coherence is consecutiveness +
//    same generation/layout/scanout + both reads ok.
//  - nothing here authorizes neural dispatch, FG
//    presentation, or any buffer write. `pixels_ok` only
//    feeds the existing neural/FG gate input alongside
//    `export_verified`, which still requires the audited
//    packed export hash-verified on device.
#define PNE_PIXELS_PROBE_TILE 64u
#define PNE_PIXELS_PROBE_MAX_DT_US 100000ull

typedef struct PnePixelsProbeInput {
  uint64_t generation;
  int registration_stored;
  int layout_qualified;
  int scanout_proven;
  int32_t start;
  int32_t num;
  int32_t rel;          // current buffer, relative to start
  int32_t current_abs;  // GetFlipStatus currentBuffer
  uint64_t event_us;    // flip-event instant (monotonic us)
  const uint8_t* current_buffer;  // disp.buffers[rel]
  uint32_t pixel_format;
  int32_t tiling_mode;
  uint32_t width;
  uint32_t height;
  uint32_t pitch;  // pitchInPixel
} PnePixelsProbeInput;

typedef struct PnePixelsProbe {
  uint64_t generation;        // generation of cached prev frame
  uint64_t probe_generation;  // generation with a proven pair (0 = none)
  int coherent;
  int cur_ok;
  int prev_ok;
  uint64_t cur_sum;
  uint64_t prev_sum;
  int32_t prev_rel;
  int32_t cur_rel;
  uint64_t prev_event_us;
  uint64_t dt_us;
  // Layout fingerprint of the proven pair (and of the cached
  // prev frame while pairing); any change restarts pairing.
  int32_t start;
  int32_t num;
  uint32_t pixel_format;
  int32_t tiling_mode;
  uint32_t width;
  uint32_t height;
  uint32_t pitch;
  const uint8_t* prev_buffer;
  int has_prev;
  const char* blocker;
} PnePixelsProbe;

static inline void pne_pixels_probe_reset(PnePixelsProbe* s) {
  if (!s) return;
  s->generation = 0;
  s->probe_generation = 0;
  s->coherent = 0;
  s->cur_ok = 0;
  s->prev_ok = 0;
  s->cur_sum = 0;
  s->prev_sum = 0;
  s->prev_rel = -1;
  s->cur_rel = -1;
  s->prev_event_us = 0;
  s->dt_us = 0;
  s->start = 0;
  s->num = 0;
  s->pixel_format = 0;
  s->tiling_mode = 0;
  s->width = 0;
  s->height = 0;
  s->pitch = 0;
  s->prev_buffer = 0;
  s->has_prev = 0;
  s->blocker = "capture_unproven";
}

static inline const char* pne_pixels_probe_blocker(
    const PnePixelsProbe* s) {
  if (!s) return "probe_state_missing";
  return s->coherent ? "none" : (s->blocker ? s->blocker : "capture_unproven");
}

static inline int pne_pixels_probe_layout_matches(
    const PnePixelsProbe* s, const PnePixelsProbeInput* in) {
  return s->pixel_format == in->pixel_format &&
         s->tiling_mode == in->tiling_mode &&
         s->width == in->width && s->height == in->height &&
         s->pitch == in->pitch && s->start == in->start &&
         s->num == in->num;
}

// Feed one flip event. Returns 1 when a coherent consecutive
// pair is proven for this generation (including a pair proven
// by an earlier event in the same generation, but only for a
// currently-valid event: registration stored, layout
// qualified, scanout proven, buffer readable and in range --
// an event that fails any of those drops the pair and
// returns 0 instead of latching pixels_ok true for the rest
// of the generation). 0 otherwise.
// Pure logic: no logging, no I/O, no dispatch.
static inline int pne_pixels_probe_feed(
    PnePixelsProbe* s, const PnePixelsProbeInput* in) {
  if (!s || !in) return 0;
  if (in->generation == 0) {
    s->has_prev = 0;
    s->coherent = 0;
    s->probe_generation = 0;
    s->blocker = "registration_missing";
    return 0;
  }
  // New registration generation: any previous pair or cached
  // prev frame belongs to the old registration and is void.
  // Clear the pair outputs too: a proven pair's cur_ok /
  // cur_sum / prev_sum describe the OLD generation, and
  // leaving them set would let a reader see a "proven" pair
  // that no longer exists (the same stale-*out class as a
  // failed self-test prepare leaving a half-built struct).
  if (s->probe_generation != 0 && s->probe_generation != in->generation) {
    s->has_prev = 0;
    s->coherent = 0;
    s->probe_generation = 0;
    s->cur_ok = 0;
    s->prev_ok = 0;
    s->cur_sum = 0;
    s->prev_sum = 0;
    s->prev_rel = -1;
    s->cur_rel = -1;
    s->dt_us = 0;
  }
  if (!in->registration_stored) {
    s->has_prev = 0;
    // A live pair does not survive its own preconditions:
    // the sticky return below must not keep reporting a
    // proven pair for an event whose registration, layout
    // or scanout evidence is gone. The neural/FG gate
    // re-checks these inputs per event anyway; dropping the
    // pair here only makes the probe's own verdict track
    // the current event instead of latching true for the
    // rest of the generation. Re-pairing needs a fresh
    // first frame + a consecutive second one.
    s->coherent = 0;
    s->probe_generation = 0;
    s->cur_ok = 0;
    s->prev_ok = 0;
    s->cur_sum = 0;
    s->prev_sum = 0;
    s->cur_rel = -1;
    s->prev_rel = -1;
    s->dt_us = 0;
    s->blocker = "registration_missing";
    return 0;
  }
  if (!in->layout_qualified) {
    s->has_prev = 0;
    s->coherent = 0;
    s->probe_generation = 0;
    s->cur_ok = 0;
    s->prev_ok = 0;
    s->cur_sum = 0;
    s->prev_sum = 0;
    s->cur_rel = -1;
    s->prev_rel = -1;
    s->dt_us = 0;
    s->blocker = "layout_unqualified";
    return 0;
  }
  if (!in->scanout_proven) {
    // No accumulation before scanout is proven: the current
    // buffer index is not yet trusted as the presented frame.
    s->has_prev = 0;
    s->coherent = 0;
    s->probe_generation = 0;
    s->cur_ok = 0;
    s->prev_ok = 0;
    s->cur_sum = 0;
    s->prev_sum = 0;
    s->cur_rel = -1;
    s->prev_rel = -1;
    s->dt_us = 0;
    s->blocker = "scanout_timing_unproven";
    return 0;
  }
  if (in->num < 2 || in->rel < 0 || in->rel >= in->num ||
      in->current_abs != in->start + in->rel ||
      !in->current_buffer || in->width < PNE_PIXELS_PROBE_TILE ||
      in->height < PNE_PIXELS_PROBE_TILE ||
      in->pitch < in->width) {
    s->has_prev = 0;
    s->coherent = 0;
    s->probe_generation = 0;
    s->cur_ok = 0;
    s->prev_ok = 0;
    s->cur_sum = 0;
    s->prev_sum = 0;
    s->cur_rel = -1;
    s->prev_rel = -1;
    s->dt_us = 0;
    s->blocker = "registration_or_surface_unqualified";
    return 0;
  }
  // A pair proven by an earlier event in this generation
  // stays proven ONLY for a currently-valid event: the v15
  // code returned 1 here before any precondition/surface
  // check, so a null buffer, an out-of-range rel or a lost
  // scanout still reported pixels_ok for the rest of the
  // generation. The checks above already rejected those
  // events (and dropped the pair); a layout change still
  // resets and re-pairs from this event.
  if (s->coherent && s->probe_generation == in->generation) {
    if (pne_pixels_probe_layout_matches(s, in)) return 1;
    pne_pixels_probe_reset(s);
  }
  uint64_t cur_sum = 0;
  const int cur_ok = pne_pixels_tile_checksum(
      in->current_buffer, in->pitch, in->width, in->height, 0, 0,
      PNE_PIXELS_PROBE_TILE, PNE_PIXELS_PROBE_TILE, &cur_sum);
  if (!cur_ok) {
    s->has_prev = 0;
    s->blocker = "pixels_tile_unreadable";
    return 0;
  }
  if (!s->has_prev) {
    // First frame of a candidate pair: cache its checksum
    // at this instant; the next event decides consecutiveness.
    s->generation = in->generation;
    s->prev_rel = in->rel;
    s->prev_event_us = in->event_us;
    s->prev_sum = cur_sum;
    s->prev_ok = 1;
    s->prev_buffer = in->current_buffer;
    s->start = in->start;
    s->num = in->num;
    s->pixel_format = in->pixel_format;
    s->tiling_mode = in->tiling_mode;
    s->width = in->width;
    s->height = in->height;
    s->pitch = in->pitch;
    s->has_prev = 1;
    s->blocker = "awaiting_consecutive_frame";
    return 0;
  }
  if (s->generation != in->generation) {
    s->blocker = "pixels_generation_changed";
  } else if (!pne_pixels_probe_layout_matches(s, in)) {
    s->blocker = "pixels_layout_changed";
  } else if (in->rel != (s->prev_rel + 1) % s->num ||
             in->current_buffer == s->prev_buffer ||
             in->event_us <= s->prev_event_us ||
             in->event_us - s->prev_event_us >
                 PNE_PIXELS_PROBE_MAX_DT_US) {
    s->blocker = "frames_not_consecutive";
  } else {
    s->coherent = 1;
    s->probe_generation = in->generation;
    s->cur_ok = 1;
    s->prev_ok = 1;
    s->cur_sum = cur_sum;
    s->cur_rel = in->rel;
    s->dt_us = in->event_us - s->prev_event_us;
    s->blocker = "none";
    return 1;
  }
  // Pair failed: the current frame becomes the cached prev
  // candidate for the next event (same generation/layout).
  s->generation = in->generation;
  s->prev_rel = in->rel;
  s->prev_event_us = in->event_us;
  s->prev_sum = cur_sum;
  s->prev_ok = 1;
  s->prev_buffer = in->current_buffer;
  s->start = in->start;
  s->num = in->num;
  s->pixel_format = in->pixel_format;
  s->tiling_mode = in->tiling_mode;
  s->width = in->width;
  s->height = in->height;
  s->pitch = in->pitch;
  s->has_prev = 1;
  return 0;
}

#ifdef __cplusplus
}
#endif
