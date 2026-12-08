// Host test for the PRX bridge seam: default state must be
// observe-only, and neural planning requires every gate plus
// toggle ON plus a >1x multiplier plus calibration.
#include <cassert>
#include <cstdint>
#include <cstdio>

#include "nr_runtime_bridge.h"

namespace {
constexpr std::uint64_t kTitle = 0x600dULL;
constexpr std::uint64_t kFreq = 1000000;

int flip(std::uint64_t counter) {
  return pne_nr_runtime_on_flip(counter, kFreq, 0, 1, 1, kTitle);
}

void all_gates() {
  pne_nr_runtime_set_preflight(1, 1, 1, 1, 1, 19, 1, 1);
}
}  // namespace

int main() {
  pne_nr_runtime_reset();
  // Empty evidence: blockers present, plain flip, toggle blocked.
  assert(pne_nr_runtime_blockers() != 0);
  assert(flip(kFreq) == 0);
  std::uint32_t flags = pne_nr_runtime_combo_sample(1, 1000000);
  assert((flags & 1u) == 0);   // not enabled
  assert((flags & 8u) != 0);   // plain flip
  pne_nr_runtime_combo_sample(0, 1200000);

  // Multiplier validation + per-title save.
  assert(pne_nr_runtime_multiplier(kTitle) == 1);
  assert(pne_nr_runtime_set_multiplier(kTitle, 0) == 0);
  assert(pne_nr_runtime_set_multiplier(kTitle, 11) == 0);
  assert(pne_nr_runtime_set_multiplier(kTitle, 4) == 1);
  assert(pne_nr_runtime_multiplier(kTitle) == 4);
  assert(pne_nr_runtime_multiplier(0xbeefULL) == 1);

  // FPS bubble: hidden until enabled, then pinned model values.
  PneNrFpsOverlay overlay = pne_nr_runtime_fps_overlay(kTitle, 16667);
  assert(overlay.visible == 0);
  assert(pne_nr_runtime_set_fps_counter(kTitle, 1) == 1);
  overlay = pne_nr_runtime_fps_overlay(kTitle, 16667);
  assert(overlay.visible == 1);
  assert(overlay.margin_permille == 16);
  assert(overlay.diameter_permille == 72);
  assert(overlay.fps_x10 > 0);

  // All gates green but toggle OFF and uncalibrated: still plain.
  all_gates();
  assert(pne_nr_runtime_blockers() == 0);
  assert(flip(2 * kFreq) == 0);
  flags = pne_nr_runtime_combo_sample(1, 2000000);
  assert((flags & 1u) != 0);   // enabled
  assert((flags & 2u) != 0);   // changed
  pne_nr_runtime_combo_sample(0, 2200000);
  assert(flip(3 * kFreq) == 0);  // uncalibrated cost = plain

  // Calibrated: neural planning allowed.
  pne_nr_runtime_set_calibration(10, 100000);
  assert(flip(4 * kFreq) == 1);

  // Losing a gate forces OFF + plain flip at once.
  pne_nr_runtime_set_preflight(1, 1, 1, 1, 0, 19, 1, 1);
  assert(pne_nr_runtime_blockers() != 0);
  assert(flip(5 * kFreq) == 0);
  all_gates();
  assert(flip(6 * kFreq) == 0);  // toggle did not latch back ON

  // Invalid flip metadata fails closed.
  assert(pne_nr_runtime_on_flip(0, kFreq, 0, 1, 1, kTitle) == 0);
  assert(pne_nr_runtime_on_flip(kFreq, 0, 0, 1, 1, kTitle) == 0);

  std::printf("nr_runtime_bridge ok\n");
  return 0;
}
