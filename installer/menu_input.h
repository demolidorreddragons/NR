#pragma once
// Pure pad-edge -> menu-action mapping for the config app.
// Button bit values are supplied by the device layer from
// OpenOrbis orbis/Pad.h constants; this header invents no pad
// ABI and is host-testable. Actions mirror
// pne::gcn8::RenderMenuAction ordering (none/up/down/left/
// right/confirm/back/tab_prev/tab_next) without depending on
// the C++ menu model.
#include <stdbool.h>
#include <stdint.h>

typedef enum PneMenuAction {
    PNE_MENU_NONE = 0,
    PNE_MENU_UP = 1,
    PNE_MENU_DOWN = 2,
    PNE_MENU_LEFT = 3,
    PNE_MENU_RIGHT = 4,
    PNE_MENU_CONFIRM = 5,
    PNE_MENU_BACK = 6,
    // Tray-app Default/Per-game tabs (L1/R1).
    PNE_MENU_TAB_PREV = 7,
    PNE_MENU_TAB_NEXT = 8
} PneMenuAction;

typedef struct PneMenuButtons {
    uint32_t up, down, left, right, confirm, back;
    uint32_t tab_prev, tab_next;
} PneMenuButtons;

typedef struct PneMenuInput {
    uint32_t previous;
} PneMenuInput;

// One action per fresh press (rising edge). Priority when
// several buttons land in the same sample: back, confirm,
// tab_prev, tab_next, up, down, left, right. Held buttons
// do not repeat.
static inline PneMenuAction pne_menu_input_sample(
    PneMenuInput* input, const PneMenuButtons* buttons,
    uint32_t current) {
    if (!input || !buttons) return PNE_MENU_NONE;
    uint32_t fresh = current & ~input->previous;
    input->previous = current;
    if (fresh & buttons->back) return PNE_MENU_BACK;
    if (fresh & buttons->confirm) return PNE_MENU_CONFIRM;
    if (fresh & buttons->tab_prev) return PNE_MENU_TAB_PREV;
    if (fresh & buttons->tab_next) return PNE_MENU_TAB_NEXT;
    if (fresh & buttons->up) return PNE_MENU_UP;
    if (fresh & buttons->down) return PNE_MENU_DOWN;
    if (fresh & buttons->left) return PNE_MENU_LEFT;
    if (fresh & buttons->right) return PNE_MENU_RIGHT;
    return PNE_MENU_NONE;
}
