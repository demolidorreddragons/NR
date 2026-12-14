#pragma once
#include <stdint.h>
#include <string.h>
#ifdef __cplusplus
extern "C" {
#endif

// Display-surface image_enhance dispatch gate: pure logic
// shared by plugin main.c (C) and the host test. This is
// the self-test -> display path: after the own-surface
// self-test qualifies the raw-buffer descriptor ABI in the
// same load, the same DCB shape (SetCsShader + user-data +
// DispatchDirect + EOP fence) is pre-staged per registered
// display buffer and submitted post-flip from the submit
// hook for the queued buffer behind scanout.
//
// Default OFF (0.26): display dispatch and the enhance
// self-test run only behind this exact-token opt-in file,
// read on the input thread. Up+X alone arms the fence
// probe only; it never submits a compute DCB.
// Queued-target, once-per-cycle, and single-flight rules
// below bound the first device proof run. Every
// other precondition is evidenced or fail-closed here:
// - descriptor qualified + hook submit proven same load
//   (bridge plan ready; structural bits are gone),
// - bubble gate ready (registration/identity/scanout/
//   layout/fence) so the queued target is known, never
//   guessed, and pending >= 1 so the target is submitted
//   and queued behind scanout, never the scanout buffer
//   and never a buffer still rendering,
// - once per presentation cycle per buffer: enhance is
//   not idempotent, so a buffer already enhanced since it
//   was last displayed is never dispatched again (the
//   bubble redraw-every-event pattern would compound),
// - single-flight: no second dispatch while the previous
//   fence label is unseen, so descriptor table/DCB slots
//   are never rewritten under a live dispatch and a slow
//   dispatch skips (counted) instead of queueing up,
// - generation match: staged slots from a previous
//   registration never submit.

#define PNE_GPU_DISPLAY_OPT_IN_TOKEN \
  "PNE_GPU_DISPLAY_ENHANCE_V1"
#define PNE_GPU_DISPLAY_OPT_IN_PATH \
  "/data/GoldHEN/ps4_neural_engine_gpu_display_enhance.txt"

// Exact token only, optional single trailing newline.
static inline int pne_gpu_display_opt_in_parse(
    const char* text, uint32_t length) {
  if (!text) return 0;
  const uint32_t token_len =
      (uint32_t)(sizeof(PNE_GPU_DISPLAY_OPT_IN_TOKEN) - 1);
  if (length == token_len + 1 && text[token_len] == '\n')
    length = token_len;
  if (length != token_len) return 0;
  return memcmp(text, PNE_GPU_DISPLAY_OPT_IN_TOKEN,
                token_len) == 0;
}

typedef struct PneGpuDisplayGateInput {
  int opt_in;              // exact-token file present
  int plan_ready;          // bridge: zero blockers
  int bubble_gate_ready;   // identity/scanout/layout/fence
  int staged;              // per-buffer DCB slots staged
  uint64_t staged_generation;
  uint64_t generation;     // current registration
  int32_t target_rel;      // queued target, -1 = none
  int32_t current_rel;     // buffer on scanout
  int32_t num_pending;     // queued behind scanout
  int target_enhanced_this_cycle;
  int dispatch_in_flight;  // previous label unseen
  int failed_latched;      // submit/label failure this load
} PneGpuDisplayGateInput;

static inline const char* pne_gpu_display_blocker(
    const PneGpuDisplayGateInput* in) {
  if (!in) return "gpu_display_input_missing";
  if (in->failed_latched) return "gpu_display_failed_latched";
  if (!in->opt_in) return "gpu_display_disabled";
  if (!in->plan_ready) return "gpu_display_plan_not_ready";
  if (!in->bubble_gate_ready)
    return "gpu_display_bubble_gate_not_ready";
  if (!in->staged || in->generation == 0 ||
      in->staged_generation != in->generation)
    return "gpu_display_not_staged";
  if (in->num_pending < 1 || in->target_rel < 0 ||
      in->target_rel == in->current_rel)
    return "gpu_display_no_queued_target";
  if (in->target_enhanced_this_cycle)
    return "gpu_display_already_enhanced_this_cycle";
  if (in->dispatch_in_flight)
    return "gpu_display_dispatch_in_flight";
  return "none";
}

static inline int pne_gpu_display_may_submit(
    const PneGpuDisplayGateInput* in) {
  const char* b = pne_gpu_display_blocker(in);
  return b[0] == 'n' && b[1] == 'o' && b[2] == 'n' &&
         b[3] == 'e';
}

// Queued target behind scanout: the next buffer in display
// order, only while at least one flip is pending (that
// buffer is submitted and queued, not still rendering and
// not on scanout). -1 when no such target exists.
static inline int32_t pne_gpu_display_queued_target(
    int32_t start, int32_t buffer_num, int32_t current_buffer,
    int32_t num_pending) {
  if (start < 0 || buffer_num < 2 || num_pending < 1 ||
      current_buffer < start ||
      current_buffer >= start + buffer_num)
    return -1;
  return (current_buffer - start + 1) % buffer_num;
}

#ifdef __cplusplus
}
#endif
