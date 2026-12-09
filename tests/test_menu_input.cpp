#include <cassert>
#include <cstdio>
#include "../installer/menu_input.h"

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
    std::printf("menu_input ok\n");
    return 0;
}
