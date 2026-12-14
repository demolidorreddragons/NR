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
    // Auto-repeat for held directions (menu navigation):
    // first repeat after 250 ms, then every 50 ms (Deniz
    // 2026-12-14: navigation must feel instant; the old
    // 350/80 plus a fake clock stretched by raster+flip
    // blocking read as very slow). Times
    // are caller-supplied monotonic milliseconds so the
    // mapping stays host-testable.
    uint32_t held_button;
    uint64_t next_repeat_ms;
} PneMenuInput;

#define PNE_MENU_REPEAT_DELAY_MS 250
#define PNE_MENU_REPEAT_INTERVAL_MS 50

// Fresh press (rising edge) acts immediately. Priority
// when several buttons land in the same sample: back,
// confirm, tab_prev, tab_next, up, down, left, right.
// Held directions auto-repeat (350 ms, then every 80 ms);
// confirm/back/tabs never repeat.
static inline PneMenuAction pne_menu_input_sample_at(
    PneMenuInput* input, const PneMenuButtons* buttons,
    uint32_t current, uint64_t now_ms) {
    if (!input || !buttons) return PNE_MENU_NONE;
    uint32_t fresh = current & ~input->previous;
    input->previous = current;
    struct { uint32_t bit; PneMenuAction action; } order[] = {
        {buttons->back, PNE_MENU_BACK},
        {buttons->confirm, PNE_MENU_CONFIRM},
        {buttons->tab_prev, PNE_MENU_TAB_PREV},
        {buttons->tab_next, PNE_MENU_TAB_NEXT},
        {buttons->up, PNE_MENU_UP},
        {buttons->down, PNE_MENU_DOWN},
        {buttons->left, PNE_MENU_LEFT},
        {buttons->right, PNE_MENU_RIGHT}};
    for (int i = 0; i < 8; ++i) {
        if (!(fresh & order[i].bit)) continue;
        if (order[i].action >= PNE_MENU_UP &&
            order[i].action <= PNE_MENU_RIGHT) {
            input->held_button = order[i].bit;
            input->next_repeat_ms =
                now_ms + PNE_MENU_REPEAT_DELAY_MS;
        } else {
            input->held_button = 0;
        }
        return order[i].action;
    }
    if (input->held_button &&
        (current & input->held_button) &&
        now_ms >= input->next_repeat_ms) {
        input->next_repeat_ms =
            now_ms + PNE_MENU_REPEAT_INTERVAL_MS;
        for (int i = 4; i < 8; ++i)
            if (order[i].bit == input->held_button)
                return order[i].action;
    }
    if (!(current & input->held_button))
        input->held_button = 0;
    return PNE_MENU_NONE;
}

static inline PneMenuAction pne_menu_input_sample(
    PneMenuInput* input, const PneMenuButtons* buttons,
    uint32_t current) {
    return pne_menu_input_sample_at(input, buttons, current, 0);
}

// Seed on (re)connect: buttons already held in the first
// connected sample must not fire as fresh presses. Without
// this, the Cross still held from launching the app (or a
// direction held while the pad re-pairs) acts on the menu
// before the user ever presses anything in it. The next
// real press is a rising edge against this seed.
static inline void pne_menu_input_seed(PneMenuInput* input,
                                       uint32_t current) {
    if (!input) return;
    input->previous = current;
    input->held_button = 0;
    input->next_repeat_ms = 0;
}
