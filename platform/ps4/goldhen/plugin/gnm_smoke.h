#pragma once
#include <stdint.h>
#include <string.h>
#ifdef __cplusplus
extern "C" {
#endif

// GNM smoke (item 3): opt-in verdict over the REAL probe
// sequence main.c already runs -- garlic arena alloc/map +
// CPU read/write (gpu_hook_ensure_arena), fence DCB built by
// gnm_gpu_probe (build_gpu_probe_fence_dcb via the bridge),
// post-flip hook submit, EOP label poll, then the enhance
// self-test dispatch (SetCsShader + DispatchDirect + EOP
// fence in one DCB) with CPU readback verify (mismatches).
// This header adds no new GPU work: it only names the
// opt-in and judges the reported steps fail-closed. The
// smoke opt-in authorizes the dispatch/readback stage; it
// never authorizes display-buffer dispatch (that stays
// behind the separate gpu_display opt-in).
#define PNE_GNM_SMOKE_OPT_IN_TOKEN "PNE_GNM_SMOKE_V1"
#define PNE_GNM_SMOKE_OPT_IN_PATH \
  "/data/GoldHEN/ps4_neural_engine_gnm_smoke.txt"

// Exact token only, optional single trailing newline.
static inline int pne_gnm_smoke_opt_in_parse(const char* text,
                                             uint32_t length) {
  if (!text) return 0;
  const uint32_t token_len =
      (uint32_t)(sizeof(PNE_GNM_SMOKE_OPT_IN_TOKEN) - 1);
  if (length == token_len + 1 && text[token_len] == '\n')
    length = token_len;
  if (length != token_len) return 0;
  return memcmp(text, PNE_GNM_SMOKE_OPT_IN_TOKEN, token_len) == 0;
}

typedef struct PneGnmSmokeSteps {
  int opt_in;              // exact-token file present
  int32_t alloc_result;    // arena allocate (0 = ok)
  int32_t map_result;      // arena map (0 = ok)
  int cpu_rw_ok;           // arena pattern readback
  int32_t submit_result;   // dispatch DCB submit (0 = ok)
  int fence_label_seen;    // EOP label written by GPU
  uint32_t pixels;         // readback surface size
  uint32_t mismatches;     // readback mismatches (0 = exact)
} PneGnmSmokeSteps;

// "none" only when every step is proven in this load; any
// missing/failed step names its blocker (fail-closed).
static inline const char* pne_gnm_smoke_blocker(
    const PneGnmSmokeSteps* s) {
  if (!s) return "gnm_smoke_input_missing";
  if (!s->opt_in) return "gnm_smoke_opt_in_absent";
  if (s->alloc_result != 0) return "gnm_smoke_alloc_failed";
  if (s->map_result != 0) return "gnm_smoke_map_failed";
  if (!s->cpu_rw_ok) return "gnm_smoke_cpu_rw_unproven";
  if (s->submit_result != 0) return "gnm_smoke_dispatch_submit_failed";
  if (!s->fence_label_seen) return "gnm_smoke_fence_label_timeout";
  if (!s->pixels) return "gnm_smoke_readback_empty";
  if (s->mismatches != 0) return "gnm_smoke_readback_mismatch";
  return "none";
}
static inline int pne_gnm_smoke_qualified(
    const PneGnmSmokeSteps* s) {
  return pne_gnm_smoke_blocker(s)[0] == 'n';
}
#ifdef __cplusplus
}
#endif
