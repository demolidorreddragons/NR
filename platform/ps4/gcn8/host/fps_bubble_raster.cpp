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

namespace {
// 3x5 glyphs, rows top->bottom, bits left->right (bit2 = left).
struct Glyph { char c; std::uint8_t rows[5]; };
constexpr Glyph kFont[] = {
    {'A',{0b010,0b101,0b111,0b101,0b101}},
    {'B',{0b110,0b101,0b110,0b101,0b110}},
    {'C',{0b011,0b100,0b100,0b100,0b011}},
    {'D',{0b110,0b101,0b101,0b101,0b110}},
    {'E',{0b111,0b100,0b110,0b100,0b111}},
    {'F',{0b111,0b100,0b110,0b100,0b100}},
    {'G',{0b011,0b100,0b101,0b101,0b011}},
    {'H',{0b101,0b101,0b111,0b101,0b101}},
    {'I',{0b111,0b010,0b010,0b010,0b111}},
    {'J',{0b001,0b001,0b001,0b101,0b010}},
    {'K',{0b101,0b110,0b100,0b110,0b101}},
    {'L',{0b100,0b100,0b100,0b100,0b111}},
    {'M',{0b101,0b111,0b111,0b101,0b101}},
    {'N',{0b101,0b111,0b111,0b111,0b101}},
    {'O',{0b010,0b101,0b101,0b101,0b010}},
    {'P',{0b110,0b101,0b110,0b100,0b100}},
    {'Q',{0b010,0b101,0b101,0b110,0b011}},
    {'R',{0b110,0b101,0b110,0b101,0b101}},
    {'S',{0b011,0b100,0b010,0b001,0b110}},
    {'T',{0b111,0b010,0b010,0b010,0b010}},
    {'U',{0b101,0b101,0b101,0b101,0b111}},
    {'V',{0b101,0b101,0b101,0b101,0b010}},
    {'W',{0b101,0b101,0b111,0b111,0b101}},
    {'X',{0b101,0b101,0b010,0b101,0b101}},
    {'Y',{0b101,0b101,0b010,0b010,0b010}},
    {'Z',{0b111,0b001,0b010,0b100,0b111}},
    {'0',{0b111,0b101,0b101,0b101,0b111}},
    {'1',{0b010,0b110,0b010,0b010,0b111}},
    {'2',{0b111,0b001,0b111,0b100,0b111}},
    {'3',{0b111,0b001,0b111,0b001,0b111}},
    {'4',{0b101,0b101,0b111,0b001,0b001}},
    {'5',{0b111,0b100,0b111,0b001,0b111}},
    {'6',{0b111,0b100,0b111,0b101,0b111}},
    {'7',{0b111,0b001,0b010,0b010,0b010}},
    {'8',{0b111,0b101,0b111,0b101,0b111}},
    {'9',{0b111,0b101,0b111,0b001,0b111}},
    {' ',{0,0,0,0,0}},
    {'-',{0,0,0b111,0,0}},
    {'/',{0b001,0b001,0b010,0b100,0b100}},
    {'.',{0,0,0,0,0b010}},
    {':',{0,0b010,0,0b010,0}},
    {'%',{0b101,0b001,0b010,0b100,0b101}},
    {'+',{0,0b010,0b111,0b010,0}},
};
const std::uint8_t* glyph_rows(char c) noexcept {
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    for (const Glyph& g : kFont)
        if (g.c == c) return g.rows;
    return kFont[36].rows;  // space
}
bool staging_valid(const Rgba8Staging* s) noexcept {
    return s && s->pixels && s->width != 0 && s->height != 0 &&
           s->stride_bytes >= s->width * 4;
}
}  // namespace

std::uint32_t overlay_text_width(const char* text,
                                 std::uint32_t scale) noexcept {
    if (!text || scale == 0) return 0;
    std::uint32_t n = 0;
    while (text[n]) ++n;
    return n ? n * 4 * scale - scale : 0;
}

std::uint32_t overlay_text_rasterize(Rgba8Staging* s,
                                     std::uint32_t x,
                                     std::uint32_t y,
                                     std::uint32_t scale,
                                     const char* text,
                                     std::uint8_t r, std::uint8_t g,
                                     std::uint8_t b) noexcept {
    if (!staging_valid(s) || !text || scale == 0) return 0;
    std::uint32_t written = 0;
    for (std::uint32_t i = 0; text[i]; ++i) {
        const std::uint8_t* rows = glyph_rows(text[i]);
        const std::uint32_t gx = x + i * 4 * scale;
        for (int row = 0; row < 5; ++row)
            for (int col = 0; col < 3; ++col) {
                if (!(rows[row] & (1 << (2 - col)))) continue;
                for (std::uint32_t sy = 0; sy < scale; ++sy)
                    for (std::uint32_t sx = 0; sx < scale; ++sx) {
                        const std::uint32_t px =
                            gx + (std::uint32_t)col * scale + sx;
                        const std::uint32_t py =
                            y + (std::uint32_t)row * scale + sy;
                        if (px < s->width && py < s->height) {
                            put(s, px, py, r, g, b);
                            ++written;
                        }
                    }
            }
    }
    return written;
}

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
    const bool label = d >= 56;
    const std::uint32_t y0 = margin + (d - th) / 2 -
                             (label ? 3 * scale : 0);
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
    if (label) {
        const std::uint32_t lw = overlay_text_width("FPS", scale);
        overlay_text_rasterize(s, margin + (d - lw) / 2,
                               y0 + th + scale, scale, "FPS",
                               180, 180, 190);
    }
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
    static const char* const kLabels[] = {
        "MULTIPLIER", "MODE", "FPS TARGET", "DYN RES",
        "TEMPORAL", "TILE BUDGET", "SHARPNESS", "VEIL",
        "VIBRANCE", "CLARITY", "DEEP BLACKS", "COLOR TEMP",
        "ENHANCE", "FPS COUNTER", "PREDICTION", "RESET",
        "CLOSE"};
    const std::uint32_t label_w = panel_w * 55 / 100;
    const std::uint32_t bar_area = panel_w - label_w - 8;
    std::uint32_t written = 0;
    for (std::uint32_t r = 0; r < rows; ++r) {
        const bool selected =
            r == static_cast<std::uint32_t>(menu.row);
        const std::uint32_t pct = row_value_percent(
            menu.pending, static_cast<RenderMenuRow>(r));
        const std::uint32_t bar_w = bar_area * pct / 100;
        for (std::uint32_t y = y0 + r * row_h;
             y < y0 + (r + 1) * row_h; ++y)
            for (std::uint32_t x = x0; x < x0 + panel_w; ++x) {
                const bool in_bar = x >= x0 + label_w + 4 &&
                                    x < x0 + label_w + 4 + bar_w &&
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
        // Row label, vertically centered, clipped to label area.
        const std::uint32_t scale = row_h >= 14 ? 2 : 1;
        if (overlay_text_width(kLabels[r], scale) <= label_w &&
            5 * scale <= row_h)
            overlay_text_rasterize(
                s, x0 + 4,
                y0 + r * row_h + (row_h - 5 * scale) / 2, scale,
                kLabels[r], 255, 255, 255);
    }
    return written;
}
}  // namespace pne::gcn8
