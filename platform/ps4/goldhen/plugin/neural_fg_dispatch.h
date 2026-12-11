#pragma once
#include <stdint.h>
#include "neural_fg_device_gate.h"
#ifdef __cplusplus
extern "C" {
#endif
// Final neural dispatch + FG presentation authorization.
// Pure logic shared by plugin and host tests. This never
// submits GPU work or flips by itself: it authorizes exactly
// one generation/sequence only when device evidence AND the
// still-missing semantic/descriptor/own-flip proofs are all
// present. Any doubt is fail-closed with a named blocker.
typedef struct PneNeuralFgDispatchInput {
  PneNeuralFgGateInput gate;
  int shader_semantics_complete;
  int descriptor_qualified;
  int own_flip_proven;
  uint64_t generation;
  uint64_t sequence;
  uint64_t now_us;
  uint64_t deadline_us;
  uint32_t width;
  uint32_t height;
  uint32_t tile_size;
  uint32_t stage_count;
} PneNeuralFgDispatchInput;
typedef struct PneNeuralFgDispatchState {
  uint64_t last_generation;
  uint64_t last_sequence;
  int has_last;
} PneNeuralFgDispatchState;
typedef struct PneNeuralFgDispatchVerdict {
  int authorized;
  const char* blocker;
  uint64_t tiles;
  uint64_t dispatches;
} PneNeuralFgDispatchVerdict;
static inline PneNeuralFgDispatchVerdict pne_neural_fg_dispatch_evaluate(
    PneNeuralFgDispatchState* state,
    const PneNeuralFgDispatchInput* in) {
  PneNeuralFgDispatchVerdict v = {0, "dispatch_input_missing", 0, 0};
  if (!state || !in) return v;
  const char* gate_blocker = pne_neural_fg_gate_blocker(&in->gate);
  if (!pne_neural_fg_gate_ready(&in->gate)) { v.blocker = gate_blocker; return v; }
  if (!in->shader_semantics_complete) { v.blocker = "shader_semantics_incomplete"; return v; }
  if (!in->descriptor_qualified) { v.blocker = "descriptor_unqualified"; return v; }
  if (!in->own_flip_proven) { v.blocker = "own_flip_unproven"; return v; }
  if (!in->generation || !in->sequence || !in->width || !in->height ||
      !in->tile_size || !in->stage_count) { v.blocker = "dispatch_geometry_invalid"; return v; }
  if (!in->deadline_us || in->now_us >= in->deadline_us) { v.blocker = "dispatch_deadline_missed"; return v; }
  if (state->has_last && in->generation == state->last_generation &&
      in->sequence <= state->last_sequence) { v.blocker = "dispatch_replay"; return v; }
  if (state->has_last && in->generation < state->last_generation) { v.blocker = "dispatch_stale_generation"; return v; }
  const uint64_t tiles_x = (in->width + in->tile_size - 1) / in->tile_size;
  const uint64_t tiles_y = (in->height + in->tile_size - 1) / in->tile_size;
  if (tiles_x > UINT64_MAX / tiles_y) { v.blocker = "dispatch_overflow"; return v; }
  v.tiles = tiles_x * tiles_y;
  if (v.tiles > UINT64_MAX / in->stage_count) { v.blocker = "dispatch_overflow"; v.tiles = 0; return v; }
  v.dispatches = v.tiles * in->stage_count;
  state->last_generation = in->generation;
  state->last_sequence = in->sequence;
  state->has_last = 1;
  v.authorized = 1;
  v.blocker = "none";
  return v;
}
#ifdef __cplusplus
}
#endif
