#include "fps_bubble_raster.h"

namespace pne::gcn8 {
namespace {
// 3x5 digit font, rows top->bottom, bits left->right.
constexpr std::uint8_t kDigits[10][5] = {
    {0b111,0b101,0b101,0b101,0b111},{0b010,0b110,0b010,0b010,0b111},
    {0b111,0b001,0b111,0b100,0b111},{0b111,0b001,0b111,0b001,0b111},
    {0b101,0b101,0b111,0b001,0b001},{0b111,0b100,0b111,0b001,0b111},
    {0b111,0b100,0b111,0b101,0b111},{0b111,0b001,0b010,0b010,0b010},
    {0b111,0b101,0b111,0b101,0b111},{0b111,0b101,0b111,0b001,0b111}};
void put(Rgba8Staging* s, std::uint32_t x, std::uint32_t y,
         std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    std::uint8_t* p = s->pixels + y * s->stride_bytes + x * 4;
    p[0]=r; p[1]=g; p[2]=b; p[3]=255;
}
}  // namespace

std::uint32_t fps_bubble_rasterize(const FpsOverlay& o,
                                   Rgba8Staging* s) noexcept {
    if (!o.visible || !s || !s->pixels || s->width == 0 ||
        s->height == 0 || s->stride_bytes < s->width * 4)
        return 0;
    const std::uint32_t margin = s->height * o.margin_permille / 1000;
    std::uint32_t d = s->height * o.diameter_permille / 1000;
    if (d < 8) d = 8;
    if (margin + d > s->width || margin + d > s->height) return 0;
    const std::int64_t cx = margin + d / 2, cy = margin + d / 2;
    const std::int64_t rad = d / 2;
    std::uint32_t written = 0;
    for (std::uint32_t y = margin; y < margin + d; ++y)
        for (std::uint32_t x = margin; x < margin + d; ++x) {
            const std::int64_t dx = (std::int64_t)x - cx;
            const std::int64_t dy = (std::int64_t)y - cy;
            if (dx*dx + dy*dy <= rad*rad) {
                put(s, x, y, 16, 16, 20); ++written;
            }
        }
    // FPS integer (<=3 digits) centered, white on the badge.
    std::uint32_t fps = o.fps_x10 / 10;
    if (fps > 999) fps = 999;
    char buf[4]; int n = 0;
    if (fps == 0) buf[n++] = '0';
    else { char tmp[3]; int t = 0;
        while (fps) { tmp[t++] = char('0' + fps % 10); fps /= 10; }
        while (t) buf[n++] = tmp[--t]; }
    const std::uint32_t scale = d / 24 ? d / 24 : 1;
    const std::uint32_t tw = (std::uint32_t)n * 4 * scale - scale;
    const std::uint32_t th = 5 * scale;
    if (tw > d || th > d) return written;
    const std::uint32_t x0 = margin + (d - tw) / 2;
    const std::uint32_t y0 = margin + (d - th) / 2;
    for (int i = 0; i < n; ++i)
        for (int row = 0; row < 5; ++row)
            for (int col = 0; col < 3; ++col)
                if (kDigits[buf[i]-'0'][row] & (1 << (2-col)))
                    for (std::uint32_t sy = 0; sy < scale; ++sy)
                        for (std::uint32_t sx = 0; sx < scale; ++sx)
                            put(s, x0 + (std::uint32_t)i*4*scale +
                                    (std::uint32_t)col*scale + sx,
                                y0 + (std::uint32_t)row*scale + sy,
                                255, 255, 255);
    return written;
}
}  // namespace pne::gcn8

namespace pne::gcn8 {
namespace {
std::uint32_t row_value_percent(const TitleRenderConfig& c,
                                RenderMenuRow row) noexcept {
    switch (row) {
        case RenderMenuRow::multiplier: return c.multiplier * 10;
        case RenderMenuRow::mode:
            return static_cast<std::uint32_t>(c.mode) * 50;
        case RenderMenuRow::fps_target:
            return static_cast<std::uint32_t>(c.fps_target) * 50;
        case RenderMenuRow::dynamic_resolution:
            return c.dynamic_resolution ? 100 : 0;
        case RenderMenuRow::temporal_strength: return c.temporal_strength;
        case RenderMenuRow::tile_budget: return c.tile_budget_percent;
        case RenderMenuRow::sharpness: return c.sharpness;
        case RenderMenuRow::veil_reduction: return c.veil_reduction;
        case RenderMenuRow::vibrance: return c.vibrance;
        case RenderMenuRow::clarity: return c.clarity;
        case RenderMenuRow::deep_blacks: return c.deep_blacks;
        case RenderMenuRow::color_temperature:
            return static_cast<std::uint32_t>(c.color_temperature + 100) / 2;
        case RenderMenuRow::image_enhance_preset: return 100;
        case RenderMenuRow::fps_counter: return c.fps_counter ? 100 : 0;
        case RenderMenuRow::frame_prediction:
            return c.frame_prediction ? 100 : 0;
        case RenderMenuRow::reset_default:
        case RenderMenuRow::close:
        case RenderMenuRow::count: return 0;
    }
    return 0;
}
}  // namespace

std::uint32_t render_menu_rasterize(const RenderMenuState& menu,
                                    Rgba8Staging* s) noexcept {
    if (!menu.open || !s || !s->pixels || s->width == 0 ||
        s->height == 0 || s->stride_bytes < s->width * 4)
        return 0;
    const std::uint32_t rows =
        static_cast<std::uint32_t>(RenderMenuRow::count);
    const std::uint32_t panel_w = s->width / 3;
    const std::uint32_t row_h = s->height / 24;
    if (panel_w < 40 || row_h < 4 || row_h * rows > s->height) return 0;
    const std::uint32_t x0 = s->width / 32;
    const std::uint32_t y0 = s->height / 16;
    if (x0 + panel_w > s->width || y0 + row_h * rows > s->height)
        return 0;
    std::uint32_t written = 0;
    for (std::uint32_t r = 0; r < rows; ++r) {
        const bool selected =
            r == static_cast<std::uint32_t>(menu.row);
        const std::uint32_t pct = row_value_percent(
            menu.pending, static_cast<RenderMenuRow>(r));
        const std::uint32_t bar_w = (panel_w - 8) * pct / 100;
        for (std::uint32_t y = y0 + r * row_h;
             y < y0 + (r + 1) * row_h; ++y)
            for (std::uint32_t x = x0; x < x0 + panel_w; ++x) {
                const bool in_bar = x >= x0 + 4 && x < x0 + 4 + bar_w &&
                                    y >= y0 + r * row_h + 1 &&
                                    y < y0 + (r + 1) * row_h - 1;
                if (in_bar)
                    put(s, x, y, 240, 240, 245);
                else if (selected)
                    put(s, x, y, 40, 90, 200);
                else
                    put(s, x, y, 16, 16, 20);
                ++written;
            }
    }
    return written;
}
}  // namespace pne::gcn8
