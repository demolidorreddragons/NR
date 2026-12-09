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
    // Top-left badge: default deep lens is translucent glass
    // (alpha below opaque inside), far corner untouched.
    const std::uint32_t margin = 360 * 16 / 1000, d = 360 * 72 / 1000;
    const std::uint8_t* c = &px[((margin + d/2) * 640 + margin + d/2) * 4];
    assert(c[3] > 0 && c[3] < 255);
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
    // Temperature line inside the bubble (1080p staging so the
    // badge is large): known draws light-blue glyphs, unknown
    // draws "--" in the same slot, alert draws red.
    {
        std::vector<std::uint8_t> big(1920 * 1080 * 4, 0);
        Rgba8Staging bs{big.data(), 1920, 1080, 1920 * 4};
        FpsOverlay to;
        to.visible = true;
        to.fps_x10 = 600;
        to.temperature_display = true;
        to.temperature_known = true;
        to.temperature_c_x10 = 720;
        assert(fps_bubble_rasterize(to, &bs) > 100);
        auto has_color = [&](std::uint8_t r, std::uint8_t g,
                             std::uint8_t b) {
            for (std::size_t i = 0; i + 3 < big.size(); i += 4)
                if (big[i] == r && big[i + 1] == g && big[i + 2] == b)
                    return true;
            return false;
        };
        assert(has_color(180, 220, 255));   // temperature glyphs
        assert(!has_color(255, 80, 80));    // no alert
        std::fill(big.begin(), big.end(), 0);
        to.temperature_known = false;       // "--"
        assert(fps_bubble_rasterize(to, &bs) > 100);
        assert(has_color(180, 220, 255));
        std::fill(big.begin(), big.end(), 0);
        to.temperature_known = true;
        to.temperature_c_x10 = 900;
        to.temperature_alert = true;
        assert(fps_bubble_rasterize(to, &bs) > 100);
        assert(has_color(255, 80, 80));     // alert red
        std::fill(big.begin(), big.end(), 0);
        to.temperature_display = false;
        to.temperature_alert = false;
        assert(fps_bubble_rasterize(to, &bs) > 100);
        assert(!has_color(180, 220, 255));  // no temp line
    }
    // All 10 bubble styles draw visibly different staging,
    // and bubble size changes the drawn diameter for real.
    {
        std::vector<std::uint8_t> big(1920 * 1080 * 4, 0);
        Rgba8Staging bs{big.data(), 1920, 1080, 1920 * 4};
        FpsOverlay so;
        so.visible = true;
        so.fps_x10 = 600;
        so.temperature_display = true;
        so.temperature_known = true;
        so.temperature_c_x10 = 620;
        std::vector<std::vector<std::uint8_t>> renders;
        for (int i = 0; i < 10; ++i) {
            std::fill(big.begin(), big.end(), 0);
            so.bubble_style = static_cast<BubbleStyle>(i);
            so.diameter_permille =
                bubble_diameter_permille(kBubbleSizeDefaultIndex);
            assert(fps_bubble_rasterize(so, &bs) > 100);
            renders.push_back(big);
        }
        for (int i = 0; i < 10; ++i)
            for (int j = i + 1; j < 10; ++j)
                assert(renders[i] != renders[j]);
        // Invalid style falls back to the deep lens render.
        std::fill(big.begin(), big.end(), 0);
        so.bubble_style = static_cast<BubbleStyle>(99);
        assert(fps_bubble_rasterize(so, &bs) > 100);
        assert(big == renders[0]);
        // Size: smallest < default < largest drawn area, and
        // the largest reaches farther right than the smallest.
        auto extent = [&](std::uint8_t size_index) {
            std::fill(big.begin(), big.end(), 0);
            so.bubble_style = BubbleStyle::deep_lens;
            so.diameter_permille =
                bubble_diameter_permille(size_index);
            const std::uint32_t written =
                fps_bubble_rasterize(so, &bs);
            std::uint32_t max_x = 0;
            for (std::uint32_t y = 0; y < 1080; ++y)
                for (std::uint32_t x = 0; x < 1920; ++x)
                    if (big[(y * 1920 + x) * 4 + 3] != 0 &&
                        x > max_x)
                        max_x = x;
            return std::pair<std::uint32_t, std::uint32_t>(
                written, max_x);
        };
        const auto small = extent(0);
        const auto normal = extent(kBubbleSizeDefaultIndex);
        const auto large = extent(9);
        assert(small.first < normal.first &&
               normal.first < large.first);
        assert(small.second < normal.second &&
               normal.second < large.second);
    }
    return 0;
}
