#include <cassert>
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
    return 0;
}
