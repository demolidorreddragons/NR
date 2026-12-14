#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

// Hook-context GPU self-test submit state machine: pure
// transition/decision logic shared by plugin main.c (C) and
// the host test.
//
// Why this exists (device evidence): sceGnmAreSubmitsAllowed
// answered 0 on every input-thread sample (50-sample polls,
// bounded retries) while the same query inside the title's
// submit hook answered 1 (hook_allowed=2/2, build 82acdd0).
// Submit/fence were proven once from the input thread, but
// not reliably; the enhance shader dispatch has never run.
// The answer is contextual, so the submit must happen in
// the context that sees allowed==1: the flip hook, after
// HOOK_CONTINUE returned (the game's own flip is already
// submitted; nothing here delays or alters it).
//
// Safety contract, enforced by construction in main.c and
// by the transitions below:
// - Everything expensive is pre-staged on the input thread
//   before arming: arena alloc/map, DCB build (driver
//   SetCsShader/DispatchDirect encoding), surface fill,
//   label zero. The hook only reads atomics, queries
//   AreSubmitsAllowed, and on a positive answer issues the
//   sceGnmSubmitCommandBuffers for our own arena DCB.
//   sceGnmSubmitDone is never called from the hook (0.26:
//   sync on the game thread froze Up+X); the fence label
//   is the completion proof. No allocation, no mutex, no
//   bridge call, no klog, no label polling in the hook, so
//   the flip path cannot stall on this probe.
// - Single-flight: the hook must CAS armed -> claimed
//   before submitting; a second hook entry (reentrancy or
//   another submit thread) sees claimed/submitted and does
//   nothing. Exactly one DCB per arm can reach the GPU.
// - Fail-closed: submit only after a successful game flip,
//   only while the toggle/recording opt-in is on, only on
//   allowed==1 rechecked in the hook, and only inside a
//   bounded flip window. A submit error is terminal for
//   the load (the DCB may have reached the GPU; never
//   retry it). Expiry without a submit may re-arm a
//   bounded number of times (nothing was submitted).
// - Two stages, in order: fence-only DCB first (Up+X arms
//   fence only); the enhance dispatch arms only after the
//   input thread saw the fence label AND the explicit
//   exact-token opt-in is present (default off, 0.26).
//   Label polling and surface verification stay on the
//   input thread.
// - The DCB writes only our own arena (label + 64x64
//   self-test surface). No title/display buffer is read or
//   written; no ABI beyond the already-imported GNM calls
//   is assumed. Hook reentrancy/ordering/queue-full remain
//   unproven in general (gnm_submit_gate.h): this probe is
//   the bounded device experiment that evidences them for
//   one post-flip submit, not a production dispatch path.

enum PneGpuHookState {
  PNE_GPU_HOOK_IDLE = 0,
  PNE_GPU_HOOK_FENCE_ARMED,
  PNE_GPU_HOOK_FENCE_CLAIMED,
  PNE_GPU_HOOK_FENCE_SUBMITTED,
  PNE_GPU_HOOK_ENHANCE_ARMED,
  PNE_GPU_HOOK_ENHANCE_CLAIMED,
  PNE_GPU_HOOK_ENHANCE_SUBMITTED,
  PNE_GPU_HOOK_DONE,
  PNE_GPU_HOOK_FAILED,
  PNE_GPU_HOOK_EXPIRED
};

enum PneGpuHookAction {
  PNE_GPU_HOOK_NONE = 0,
  PNE_GPU_HOOK_SUBMIT,
  PNE_GPU_HOOK_EXPIRE
};

// Bounded flip window per arm (~10 s at 60 fps): long
// enough to catch allowed==1 in title context, short
// enough that a stale arm cannot submit much later in a
// different scene. The input thread also expires by wall
// clock when flips stop (menu/pause).
#define PNE_GPU_HOOK_MAX_FLIPS 600u
// Bounded re-arms after expiry (nothing submitted). A
// submit error never re-arms.
#define PNE_GPU_HOOK_MAX_ARMS 3u

static inline int pne_gpu_hook_is_armed(uint32_t state) {
  return state == PNE_GPU_HOOK_FENCE_ARMED ||
         state == PNE_GPU_HOOK_ENHANCE_ARMED;
}

static inline int pne_gpu_hook_is_claimed(uint32_t state) {
  return state == PNE_GPU_HOOK_FENCE_CLAIMED ||
         state == PNE_GPU_HOOK_ENHANCE_CLAIMED;
}

static inline int pne_gpu_hook_is_terminal(uint32_t state) {
  return state == PNE_GPU_HOOK_DONE ||
         state == PNE_GPU_HOOK_FAILED;
}

// Arm transitions (input thread). Fence arms from idle or
// from an expired arm; enhance arms only from a submitted
// fence whose label the input thread verified
// (fence_proven). Anything else is rejected unchanged.
// expired_was_fence disambiguates EXPIRED (the caller
// tracks which stage expired): a fence re-arms only after
// its own expiry, never after an enhance expiry.
static inline int pne_gpu_hook_arm_fence(uint32_t state,
                                         int expired_was_fence,
                                         uint32_t* next) {
  if (!next) return 0;
  if (state != PNE_GPU_HOOK_IDLE &&
      !(state == PNE_GPU_HOOK_EXPIRED && expired_was_fence))
    return 0;
  *next = PNE_GPU_HOOK_FENCE_ARMED;
  return 1;
}

// Enhance may arm only behind fence proof + explicit
// opt-in token (default off). Display dispatch shares the
// same opt-in (gpu_display_enhance.h).
static inline int pne_gpu_hook_may_arm_enhance(
    int opt_in, int fence_proven) {
  return opt_in && fence_proven;
}

static inline int pne_gpu_hook_arm_enhance(
    uint32_t state, int fence_proven, int expired_was_enhance,
    uint32_t* next) {
  if (!next || !fence_proven) return 0;
  if (state != PNE_GPU_HOOK_FENCE_SUBMITTED &&
      !(state == PNE_GPU_HOOK_EXPIRED && expired_was_enhance))
    return 0;
  *next = PNE_GPU_HOOK_ENHANCE_ARMED;
  return 1;
}

// Per-flip decision (hook, after HOOK_CONTINUE). Submit
// wins over expiry on the boundary flip when allowed==1;
// a failed game flip or opt-in off never submits but
// still counts toward expiry so the arm cannot linger.
static inline uint32_t pne_gpu_hook_decide(uint32_t state,
                                           int enabled,
                                           int32_t flip_result,
                                           int32_t allowed,
                                           uint32_t flips_waited,
                                           uint32_t max_flips) {
  if (!pne_gpu_hook_is_armed(state)) return PNE_GPU_HOOK_NONE;
  if (enabled && flip_result == 0 && allowed == 1)
    return PNE_GPU_HOOK_SUBMIT;
  if (max_flips != 0 && flips_waited >= max_flips)
    return PNE_GPU_HOOK_EXPIRE;
  return PNE_GPU_HOOK_NONE;
}

// Claim transition: the hook CASes armed -> claimed; only
// the CAS winner may submit. Returns 0 for any other state.
static inline int pne_gpu_hook_claim(uint32_t state,
                                     uint32_t* next) {
  if (!next) return 0;
  if (state == PNE_GPU_HOOK_FENCE_ARMED)
    *next = PNE_GPU_HOOK_FENCE_CLAIMED;
  else if (state == PNE_GPU_HOOK_ENHANCE_ARMED)
    *next = PNE_GPU_HOOK_ENHANCE_CLAIMED;
  else
    return 0;
  return 1;
}

// Submit outcome (hook, right after the submit). A
// nonzero submit result is terminal: the DCB may have
// reached the GPU, so it is never resubmitted. No
// SubmitDone is issued; the label the input thread polls
// is the verdict.
static inline int pne_gpu_hook_on_submit(uint32_t state,
                                         int32_t submit_result,
                                         uint32_t* next) {
  if (!next) return 0;
  if (state == PNE_GPU_HOOK_FENCE_CLAIMED)
    *next = submit_result == 0 ? PNE_GPU_HOOK_FENCE_SUBMITTED
                               : PNE_GPU_HOOK_FAILED;
  else if (state == PNE_GPU_HOOK_ENHANCE_CLAIMED)
    *next = submit_result == 0 ? PNE_GPU_HOOK_ENHANCE_SUBMITTED
                               : PNE_GPU_HOOK_FAILED;
  else
    return 0;
  return 1;
}

// Expiry (hook flip window or input wall clock): only an
// armed, never-submitted stage may expire.
static inline int pne_gpu_hook_on_expire(uint32_t state,
                                         uint32_t* next) {
  if (!next || !pne_gpu_hook_is_armed(state)) return 0;
  *next = PNE_GPU_HOOK_EXPIRED;
  return 1;
}

// Completion (input thread, after label + surface verify
// for enhance; label timeout passes verified=0). Only a
// submitted enhance stage completes; a submitted fence
// that times out fails the load's probe.
static inline int pne_gpu_hook_complete(uint32_t state,
                                        int verified,
                                        uint32_t* next) {
  if (!next) return 0;
  if (state == PNE_GPU_HOOK_ENHANCE_SUBMITTED)
    *next = verified ? PNE_GPU_HOOK_DONE : PNE_GPU_HOOK_FAILED;
  else if (state == PNE_GPU_HOOK_FENCE_SUBMITTED && !verified)
    *next = PNE_GPU_HOOK_FAILED;
  else
    return 0;
  return 1;
}

static inline const char* pne_gpu_hook_state_name(
    uint32_t state) {
  switch (state) {
    case PNE_GPU_HOOK_IDLE: return "idle";
    case PNE_GPU_HOOK_FENCE_ARMED: return "fence_armed";
    case PNE_GPU_HOOK_FENCE_CLAIMED: return "fence_claimed";
    case PNE_GPU_HOOK_FENCE_SUBMITTED: return "fence_submitted";
    case PNE_GPU_HOOK_ENHANCE_ARMED: return "enhance_armed";
    case PNE_GPU_HOOK_ENHANCE_CLAIMED: return "enhance_claimed";
    case PNE_GPU_HOOK_ENHANCE_SUBMITTED:
      return "enhance_submitted";
    case PNE_GPU_HOOK_DONE: return "done";
    case PNE_GPU_HOOK_FAILED: return "failed";
    case PNE_GPU_HOOK_EXPIRED: return "expired";
    default: return "unknown";
  }
}

#ifdef __cplusplus
}
#endif
