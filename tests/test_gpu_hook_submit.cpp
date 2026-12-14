#include "gpu_hook_submit.h"
#include <cassert>
#include <cstdint>
#include <cstring>

// Hook-context GPU self-test state machine: the decision
// and transition logic main.c drives with atomics (CAS
// armed->claimed in the hook, everything else on the
// input thread). Device context: allowed==0 on the input
// thread, allowed==1 in the submit hook (82acdd0).

int main() {
  uint32_t next = 999;

  // Fence arms from idle, and re-arms only after its own
  // expiry -- never after an enhance expiry, never while
  // claimed/submitted/terminal.
  assert(pne_gpu_hook_arm_fence(PNE_GPU_HOOK_IDLE, 0, &next));
  assert(next == PNE_GPU_HOOK_FENCE_ARMED);
  assert(pne_gpu_hook_arm_fence(PNE_GPU_HOOK_EXPIRED, 1, &next));
  assert(!pne_gpu_hook_arm_fence(PNE_GPU_HOOK_EXPIRED, 0, &next));
  assert(!pne_gpu_hook_arm_fence(PNE_GPU_HOOK_FENCE_ARMED, 1, &next));
  assert(!pne_gpu_hook_arm_fence(PNE_GPU_HOOK_FENCE_CLAIMED, 1, &next));
  assert(!pne_gpu_hook_arm_fence(PNE_GPU_HOOK_DONE, 1, &next));
  assert(!pne_gpu_hook_arm_fence(PNE_GPU_HOOK_FAILED, 1, &next));
  assert(!pne_gpu_hook_arm_fence(PNE_GPU_HOOK_IDLE, 0, nullptr));

  // 0.26: enhance needs explicit opt-in (default off) in
  // addition to the proven fence; fence alone never arms it.
  assert(!pne_gpu_hook_may_arm_enhance(0, 1));
  assert(!pne_gpu_hook_may_arm_enhance(1, 0));
  assert(!pne_gpu_hook_may_arm_enhance(0, 0));
  assert(pne_gpu_hook_may_arm_enhance(1, 1));

  // Enhance arms only behind a proven fence label, from
  // fence-submitted or its own expiry.
  assert(pne_gpu_hook_arm_enhance(PNE_GPU_HOOK_FENCE_SUBMITTED,
                                  1, 0, &next));
  assert(next == PNE_GPU_HOOK_ENHANCE_ARMED);
  assert(!pne_gpu_hook_arm_enhance(PNE_GPU_HOOK_FENCE_SUBMITTED,
                                   0, 0, &next));
  assert(pne_gpu_hook_arm_enhance(PNE_GPU_HOOK_EXPIRED, 1, 1, &next));
  assert(!pne_gpu_hook_arm_enhance(PNE_GPU_HOOK_EXPIRED, 1, 0, &next));
  assert(!pne_gpu_hook_arm_enhance(PNE_GPU_HOOK_IDLE, 1, 0, &next));
  assert(!pne_gpu_hook_arm_enhance(PNE_GPU_HOOK_FENCE_ARMED,
                                   1, 0, &next));

  // Decide: submit only armed + enabled + flip ok +
  // allowed==1. Every other allowed value (0, negative,
  // >1) is not a submit.
  const uint32_t armed = PNE_GPU_HOOK_FENCE_ARMED;
  assert(pne_gpu_hook_decide(armed, 1, 0, 1, 1, 600) ==
         PNE_GPU_HOOK_SUBMIT);
  assert(pne_gpu_hook_decide(PNE_GPU_HOOK_ENHANCE_ARMED,
                             1, 0, 1, 1, 600) ==
         PNE_GPU_HOOK_SUBMIT);
  assert(pne_gpu_hook_decide(armed, 1, 0, 0, 1, 600) ==
         PNE_GPU_HOOK_NONE);
  assert(pne_gpu_hook_decide(armed, 1, 0, -1, 1, 600) ==
         PNE_GPU_HOOK_NONE);
  assert(pne_gpu_hook_decide(armed, 1, 0, 2, 1, 600) ==
         PNE_GPU_HOOK_NONE);
  // Failed game flip or opt-in off never submits.
  assert(pne_gpu_hook_decide(armed, 1, -1, 1, 1, 600) ==
         PNE_GPU_HOOK_NONE);
  assert(pne_gpu_hook_decide(armed, 0, 0, 1, 1, 600) ==
         PNE_GPU_HOOK_NONE);
  // Not armed: never submit, never expire.
  assert(pne_gpu_hook_decide(PNE_GPU_HOOK_IDLE, 1, 0, 1, 9999, 600) ==
         PNE_GPU_HOOK_NONE);
  assert(pne_gpu_hook_decide(PNE_GPU_HOOK_FENCE_CLAIMED,
                             1, 0, 1, 9999, 600) ==
         PNE_GPU_HOOK_NONE);
  assert(pne_gpu_hook_decide(PNE_GPU_HOOK_FENCE_SUBMITTED,
                             1, 0, 1, 9999, 600) ==
         PNE_GPU_HOOK_NONE);
  // Expiry at the window boundary; submit wins the
  // boundary flip when allowed==1.
  assert(pne_gpu_hook_decide(armed, 1, 0, 0, 599, 600) ==
         PNE_GPU_HOOK_NONE);
  assert(pne_gpu_hook_decide(armed, 1, 0, 0, 600, 600) ==
         PNE_GPU_HOOK_EXPIRE);
  assert(pne_gpu_hook_decide(armed, 1, 0, 1, 600, 600) ==
         PNE_GPU_HOOK_SUBMIT);
  assert(pne_gpu_hook_decide(armed, 0, 0, 1, 600, 600) ==
         PNE_GPU_HOOK_EXPIRE);
  assert(pne_gpu_hook_decide(armed, 1, -1, 1, 600, 600) ==
         PNE_GPU_HOOK_EXPIRE);
  // max_flips=0 disables flip expiry (wall clock only).
  assert(pne_gpu_hook_decide(armed, 1, 0, 0, 100000, 0) ==
         PNE_GPU_HOOK_NONE);

  // Claim: only armed states claim, exactly the
  // single-flight transition the hook CASes.
  assert(pne_gpu_hook_claim(PNE_GPU_HOOK_FENCE_ARMED, &next));
  assert(next == PNE_GPU_HOOK_FENCE_CLAIMED);
  assert(pne_gpu_hook_claim(PNE_GPU_HOOK_ENHANCE_ARMED, &next));
  assert(next == PNE_GPU_HOOK_ENHANCE_CLAIMED);
  assert(!pne_gpu_hook_claim(PNE_GPU_HOOK_FENCE_CLAIMED, &next));
  assert(!pne_gpu_hook_claim(PNE_GPU_HOOK_IDLE, &next));

  // Submit outcome: success advances, any error is
  // terminal (DCB may have reached the GPU; no retry).
  assert(pne_gpu_hook_on_submit(PNE_GPU_HOOK_FENCE_CLAIMED, 0, &next));
  assert(next == PNE_GPU_HOOK_FENCE_SUBMITTED);
  assert(pne_gpu_hook_on_submit(PNE_GPU_HOOK_FENCE_CLAIMED, -5, &next));
  assert(next == PNE_GPU_HOOK_FAILED);
  assert(pne_gpu_hook_on_submit(PNE_GPU_HOOK_ENHANCE_CLAIMED, 0, &next));
  assert(next == PNE_GPU_HOOK_ENHANCE_SUBMITTED);
  assert(pne_gpu_hook_on_submit(PNE_GPU_HOOK_ENHANCE_CLAIMED, 1, &next));
  assert(next == PNE_GPU_HOOK_FAILED);
  assert(!pne_gpu_hook_on_submit(PNE_GPU_HOOK_FENCE_ARMED, 0, &next));

  // Expiry only from armed (never after a submit).
  assert(pne_gpu_hook_on_expire(PNE_GPU_HOOK_FENCE_ARMED, &next));
  assert(next == PNE_GPU_HOOK_EXPIRED);
  assert(pne_gpu_hook_on_expire(PNE_GPU_HOOK_ENHANCE_ARMED, &next));
  assert(!pne_gpu_hook_on_expire(PNE_GPU_HOOK_FENCE_SUBMITTED, &next));
  assert(!pne_gpu_hook_on_expire(PNE_GPU_HOOK_FENCE_CLAIMED, &next));

  // Completion: verified enhance -> done, anything else
  // submitted-and-unverified -> failed; fence success is
  // not a completion (enhance still owes its stage).
  assert(pne_gpu_hook_complete(PNE_GPU_HOOK_ENHANCE_SUBMITTED,
                               1, &next));
  assert(next == PNE_GPU_HOOK_DONE);
  assert(pne_gpu_hook_complete(PNE_GPU_HOOK_ENHANCE_SUBMITTED,
                               0, &next));
  assert(next == PNE_GPU_HOOK_FAILED);
  assert(pne_gpu_hook_complete(PNE_GPU_HOOK_FENCE_SUBMITTED,
                               0, &next));
  assert(next == PNE_GPU_HOOK_FAILED);
  assert(!pne_gpu_hook_complete(PNE_GPU_HOOK_FENCE_SUBMITTED,
                                1, &next));
  assert(!pne_gpu_hook_complete(PNE_GPU_HOOK_IDLE, 1, &next));

  // Full happy path, fence -> enhance -> done.
  uint32_t state = PNE_GPU_HOOK_IDLE;
  assert(pne_gpu_hook_arm_fence(state, 0, &state));
  assert(pne_gpu_hook_decide(state, 1, 0, 1, 3,
                             PNE_GPU_HOOK_MAX_FLIPS) ==
         PNE_GPU_HOOK_SUBMIT);
  assert(pne_gpu_hook_claim(state, &state));
  assert(pne_gpu_hook_on_submit(state, 0, &state));
  assert(state == PNE_GPU_HOOK_FENCE_SUBMITTED);
  assert(pne_gpu_hook_arm_enhance(state, 1, 0, &state));
  assert(pne_gpu_hook_claim(state, &state));
  assert(pne_gpu_hook_on_submit(state, 0, &state));
  assert(pne_gpu_hook_complete(state, 1, &state));
  assert(state == PNE_GPU_HOOK_DONE);
  assert(pne_gpu_hook_is_terminal(state));

  // Names for klog, including unknown fail-closed.
  assert(std::strcmp(pne_gpu_hook_state_name(PNE_GPU_HOOK_IDLE),
                     "idle") == 0);
  assert(std::strcmp(
             pne_gpu_hook_state_name(PNE_GPU_HOOK_ENHANCE_SUBMITTED),
             "enhance_submitted") == 0);
  assert(std::strcmp(pne_gpu_hook_state_name(999), "unknown") == 0);
  return 0;
}
