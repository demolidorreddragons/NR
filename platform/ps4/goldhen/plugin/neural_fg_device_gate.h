#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

// Device-side neural/FG gate: pure logic shared by main.c and
// host tests. Neural dispatch and FG presentation stay off
// until every input is evidenced in the same load/registration
// generation. A tile checksum read is evidence of readable
// pixels only; it never authorizes dispatch/presentation by
// itself, and export_verified stays 0 until the audited packed
// export is loaded and hash-verified on device.
typedef struct PneNeuralFgGateInput {
  int registration_stored;
  int identity_proven;
  int layout_qualified;
  int scanout_proven;
  int gpu_fence_proven;
  int pixels_tile_read_ok;
  int export_verified;
} PneNeuralFgGateInput;

static inline const char* pne_neural_fg_gate_blocker(
    const PneNeuralFgGateInput* in) {
  if (!in) return "gate_input_missing";
  if (!in->registration_stored) return "registration_missing";
  if (!in->identity_proven) return "index_identity_unproven";
  if (!in->layout_qualified) return "layout_unqualified";
  if (!in->scanout_proven) return "scanout_timing_unproven";
  if (!in->gpu_fence_proven) return "gpu_fence_unproven";
  if (!in->pixels_tile_read_ok) return "pixels_unproven";
  if (!in->export_verified) return "export_unverified";
  return "none";
}

static inline int pne_neural_fg_gate_ready(
    const PneNeuralFgGateInput* in) {
  return in && in->registration_stored && in->identity_proven &&
         in->layout_qualified && in->scanout_proven &&
         in->gpu_fence_proven && in->pixels_tile_read_ok &&
         in->export_verified;
}

// Bounded read-only FNV-1a checksum of a tile inside a linear
// 4-byte-per-pixel surface. Returns 0 (fail-closed) on any
// out-of-bounds geometry; never reads outside pitch*height*4.
static inline int pne_pixels_tile_checksum(
    const uint8_t* buffer, uint32_t pitch_pixels,
    uint32_t width, uint32_t height, uint32_t tile_x,
    uint32_t tile_y, uint32_t tile_w, uint32_t tile_h,
    uint64_t* out_checksum) {
  if (!buffer || !out_checksum || pitch_pixels < width ||
      width == 0 || height == 0 || tile_w == 0 || tile_h == 0 ||
      tile_x > width || tile_y > height ||
      tile_w > width - tile_x || tile_h > height - tile_y)
    return 0;
  uint64_t hash = 1469598103934665603ull;
  for (uint32_t y = 0; y < tile_h; ++y) {
    const uint8_t* row =
        buffer + ((uint64_t)(tile_y + y) * pitch_pixels + tile_x) * 4;
    for (uint32_t i = 0; i < tile_w * 4; ++i) {
      hash ^= row[i];
      hash *= 1099511628211ull;
    }
  }
  *out_checksum = hash;
  return 1;
}

#ifdef __cplusplus
}
#endif
