#include <cassert>
#include <cstdio>
#include "../installer/menu_input.h"
#include "../installer/install_decision.h"

int main() {
    const PneMenuButtons b{1u << 0, 1u << 1, 1u << 2,
                           1u << 3, 1u << 4, 1u << 5};
    PneMenuInput in{0};
    assert(pne_menu_input_sample(&in, &b, 0) == PNE_MENU_NONE);
    assert(pne_menu_input_sample(&in, &b, b.down) == PNE_MENU_DOWN);
    // Held: no repeat.
    assert(pne_menu_input_sample(&in, &b, b.down) == PNE_MENU_NONE);
    assert(pne_menu_input_sample(&in, &b, 0) == PNE_MENU_NONE);
    assert(pne_menu_input_sample(&in, &b, b.right) == PNE_MENU_RIGHT);
    assert(pne_menu_input_sample(&in, &b, b.right | b.confirm) ==
           PNE_MENU_CONFIRM);
    assert(pne_menu_input_sample(&in, &b, 0) == PNE_MENU_NONE);
    // Back wins over confirm in the same sample.
    assert(pne_menu_input_sample(&in, &b, b.back | b.confirm) ==
           PNE_MENU_BACK);
    assert(pne_menu_input_sample(nullptr, &b, b.up) == PNE_MENU_NONE);
    // Menu-first launch: install once, then menu only; a
    // missing marker/copy/registration reinstalls.
    assert(pne_install_decision(1, 1, 1) ==
           PNE_MENU_ONLY_ALREADY_INSTALLED);
    assert(pne_install_decision(0, 1, 1) == PNE_INSTALL_THEN_MENU);
    assert(pne_install_decision(1, 0, 1) == PNE_INSTALL_THEN_MENU);
    assert(pne_install_decision(1, 1, 0) == PNE_INSTALL_THEN_MENU);
    assert(pne_install_decision(0, 0, 0) == PNE_INSTALL_THEN_MENU);
    std::printf("menu_input ok\n");
    return 0;
}
