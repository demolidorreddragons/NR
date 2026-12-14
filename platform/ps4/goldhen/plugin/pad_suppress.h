// Pad-input suppression state machine for the in-game menu.
//
// The plugin's own input thread only *observes* the pad (its
// own scePadOpen handle); without a detour on the title's
// scePadRead/scePadReadState every button also reaches the
// game (device 2026-12-13, 0.21: D-pad/buttons acted on the
// game, menu navigation lost). The hook in main.c runs every
// sample the title reads through this pure decision:
//
// - Menu open: the title sees no buttons and neutral analogs.
//   The physical state still reaches the plugin's input
//   thread (own-thread reads bypass the hook), so navigation
//   keeps working while the game sees a clean release edge
//   for whatever was held when the menu opened.
// - Menu just closed: suppression latches until one fully
//   neutral sample (no buttons, sticks centred, triggers
//   released). Without the latch, the button that closed the
//   menu (Circle, or Cross on the CLOSE row) would appear to
//   the game as a fresh press the moment the menu closes.
// - Menu closed, no latch: samples pass through untouched,
//   except the Up+Cross combo itself is stripped so opening
//   the menu never also triggers the title's Up/Cross
//   bindings. Other buttons held alongside the combo still
//   reach the game.
//
// Pure and allocation-free: host-tested in
// tests/test_pad_suppress.cpp, called from the pad detours.
//
// DEVICE CRASH 2026-12-13 (0.22, klog run 49192250179):
// the detours installed (read=1 read_state=1) and the title
// SIGSEGV'd on its first pad read, rip inside/near the
// detour stub (BrF=StubPtr+2, wild BrT). The dlsym'd
// scePadRead/scePadReadState addresses were 16 bytes apart
// (0x8004c60b0/0x8004c60a0): they are import thunks
// (jmp qword ptr [rip+disp32], FF 25), not implementations.
// The GoldHEN detour copies the prologue into its stub
// without relocating the RIP-relative displacement, so
// HOOK_CONTINUE jumps through a pointer read from stub
// vicinity. Detouring a thunk is therefore never safe with
// this SDK; the classifier below names the unsafe patterns
// so install can fail closed (no detour, menu navigates by
// the plugin's own poll, title input unsuppressed as in
// 0.21) until a resolved-target detour is device-proven.
#ifndef PNE_PAD_SUPPRESS_H
#define PNE_PAD_SUPPRESS_H

#include <stdbool.h>
#include <stdint.h>

typedef struct PnePadSuppressState {
  bool suppress_until_neutral;
} PnePadSuppressState;

typedef struct PnePadSuppressResult {
  uint32_t buttons;        // buttons the title may see
  bool neutralize_analog;  // centre sticks, zero triggers
} PnePadSuppressResult;

static inline PnePadSuppressResult pne_pad_suppress_sample(
    PnePadSuppressState *state, bool menu_open,
    uint32_t combo_mask, uint32_t buttons, bool analog_active) {
  PnePadSuppressResult result;
  result.buttons = buttons;
  result.neutralize_analog = false;
  if (menu_open) {
    state->suppress_until_neutral = true;
    result.buttons = 0;
    result.neutralize_analog = true;
    return result;
  }
  if (state->suppress_until_neutral) {
    if (buttons == 0 && !analog_active)
      state->suppress_until_neutral = false;
    result.buttons = 0;
    result.neutralize_analog = true;
    return result;
  }
  if (combo_mask != 0 && (buttons & combo_mask) == combo_mask)
    result.buttons = buttons & ~combo_mask;
  return result;
}

// Prologue classification for a detour candidate. Only the
// known-unsafe patterns are named; CANDIDATE means "no
// unsafe pattern in the first instruction", never "proven
// safe to detour" -- that still needs device evidence.
typedef enum PnePadPrologue {
  PNE_PAD_PROLOGUE_UNKNOWN = 0,   // unrecognized / short
  PNE_PAD_PROLOGUE_THUNK_FF25,    // jmp [rip+disp32] thunk
  PNE_PAD_PROLOGUE_REL_BRANCH,    // E8/E9/EB rel branch
  PNE_PAD_PROLOGUE_RIP_RELATIVE,  // REX.W op with modrm rip-rel
  PNE_PAD_PROLOGUE_CANDIDATE,     // plain push/sub/mov prologue
} PnePadPrologue;

static inline PnePadPrologue pne_pad_prologue_classify(
    const uint8_t *bytes, uint32_t length) {
  if (!bytes || length < 6) return PNE_PAD_PROLOGUE_UNKNOWN;
  // FF 25 disp32: indirect jump through a RIP-relative slot.
  if (bytes[0] == 0xff && bytes[1] == 0x25)
    return PNE_PAD_PROLOGUE_THUNK_FF25;
  if (bytes[0] == 0xe8 || bytes[0] == 0xe9 || bytes[0] == 0xeb)
    return PNE_PAD_PROLOGUE_REL_BRANCH;
  // REX.W (48/4c) + opcode + modrm with mod=00 r/m=101 is
  // RIP-relative addressing (mov/lea/cmp/... [rip+disp32]):
  // copied verbatim into a stub it reads the wrong address.
  if ((bytes[0] == 0x48 || bytes[0] == 0x4c) &&
      (bytes[2] & 0xc7) == 0x05)
    return PNE_PAD_PROLOGUE_RIP_RELATIVE;
  // Plain prologues the working display/submit detours have:
  // push rbp/rbx/r12-r15, mov rbp,rsp, sub rsp,imm.
  if (bytes[0] == 0x55 || bytes[0] == 0x53 ||
      (bytes[0] == 0x41 && bytes[1] >= 0x54 && bytes[1] <= 0x57) ||
      (bytes[0] == 0x48 && bytes[1] == 0x89 && bytes[2] == 0xe5) ||
      (bytes[0] == 0x48 && bytes[1] == 0x83 && bytes[2] == 0xec) ||
      (bytes[0] == 0x48 && bytes[1] == 0x81 && bytes[2] == 0xec))
    return PNE_PAD_PROLOGUE_CANDIDATE;
  return PNE_PAD_PROLOGUE_UNKNOWN;
}

// disp32 of an FF 25 thunk (slot = addr + 6 + disp), for
// read-only diagnosis of where the thunk forwards. Returns
// false for anything that is not exactly that pattern.
static inline bool pne_pad_thunk_rip_disp(const uint8_t *bytes,
                                          uint32_t length,
                                          int32_t *disp_out) {
  if (!bytes || !disp_out || length < 6 ||
      bytes[0] != 0xff || bytes[1] != 0x25)
    return false;
  *disp_out = (int32_t)((uint32_t)bytes[2] |
                        ((uint32_t)bytes[3] << 8) |
                        ((uint32_t)bytes[4] << 16) |
                        ((uint32_t)bytes[5] << 24));
  return true;
}

#endif  // PNE_PAD_SUPPRESS_H
