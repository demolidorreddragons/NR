#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

// Bubble write gate: no CPU display write until, in the same
// plugin load and registration generation, all of these are
// evidenced: coherent registration retained, flip-status
// identity proven, qualified surface layout, 30 consecutive
// flip events whose GetFlipStatus currentBuffer lies inside
// the registration (FIFO record pairing cannot align at
// registration: first events fire for pre-registration
// pending flips), and the hook-context GPU fence label. Any mismatch,
// desync, generation change or toggle-off resets evidence.
// This header is pure logic shared by main.c and host tests.
#define PNE_BUBBLE_SCANOUT_MIN_EVENTS 30u
#define PNE_BUBBLE_EVENT_MAX_AGE_US 250000ull

typedef struct PneBubbleScanoutEvidence {
  uint64_t generation;
  uint32_t consecutive;
  uint32_t index_mask;
} PneBubbleScanoutEvidence;

static inline void pne_bubble_scanout_reset(
    PneBubbleScanoutEvidence* e) {
  if (!e) return;
  e->generation = 0;
  e->consecutive = 0;
  e->index_mask = 0;
}

// Feed one flip event. Returns 1 only for a coherent paired
// sample; anything else resets the streak (fail-closed).
static inline int pne_bubble_scanout_add(
    PneBubbleScanoutEvidence* e, uint64_t generation,
    int32_t record_index, int32_t status_result,
    int32_t current_buffer, int32_t num_pending,
    int32_t buffer_num, uint64_t event_age_us) {
  if (!e) return 0;
  if (generation == 0 || record_index < 0 || record_index >= 32 ||
      status_result != 0 || current_buffer != record_index ||
      buffer_num < 2 || num_pending < 0 ||
      num_pending > buffer_num ||
      event_age_us > PNE_BUBBLE_EVENT_MAX_AGE_US) {
    pne_bubble_scanout_reset(e);
    return 0;
  }
  if (e->generation != generation) {
    e->generation = generation;
    e->consecutive = 0;
    e->index_mask = 0;
  }
  ++e->consecutive;
  e->index_mask |= 1u << (uint32_t)record_index;
  return 1;
}

// Event/status evidence used by the plugin: current must
// be inside [start, start+num), status ok, pending bounded
// by the buffer count. Distinctness is enforced by
// pne_bubble_scanout_proven, so a constant current (status
// stuck) never proves. Anything else resets (fail-closed).
static inline int pne_bubble_scanout_add_current(
    PneBubbleScanoutEvidence* e, uint64_t generation,
    int32_t status_result, int32_t current_buffer,
    int32_t num_pending, int32_t start, int32_t buffer_num) {
  if (!e) return 0;
  if (generation == 0 || status_result != 0 || start < 0 ||
      buffer_num < 2 || current_buffer < start ||
      current_buffer >= start + buffer_num ||
      current_buffer >= 32 || num_pending < 0 ||
      num_pending > buffer_num) {
    pne_bubble_scanout_reset(e);
    return 0;
  }
  if (e->generation != generation) {
    e->generation = generation;
    e->consecutive = 0;
    e->index_mask = 0;
  }
  ++e->consecutive;
  e->index_mask |= 1u << (uint32_t)current_buffer;
  return 1;
}

static inline int pne_bubble_scanout_proven(
    const PneBubbleScanoutEvidence* e, uint64_t generation) {
  if (!e || generation == 0 || e->generation != generation ||
      e->consecutive < PNE_BUBBLE_SCANOUT_MIN_EVENTS)
    return 0;
  uint32_t distinct = 0;
  for (uint32_t m = e->index_mask; m; m >>= 1) distinct += m & 1u;
  return distinct >= 2;
}

// Mirror of display_surface_qualified bounds (display_overlay).
static inline int pne_bubble_layout_qualified(
    uint32_t pixel_format, int32_t tiling_mode, uint32_t width,
    uint32_t height, uint32_t pitch) {
  if (pixel_format != 0x88000000u && pixel_format != 0x80000000u)
    return 0;
  if (tiling_mode != 0 && tiling_mode != 1) return 0;
  if (width < 64 || height < 64 || width > 7680 ||
      height > 4320 || pitch < width || pitch > 8192)
    return 0;
  if (tiling_mode == 0 && (pitch % 128u) != 0) return 0;
  return 1;
}

typedef struct PneBubbleGateInput {
  int registration_stored;
  int identity_proven;
  int layout_qualified;
  int scanout_proven;
  int gpu_fence_proven;
} PneBubbleGateInput;

static inline const char* pne_bubble_gate_blocker(
    const PneBubbleGateInput* in) {
  if (!in || !in->registration_stored)
    return "registration_missing";
  if (!in->identity_proven) return "index_identity_unproven";
  if (!in->layout_qualified) return "layout_unqualified";
  if (!in->scanout_proven) return "scanout_timing_unproven";
  if (!in->gpu_fence_proven) return "gpu_order_unproven";
  return "ready";
}

// Draw targets: the buffers already submitted and queued
// behind the one on scanout, in display order. Drawing
// into currentBuffer races scanout itself: the bubble sits
// in the top rows, which scanout passes ~0.1-0.7 ms after
// the flip event at 2160p60, so even an 85 us blit that
// starts 77 us after the event lands partly behind the
// scanout beam and the circle tears/deforms on screen
// (device a600648: draw_us=85, bubble still deformed).
// Queued buffers are not scanned out yet and the title
// cannot render into them again until they have been
// displayed, so writing the bubble there -- repeated every
// flip event, last write a full interval before display,
// after that frame's GPU work -- removes the race instead
// of racing it faster. num_pending bounds the queued set:
// buffers beyond it may still be rendering and are never
// touched; pending==0 yields no target (skip, never fall
// back to the scanout buffer). Returns target count;
// out_rel receives indices relative to start.
static inline int32_t pne_bubble_pending_targets(
    int32_t start, int32_t buffer_num, int32_t current_buffer,
    int32_t num_pending, int32_t* out_rel, int32_t out_cap) {
  if (!out_rel || out_cap < 1 || start < 0 || buffer_num < 2 ||
      current_buffer < start ||
      current_buffer >= start + buffer_num || num_pending < 0)
    return 0;
  int32_t count = num_pending;
  if (count > buffer_num - 1) count = buffer_num - 1;
  if (count > out_cap) count = out_cap;
  const int32_t rel = current_buffer - start;
  for (int32_t i = 0; i < count; ++i)
    out_rel[i] = (rel + 1 + i) % buffer_num;
  return count;
}

static inline int pne_bubble_gate_ready(
    const PneBubbleGateInput* in) {
  return in && in->registration_stored && in->identity_proven &&
         in->layout_qualified && in->scanout_proven &&
         in->gpu_fence_proven;
}
#ifdef __cplusplus
}
#endif
