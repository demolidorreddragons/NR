#include <cassert>
#include <algorithm>
#include <vector>
#include "fps_bubble_raster.h"
using namespace pne::gcn8;
int main() {
    std::vector<std::uint8_t> px(640 * 360 * 4, 0);
    Rgba8Staging s{px.data(), 640, 360, 640 * 4};
    FpsOverlay o; o.visible = false; o.fps_x10 = 600;
    assert(fps_bubble_rasterize(o, &s) == 0);
    o.visible = true;
    const std::uint32_t n = fps_bubble_rasterize(o, &s);
    assert(n > 100);
    // Top-left badge: center pixel dark or digit-white, far corner untouched.
    const std::uint32_t margin = 360 * 16 / 1000, d = 360 * 72 / 1000;
    const std::uint8_t* c = &px[((margin + d/2) * 640 + margin + d/2) * 4];
    assert(c[3] == 255);
    assert(px[(359 * 640 + 639) * 4 + 3] == 0);
    Rgba8Staging bad{nullptr, 640, 360, 640 * 4};
    assert(fps_bubble_rasterize(o, &bad) == 0);
    // Menu panel: closed draws nothing, open draws all rows
    // with the selected row highlighted blue.
    RenderMenuState menu;
    assert(render_menu_rasterize(menu, &s) == 0);
    menu.open = true;
    menu.row = RenderMenuRow::multiplier;
    menu.pending.multiplier = 4;
    std::fill(px.begin(), px.end(), 0);
    const std::uint32_t m = render_menu_rasterize(menu, &s);
    assert(m == (640 / 3) * (360 / 24) *
                    static_cast<std::uint32_t>(RenderMenuRow::count));
    const std::uint8_t* sel =
        &px[((360 / 16) * 640 + 640 / 32) * 4];
    assert(sel[2] == 200 && sel[3] == 255);  // selected blue
    // Row labels are drawn (white glyph pixels in label area).
    bool label_white = false;
    for (std::uint32_t y = 360 / 16; y < 360 / 16 + 360 / 24; ++y)
        for (std::uint32_t x = 640 / 32; x < 640 / 32 + 100; ++x) {
            const std::uint8_t* q = &px[(y * 640 + x) * 4];
            if (q[0] == 255 && q[1] == 255 && q[2] == 255)
                label_white = true;
        }
    assert(label_white);
    // Bitmap font: width, clipping, unknown glyph = space.
    assert(overlay_text_width("FPS", 2) == 3 * 4 * 2 - 2);
    assert(overlay_text_width("", 2) == 0);
    std::fill(px.begin(), px.end(), 0);
    assert(overlay_text_rasterize(&s, 0, 0, 2, "NR 4X", 255,
                                  255, 255) > 0);
    assert(overlay_text_rasterize(&s, 639, 359, 2, "FPS", 255,
                                  255, 255) >= 0);
    assert(overlay_text_rasterize(&bad, 0, 0, 2, "FPS", 255,
                                  255, 255) == 0);
    assert(overlay_text_rasterize(&s, 0, 0, 0, "FPS", 255, 255,
                                  255) == 0);
    return 0;
}
