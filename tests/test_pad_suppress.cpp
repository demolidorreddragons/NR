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

  // Prologue classifier (0.22 stub crash): the FF 25 import
  // thunk libScePad exports must classify unsafe so install
  // fails closed instead of detouring it.
  const std::uint8_t thunk[16] = {0xff, 0x25, 0x34, 0x12,
                                  0x00, 0x00, 0xcc, 0xcc};
  assert(pne_pad_prologue_classify(thunk, 16) ==
         PNE_PAD_PROLOGUE_THUNK_FF25);
  std::int32_t disp = 0;
  assert(pne_pad_thunk_rip_disp(thunk, 16, &disp));
  assert(disp == 0x1234);
  const std::uint8_t thunk_neg[16] = {0xff, 0x25, 0x00, 0xff,
                                      0xff, 0xff, 0xcc, 0xcc};
  assert(pne_pad_thunk_rip_disp(thunk_neg, 16, &disp));
  assert(disp == -256);
  // Relative branches and RIP-relative first instructions
  // are likewise never detour candidates.
  const std::uint8_t rel_jmp[16] = {0xe9, 0x00, 0x10, 0x00, 0x00};
  assert(pne_pad_prologue_classify(rel_jmp, 16) ==
         PNE_PAD_PROLOGUE_REL_BRANCH);
  const std::uint8_t rip_mov[16] = {0x48, 0x8b, 0x05, 0x00,
                                    0x10, 0x00, 0x00};
  assert(pne_pad_prologue_classify(rip_mov, 16) ==
         PNE_PAD_PROLOGUE_RIP_RELATIVE);
  // Plain prologues (display/submit detour shape) classify
  // as candidates -- still not proof of safety on device.
  const std::uint8_t plain[16] = {0x55, 0x48, 0x89, 0xe5,
                                  0x41, 0x57, 0x53};
  assert(pne_pad_prologue_classify(plain, 16) ==
         PNE_PAD_PROLOGUE_CANDIDATE);
  const std::uint8_t sub_rsp[16] = {0x48, 0x83, 0xec, 0x28};
  assert(pne_pad_prologue_classify(sub_rsp, 16) ==
         PNE_PAD_PROLOGUE_CANDIDATE);
  // Short/unknown input never classifies as a candidate and
  // never yields a thunk displacement.
  assert(pne_pad_prologue_classify(plain, 3) ==
         PNE_PAD_PROLOGUE_UNKNOWN);
  assert(pne_pad_prologue_classify(nullptr, 16) ==
         PNE_PAD_PROLOGUE_UNKNOWN);
  assert(!pne_pad_thunk_rip_disp(plain, 16, &disp));
  assert(!pne_pad_thunk_rip_disp(thunk, 4, &disp));
  return 0;
}
