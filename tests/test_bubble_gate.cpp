#include <cassert>
#include <cstring>
#include "bubble_gate.h"

int main() {
  PneBubbleScanoutEvidence e{0, 0, 0};
  for (uint32_t i = 0; i < 29; ++i)
    assert(pne_bubble_scanout_add(&e, 7, (int32_t)(i % 3), 0,
                                  (int32_t)(i % 3), 3, 3, 1000));
  assert(!pne_bubble_scanout_proven(&e, 7));
  assert(pne_bubble_scanout_add(&e, 7, 2, 0, 2, 3, 3, 1000));
  assert(pne_bubble_scanout_proven(&e, 7));
  assert(!pne_bubble_scanout_proven(&e, 8));
  // One mismatch resets the whole streak.
  assert(!pne_bubble_scanout_add(&e, 7, 0, 0, 1, 3, 3, 1000));
  assert(e.consecutive == 0 && !pne_bubble_scanout_proven(&e, 7));
  // Constant index never proves; stale/pending fail closed.
  for (uint32_t i = 0; i < 30; ++i)
    assert(pne_bubble_scanout_add(&e, 7, 1, 0, 1, 0, 3, 1000));
  assert(!pne_bubble_scanout_proven(&e, 7));
  assert(!pne_bubble_scanout_add(&e, 7, 1, 0, 1, 4, 3, 1000));
  assert(!pne_bubble_scanout_add(&e, 7, 1, 0, 1, 0, 3,
                                 PNE_BUBBLE_EVENT_MAX_AGE_US + 1));

  // Event/current evidence: pending pre-registration flips
  // need no FIFO alignment; rotating current proves, a
  // constant current and out-of-range current do not.
  pne_bubble_scanout_reset(&e);
  for (uint32_t i = 0; i < 30; ++i)
    assert(pne_bubble_scanout_add_current(
        &e, 9, 0, (int32_t)(i % 3), 3, 0, 3));
  assert(pne_bubble_scanout_proven(&e, 9));
  assert(!pne_bubble_scanout_add_current(&e, 9, 0, 3, 0, 0, 3));
  assert(e.consecutive == 0);
  for (uint32_t i = 0; i < 30; ++i)
    assert(pne_bubble_scanout_add_current(&e, 9, 0, 1, 0, 0, 3));
  assert(!pne_bubble_scanout_proven(&e, 9));
  assert(!pne_bubble_scanout_add_current(&e, 9, -1, 1, 0, 0, 3));

  assert(pne_bubble_layout_qualified(0x88000000u, 0, 3840, 2160, 3840));
  assert(!pne_bubble_layout_qualified(0x88000000u, 0, 3840, 2160, 3904));
  assert(!pne_bubble_layout_qualified(0x12345678u, 1, 1920, 1080, 1920));

  PneBubbleGateInput in{1, 1, 1, 1, 1};
  assert(pne_bubble_gate_ready(&in));
  assert(std::strcmp(pne_bubble_gate_blocker(&in), "ready") == 0);
  in.gpu_fence_proven = 0;
  assert(!pne_bubble_gate_ready(&in));
  assert(std::strcmp(pne_bubble_gate_blocker(&in),
                     "gpu_order_unproven") == 0);
  in = {0, 0, 0, 0, 0};
  assert(std::strcmp(pne_bubble_gate_blocker(&in),
                     "registration_missing") == 0);
  // Pending-buffer draw targets: queued buffers behind
  // scanout in display order, never current, bounded by
  // num_pending; pending==0 / bad input -> no target.
  {
    int32_t out[8];
    assert(pne_bubble_pending_targets(0, 3, 2, 2, out, 8) == 2);
    assert(out[0] == 0 && out[1] == 1);
    assert(pne_bubble_pending_targets(0, 3, 0, 3, out, 8) == 2);
    assert(out[0] == 1 && out[1] == 2);
    assert(pne_bubble_pending_targets(0, 3, 1, 1, out, 8) == 1);
    assert(out[0] == 2);
    assert(pne_bubble_pending_targets(0, 3, 1, 0, out, 8) == 0);
    assert(pne_bubble_pending_targets(0, 3, 3, 2, out, 8) == 0);
    assert(pne_bubble_pending_targets(0, 1, 0, 1, out, 8) == 0);
    assert(pne_bubble_pending_targets(5, 3, 6, 2, out, 8) == 2);
    assert(out[0] == 2 && out[1] == 0);
    assert(pne_bubble_pending_targets(0, 3, 0, 2, out, 1) == 1);
    assert(pne_bubble_pending_targets(0, 3, 0, -1, out, 8) == 0);
    assert(pne_bubble_pending_targets(0, 3, 0, 2, nullptr, 8) == 0);
  }
  return 0;
}
