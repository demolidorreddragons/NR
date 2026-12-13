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

#endif  // PNE_PAD_SUPPRESS_H
