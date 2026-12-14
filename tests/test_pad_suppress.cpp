// Host contract for the pad-suppression state machine behind
// the in-game menu (pad_suppress.h): while the menu is open
// the title must see no input, closing must not leak the
// closing button as a fresh press, and the Up+Cross combo
// must never reach the title's own bindings.
#include <cassert>
#include <cstdint>

#include "pad_suppress.h"

namespace {
// OpenOrbis orbis/_types/pad.h button bits (same constants
// main.c reads via ORBIS_PAD_BUTTON_*).
constexpr std::uint32_t kUp = 0x10;
constexpr std::uint32_t kDown = 0x40;
constexpr std::uint32_t kCross = 0x4000;
constexpr std::uint32_t kCircle = 0x2000;
constexpr std::uint32_t kL1 = 0x400;
constexpr std::uint32_t kCombo = kUp | kCross;
}  // namespace

int main() {
  PnePadSuppressState state{false};

  // Menu closed: plain input passes through untouched.
  auto r = pne_pad_suppress_sample(&state, false, kCombo, kDown, false);
  assert(r.buttons == kDown && !r.neutralize_analog);
  r = pne_pad_suppress_sample(&state, false, kCombo, kUp, false);
  assert(r.buttons == kUp);
  r = pne_pad_suppress_sample(&state, false, kCombo, kCross, false);
  assert(r.buttons == kCross);

  // The combo itself is stripped; buttons held alongside it
  // still reach the game.
  r = pne_pad_suppress_sample(&state, false, kCombo, kCombo, false);
  assert(r.buttons == 0 && !r.neutralize_analog);
  r = pne_pad_suppress_sample(&state, false, kCombo, kCombo | kL1, false);
  assert(r.buttons == kL1);

  // Menu open: everything suppressed, analogs neutralized,
  // including the combo still held from opening.
  r = pne_pad_suppress_sample(&state, true, kCombo, kCombo, false);
  assert(r.buttons == 0 && r.neutralize_analog);
  r = pne_pad_suppress_sample(&state, true, kCombo, kDown, true);
  assert(r.buttons == 0 && r.neutralize_analog);
  assert(state.suppress_until_neutral);

  // Closing with Circle still held: no fresh-press leak.
  r = pne_pad_suppress_sample(&state, false, kCombo, kCircle, false);
  assert(r.buttons == 0 && r.neutralize_analog);
  // A deflected stick alone also keeps the latch (the stick
  // must not jump live the frame the menu closes).
  r = pne_pad_suppress_sample(&state, false, kCombo, 0, true);
  assert(r.buttons == 0 && r.neutralize_analog);
  // First fully neutral sample clears the latch...
  r = pne_pad_suppress_sample(&state, false, kCombo, 0, false);
  assert(r.buttons == 0 && !state.suppress_until_neutral);
  // ...and input flows again, combo stripping included.
  r = pne_pad_suppress_sample(&state, false, kCombo, kDown, false);
  assert(r.buttons == kDown && !r.neutralize_analog);
  r = pne_pad_suppress_sample(&state, false, kCombo, kCombo, false);
  assert(r.buttons == 0);

  // Reopening re-arms the latch even after a clean release.
  r = pne_pad_suppress_sample(&state, true, kCombo, 0, false);
  assert(r.buttons == 0 && state.suppress_until_neutral);
  r = pne_pad_suppress_sample(&state, false, kCombo, kCross, false);
  assert(r.buttons == 0);
  r = pne_pad_suppress_sample(&state, false, kCombo, 0, false);
  assert(!state.suppress_until_neutral);
  return 0;
}
