#include "fps_bubble_raster.h"

namespace pne::gcn8 {
namespace {
void put(Rgba8Staging* s, std::uint32_t x, std::uint32_t y,
         std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    std::uint8_t* p = s->pixels + y * s->stride_bytes + x * 4;
    p[0]=r; p[1]=g; p[2]=b; p[3]=255;
}
void put_rgba(Rgba8Staging* s, std::uint32_t x, std::uint32_t y,
              std::uint8_t r, std::uint8_t g, std::uint8_t b,
              std::uint8_t a) {
    std::uint8_t* p = s->pixels + y * s->stride_bytes + x * 4;
    p[0]=r; p[1]=g; p[2]=b; p[3]=a;
}
struct Rgba { std::uint8_t r, g, b, a; };
Rgba mix_rgba(Rgba lo, Rgba hi, std::uint32_t num,
              std::uint32_t den) noexcept {
    if (den == 0) return lo;
    auto ch = [num, den](std::uint8_t a, std::uint8_t b) {
        return static_cast<std::uint8_t>(
            a + (static_cast<std::int32_t>(b) - a) *
                    static_cast<std::int32_t>(num) /
                    static_cast<std::int32_t>(den));
    };
    return Rgba{ch(lo.r, hi.r), ch(lo.g, hi.g), ch(lo.b, hi.b),
                ch(lo.a, hi.a)};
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

BubbleDisplayedValues fps_bubble_displayed_values(
    const FpsOverlay& o) noexcept {
    BubbleDisplayedValues v{};
    v.visible = o.visible;
    v.margin_permille = o.margin_permille;
    v.diameter_permille = o.diameter_permille;
    // Same arithmetic as fps_bubble_rasterize: truncating
    // /10 (C++ truncates toward zero, so -15 -> -1, matching
    // the "-1C" the raster draws), then the same clamps.
    std::uint32_t fps = o.fps_x10 / 10;
    if (fps > 999) fps = 999;
    v.fps = fps;
    v.temperature_display = o.temperature_display;
    v.temperature_known = o.temperature_known;
    v.temperature_alert = o.temperature_alert;
    if (o.temperature_known) {
        std::int32_t c = o.temperature_c_x10 / 10;
        if (c > 999) c = 999;
        if (c < -99) c = -99;
        v.temperature_c = c;
    }
    // Same normalization as fps_bubble_rasterize: an
    // out-of-range style falls back to deep_lens, so the key
    // must not distinguish two invalid styles.
    v.bubble_style =
        static_cast<std::uint8_t>(o.bubble_style) <
                static_cast<std::uint8_t>(BubbleStyle::count)
            ? static_cast<std::uint8_t>(o.bubble_style)
            : static_cast<std::uint8_t>(BubbleStyle::deep_lens);
    return v;
}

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

namespace {
// Bubble text with optional strong slant (inclined style):
// each glyph row shifts right toward the top. Clipped.
void bubble_text(Rgba8Staging* s, std::uint32_t x,
                 std::uint32_t y, std::uint32_t scale,
                 const char* text, Rgba color,
                 bool inclined) noexcept {
    for (std::uint32_t i = 0; text[i]; ++i) {
        const std::uint8_t* rows = glyph_rows(text[i]);
        for (int row = 0; row < 5; ++row) {
            const std::uint32_t skew =
                inclined ? static_cast<std::uint32_t>(4 - row) *
                               scale / 2
                         : 0;
            for (int col = 0; col < 3; ++col) {
                if (!(rows[row] & (1 << (2 - col)))) continue;
                for (std::uint32_t sy = 0; sy < scale; ++sy)
                    for (std::uint32_t sx = 0; sx < scale; ++sx) {
                        const std::uint32_t px =
                            x + skew + i * 4 * scale +
                            static_cast<std::uint32_t>(col) * scale +
                            sx;
                        const std::uint32_t py =
                            y + static_cast<std::uint32_t>(row) *
                                    scale +
                            sy;
                        if (px < s->width && py < s->height)
                            put_rgba(s, px, py, color.r, color.g,
                                     color.b, color.a);
                    }
            }
        }
    }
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
    // Style palette. deep_lens/inclined are transparent glass:
    // very low alpha fill, bright rim, top-left highlight and
    // a darker lower rim, approximating the magnifying-lens
    // look in staging only (no frame readback is assumed; the
    // device blit alpha-blends over the real frame).
    const BubbleStyle style =
        static_cast<std::uint8_t>(o.bubble_style) <
                static_cast<std::uint8_t>(BubbleStyle::count)
            ? o.bubble_style
            : BubbleStyle::deep_lens;
    const bool inclined = style == BubbleStyle::inclined;
    std::uint32_t border = d / 36;
    if (border < 1) border = 1;
    if (border > 4) border = 4;
    if (style == BubbleStyle::strong_frame) border += 2;
    std::uint32_t written = 0;
    for (std::uint32_t y = margin; y < margin + d; ++y)
        for (std::uint32_t x = margin; x < margin + d; ++x) {
            const std::int64_t dx = (std::int64_t)x - cx;
            const std::int64_t dy = (std::int64_t)y - cy;
            const std::int64_t dist2 = dx * dx + dy * dy;
            if (dist2 > rad * rad) continue;
            const std::int64_t inner = rad - (std::int64_t)border;
            const bool rim = dist2 > inner * inner;
            const std::uint32_t vnum = y - margin;
            Rgba px{16, 16, 20, 255};
            switch (style) {
                case BubbleStyle::deep_lens:
                case BubbleStyle::inclined: {
                    px = Rgba{190, 225, 255, 34};
                    // Lens highlight, upper-left.
                    if (dx + dy < -rad * 3 / 5)
                        px = Rgba{255, 255, 255, 92};
                    // Deeper lower rim of the lens.
                    if (dy > rad * 3 / 5)
                        px = Rgba{120, 180, 230, 64};
                    if (rim) px = Rgba{255, 255, 255, 205};
                    break;
                }
                case BubbleStyle::neon_cyan:
                    px = rim ? Rgba{34, 211, 238, 255}
                             : Rgba{2, 18, 28, 225};
                    break;
                case BubbleStyle::sunset:
                    px = mix_rgba(Rgba{245, 158, 11, 215},
                                  Rgba{220, 38, 38, 215}, vnum, d);
                    if (rim) px = Rgba{255, 255, 255, 235};
                    break;
                case BubbleStyle::frosted_glass:
                    px = Rgba{255, 255, 255, 78};
                    if (rim) px = Rgba{255, 255, 255, 230};
                    break;
                case BubbleStyle::double_ring: {
                    px = Rgba{18, 22, 32, 235};
                    const std::int64_t ring = rad * 3 / 4;
                    const std::int64_t ring_in =
                        ring - (std::int64_t)border;
                    if (rim || (dist2 <= ring * ring &&
                                dist2 > ring_in * ring_in))
                        px = Rgba{240, 240, 245, 255};
                    break;
                }
                case BubbleStyle::green_dashed: {
                    px = Rgba{20, 83, 45, 175};
                    const std::uint32_t seg =
                        d / 10 ? d / 10 : 1;
                    if (rim && ((x / seg + y / seg) % 2 == 0))
                        px = Rgba{134, 239, 172, 255};
                    break;
                }
                case BubbleStyle::purple_pink:
                    px = mix_rgba(Rgba{109, 40, 217, 205},
                                  Rgba{236, 72, 153, 205}, vnum, d);
                    if (rim) px = Rgba{255, 255, 255, 225};
                    break;
                case BubbleStyle::light_amber:
                    px = Rgba{254, 243, 199, 225};
                    if (rim) px = Rgba{245, 158, 11, 255};
                    break;
                case BubbleStyle::strong_frame: {
                    px = Rgba{0, 0, 0, 64};
                    const std::int64_t ring_in =
                        inner - (std::int64_t)border;
                    if (rim) px = Rgba{255, 255, 255, 245};
                    else if (dist2 > ring_in * ring_in)
                        px = Rgba{0, 0, 0, 190};
                    break;
                }
                case BubbleStyle::simple:
                    // Solid opaque badge: no alpha glass, no
                    // highlight, no gradient.
                    px = rim ? Rgba{255, 255, 255, 255}
                             : Rgba{16, 16, 20, 255};
                    break;
                case BubbleStyle::count:
                    break;
            }
            put_rgba(s, x, y, px.r, px.g, px.b, px.a);
            ++written;
        }
    const bool dark_text = style == BubbleStyle::light_amber ||
                           style == BubbleStyle::frosted_glass;
    const Rgba text_color = dark_text
                                ? Rgba{30, 41, 59, 255}
                                : Rgba{255, 255, 255, 255};
    const Rgba label_color = dark_text
                                 ? Rgba{71, 85, 105, 255}
                                 : Rgba{180, 180, 190, 255};
    // FPS integer (<=3 digits) centered, white on the badge.
    std::uint32_t fps = o.fps_x10 / 10;
    if (fps > 999) fps = 999;
    char buf[4]; int n = 0;
    if (fps == 0) buf[n++] = '0';
    else { char tmp[3]; int t = 0;
        while (fps) { tmp[t++] = char('0' + fps % 10); fps /= 10; }
        while (t) buf[n++] = tmp[--t]; }
    // Font scale d/18 (was d/24): at the device default
    // diameter (d=155 at 2160p) glyphs are 24x40 px instead
    // of 18x30; the old scale read as illegible on device.
    // 3 digits + inclined skew need 13*scale <= 13d/18 < d,
    // so the widest line always fits the bounding box.
    const std::uint32_t scale = d / 18 ? d / 18 : 1;
    const std::uint32_t tw = (std::uint32_t)n * 4 * scale - scale;
    const std::uint32_t th = 5 * scale;
    if (tw > d || th > d) return written;
    buf[n] = '\0';
    const std::uint32_t skew_w = inclined ? 2 * scale : 0;
    const std::uint32_t x0 =
        margin + (d > tw + skew_w ? (d - tw - skew_w) / 2 : 0);
    // Lines under the FPS digits: at most one extra line.
    // Temperature (when enabled) takes the slot; the "FPS"
    // label shows only without it. Three lines at the d/18
    // font scale would push the temperature glyphs past
    // the circle's chord near the bottom rim, and the
    // numbers are what must stay legible.
    const bool temp_line = o.temperature_display;
    const bool label = d >= 56 && !temp_line;
    const std::uint32_t extra_lines =
        (label ? 1u : 0u) + (temp_line ? 1u : 0u);
    const std::uint32_t stack_h =
        th + extra_lines * (th + scale);
    const std::uint32_t y0 =
        stack_h <= d ? margin + (d - stack_h) / 2
                     : margin + (d - th) / 2;
    bubble_text(s, x0, y0, scale, buf, text_color, inclined);
    std::uint32_t line_y = y0 + th + scale;
    if (label && stack_h <= d) {
        const std::uint32_t lw = overlay_text_width("FPS", scale);
        bubble_text(s,
                    margin + (d > lw + skew_w
                                  ? (d - lw - skew_w) / 2
                                  : 0),
                    line_y, scale, "FPS", label_color, inclined);
        line_y += th + scale;
    }
    if (temp_line && stack_h <= d) {
        // Known: whole degrees + C ("72C"). Unknown/invalid:
        // "--", never an invented value. Alert draws red.
        char tbuf[5];
        if (o.temperature_known) {
            std::int32_t c = o.temperature_c_x10 / 10;
            if (c > 999) c = 999;
            if (c < -99) c = -99;
            int tn = 0;
            if (c < 0) { tbuf[tn++] = '-'; c = -c; }
            char tmp[3]; int tt = 0;
            if (c == 0) tmp[tt++] = '0';
            while (c) { tmp[tt++] = char('0' + c % 10); c /= 10; }
            while (tt) tbuf[tn++] = tmp[--tt];
            tbuf[tn++] = 'C';
            tbuf[tn] = '\0';
        } else {
            tbuf[0] = '-'; tbuf[1] = '-'; tbuf[2] = '\0';
        }
        const std::uint32_t lw = overlay_text_width(tbuf, scale);
        if (lw + skew_w <= d) {
            const Rgba temp_color =
                o.temperature_alert
                    ? Rgba{255, 80, 80, 255}
                    : dark_text ? Rgba{30, 64, 175, 255}
                                : Rgba{180, 220, 255, 255};
            bubble_text(s, margin + (d - lw - skew_w) / 2, line_y,
                        scale, tbuf, temp_color, inclined);
        }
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
        case RenderMenuRow::image_enhance_preset: return 0;  // action row
        case RenderMenuRow::fps_counter: return c.fps_counter ? 100 : 0;
        case RenderMenuRow::frame_prediction:
            return c.frame_prediction ? 100 : 0;
        case RenderMenuRow::frame_generator:
            return static_cast<std::uint32_t>(c.frame_generator) * 50;
        case RenderMenuRow::temperature_display:
            return c.temperature_display ? 100 : 0;
        case RenderMenuRow::temperature_alert:
            return static_cast<std::uint32_t>(
                (c.temperature_alert_c - kTemperatureAlertMinC) * 100 /
                (kTemperatureAlertMaxC - kTemperatureAlertMinC));
        case RenderMenuRow::bubble_style:
            return static_cast<std::uint32_t>(c.bubble_style) * 100 /
                   (static_cast<std::uint32_t>(BubbleStyle::count) -
                    1);
        case RenderMenuRow::bubble_size:
            return static_cast<std::uint32_t>(c.bubble_size_index) *
                   100 / (kBubbleSizeCount - 1);
        case RenderMenuRow::themes:
            return static_cast<std::uint32_t>(c.menu_theme) * 100 /
                   (static_cast<std::uint32_t>(MenuTheme::count) -
                    1);
        case RenderMenuRow::reset_default:
        case RenderMenuRow::close:
        case RenderMenuRow::count: return 0;
    }
    return 0;
}
std::uint32_t row_value_percent_clamped(
    const TitleRenderConfig& c, RenderMenuRow row) noexcept {
    const std::uint32_t pct = row_value_percent(c, row);
    return pct > 100 ? 100 : pct;
}
}  // namespace

// Menu theme palettes (MenuTheme, Deniz's exact order):
// panel, carbon-weave alt (Carbon Pro only), selected row,
// accent (bar/frame/value), text, muted text. Apple Glass,
// PS5 Clean and Minimal White are the light themes (dark
// text); the rest are dark panels with light text, each
// accent matching its name.
struct MenuPalette {
    Rgba panel, weave, selected, accent, text, muted;
    bool carbon_weave;
};
MenuPalette menu_palette(MenuTheme theme) noexcept {
    switch (theme) {
        case MenuTheme::apple_glass:  // frosted light glass
            return {{222, 230, 240, 210}, {222, 230, 240, 210},
                    {190, 214, 242, 235}, {0, 122, 255, 255},
                    {28, 28, 30, 255}, {92, 102, 116, 255},
                    false};
        case MenuTheme::ps5_clean:  // clean white, PS blue
            return {{245, 247, 250, 210}, {245, 247, 250, 210},
                    {214, 229, 250, 235}, {0, 112, 204, 255},
                    {17, 24, 39, 255}, {100, 116, 139, 255},
                    false};
        case MenuTheme::neon_jelly:  // purple jelly, pink neon
            return {{28, 8, 42, 210}, {28, 8, 42, 210},
                    {92, 30, 140, 235}, {255, 45, 149, 255},
                    {253, 244, 255, 255}, {216, 180, 254, 255},
                    false};
        case MenuTheme::carbon_pro:  // default, carbon weave
            return {{13, 15, 19, 210}, {19, 22, 28, 210},
                    {34, 42, 54, 235}, {45, 212, 191, 255},
                    {245, 247, 250, 255}, {148, 163, 184, 255},
                    true};
        case MenuTheme::aurora:  // northern-lights green
            return {{4, 34, 34, 210}, {4, 34, 34, 210},
                    {16, 86, 66, 235}, {110, 231, 160, 255},
                    {240, 253, 244, 255}, {150, 220, 190, 255},
                    false};
        case MenuTheme::minimal_white:  // plain white/black
            return {{255, 255, 255, 210}, {255, 255, 255, 210},
                    {229, 231, 235, 235}, {17, 24, 39, 255},
                    {17, 24, 39, 255}, {107, 114, 128, 255},
                    false};
        case MenuTheme::cyber_hud:  // black HUD, cyan lines
            return {{2, 14, 18, 210}, {2, 14, 18, 210},
                    {8, 52, 64, 235}, {0, 255, 255, 255},
                    {207, 250, 254, 255}, {103, 232, 249, 255},
                    false};
        case MenuTheme::sunset:  // warm dusk orange
            return {{42, 18, 16, 210}, {42, 18, 16, 210},
                    {124, 45, 18, 235}, {251, 146, 60, 255},
                    {255, 247, 237, 255}, {253, 186, 116, 255},
                    false};
        case MenuTheme::deep_lens:  // deep blue glass lens
            return {{8, 22, 52, 210}, {8, 22, 52, 210},
                    {30, 62, 126, 235}, {125, 211, 252, 255},
                    {240, 249, 255, 255}, {147, 197, 253, 255},
                    false};
        case MenuTheme::goldhen_dark:  // black and gold
            return {{18, 15, 8, 210}, {18, 15, 8, 210},
                    {74, 58, 18, 235}, {251, 191, 36, 255},
                    {255, 251, 235, 255}, {217, 199, 160, 255},
                    false};
        case MenuTheme::count:
            return menu_palette(MenuTheme::carbon_pro);
    }
    return menu_palette(MenuTheme::carbon_pro);
}
MenuTheme valid_theme(MenuTheme theme) noexcept {
    return static_cast<std::uint8_t>(theme) <
                   static_cast<std::uint8_t>(MenuTheme::count)
               ? theme
               : MenuTheme::carbon_pro;
}


// Menu panel geometry shared by the menu app (pane-sized
// VideoOut buffer) and the in-game overlay (display buffer).
// Proportional to the frame, matching the presented
// 1920x1080 Carbon Pro preview (panel 760x1015 = 39.6% x
// 94% of frame, x=40, font scale 2), capped at 960x1440:
// full proportionality at 3840x2160 would be 1520x2030 =
// 3.08M pixels, and the device log (0.21) shows the old
// 941k-pixel panel already costing draw_us=6.8ms per flip
// of CPU blit -- a 3.08M panel cannot fit a frame. The cap
// keeps 2160p at 960x1440 with font scale 3 (vs the old
// 760x1240 scale 2 that read as a small floating card in
// the 0.21 photo), and per-buffer redraw-only-on-change in
// the bridge plus paired span stores pay the rest.
bool render_menu_panel_geometry(std::uint32_t width,
                                std::uint32_t height,
                                RenderMenuPanel* out) noexcept {
    if (!out || width < 320 || height < 240) return false;
    const std::uint32_t unit = height >= 1800 ? 2 : 1;
    // Left-side panel (Deniz spec 2026-12-13): dark opaque
    // card anchored to the left edge, game visible right.
    std::uint32_t panel_w = width * 396 / 1000;
    if (panel_w > 960) panel_w = 960;
    if (panel_w < 300) panel_w = 300;
    if (panel_w > width) panel_w = width;
    std::uint32_t panel_h = height * 94 / 100;
    if (panel_h > 1440) panel_h = 1440;
    std::uint32_t header_h = height * 64 / 1080;
    if (header_h > height / 10) header_h = height / 10;
    std::uint32_t footer_h = height * 40 / 1080;
    if (footer_h > height / 16) footer_h = height / 16;
    const std::uint32_t rows =
        static_cast<std::uint32_t>(RenderMenuRow::count);
    if (panel_h <= header_h + footer_h + rows * 10) return false;
    out->x = width / 48;
    out->y = (height - panel_h) / 2;
    out->w = panel_w;
    out->h = panel_h;
    out->header_h = header_h;
    out->footer_h = footer_h;
    out->row_h = (panel_h - header_h - footer_h) / rows;
    out->unit = unit;
    return out->row_h >= 10;
}

namespace {
// 11x14 bold bitmap font for menu text (glyphs rendered
// from DejaVu Sans Bold; the 3x5 overlay font stays for the
// bubble digits only). Bit 10 = leftmost pixel.
struct MenuGlyph { char c; std::uint16_t rows[14]; };
constexpr MenuGlyph kMenuFont[] = {
    {'A', {0x0,0x78,0xf8,0xfc,0xfc,0x1dc,0x1ce,0x1ce,0x3fe,0x387,0x707,0x707,0x0,0x0}},
    {'B', {0x0,0x3fc,0x39e,0x38e,0x38e,0x38e,0x3fc,0x38e,0x38e,0x38e,0x38e,0x3fc,0x0,0x0}},
    {'C', {0x0,0x7e,0x1e2,0x3c0,0x380,0x380,0x380,0x380,0x380,0x3c0,0x1e2,0x7e,0x0,0x0}},
    {'D', {0x0,0x3fc,0x38e,0x387,0x387,0x383,0x383,0x383,0x387,0x387,0x38e,0x3fc,0x0,0x0}},
    {'E', {0x0,0x1fe,0x1c0,0x1c0,0x1c0,0x1c0,0x1fe,0x1c0,0x1c0,0x1c0,0x1c0,0x1fe,0x0,0x0}},
    {'F', {0x0,0x1fe,0x1c0,0x1c0,0x1c0,0x1c0,0x1fe,0x1c0,0x1c0,0x1c0,0x1c0,0x1c0,0x0,0x0}},
    {'G', {0x0,0x7f,0x1e3,0x3c0,0x380,0x380,0x38f,0x387,0x387,0x3c7,0x1e7,0x7f,0x0,0x0}},
    {'H', {0x0,0x70e,0x70e,0x70e,0x70e,0x70e,0x7fe,0x70e,0x70e,0x70e,0x70e,0x70e,0x0,0x0}},
    {'I', {0x0,0x70,0x70,0x70,0x70,0x70,0x70,0x70,0x70,0x70,0x70,0x70,0x0,0x0}},
    {'J', {0x0,0x70,0x70,0x70,0x70,0x70,0x70,0x70,0x70,0x70,0x70,0x70,0x70,0x70}},
    {'K', {0x0,0x70e,0x71c,0x738,0x7f0,0x7e0,0x7e0,0x7f0,0x778,0x73c,0x71e,0x70f,0x0,0x0}},
    {'L', {0x0,0x1c0,0x1c0,0x1c0,0x1c0,0x1c0,0x1c0,0x1c0,0x1c0,0x1c0,0x1c0,0x1fe,0x0,0x0}},
    {'M', {0x0,0x707,0x78f,0x78f,0x7df,0x7df,0x6fb,0x6fb,0x673,0x673,0x603,0x603,0x0,0x0}},
    {'N', {0x0,0x78e,0x78e,0x7ce,0x7ee,0x7ee,0x77e,0x73e,0x73e,0x71e,0x71e,0x70e,0x0,0x0}},
    {'O', {0x0,0x1f8,0x38e,0x70e,0x707,0x707,0x707,0x707,0x707,0x70e,0x38e,0x1f8,0x0,0x0}},
    {'P', {0x0,0x3fc,0x38e,0x38e,0x38e,0x38e,0x38e,0x3fc,0x380,0x380,0x380,0x380,0x0,0x0}},
    {'Q', {0x0,0x1f8,0x38e,0x70e,0x707,0x707,0x707,0x707,0x707,0x70e,0x38e,0x1fc,0x1c,0xe}},
    {'R', {0x0,0x3fc,0x39e,0x38e,0x38e,0x38e,0x39c,0x3f8,0x39c,0x38e,0x38f,0x387,0x0,0x0}},
    {'S', {0x0,0xfc,0x18c,0x380,0x380,0x3f8,0x1fc,0xfe,0x1e,0xe,0x31c,0x3f8,0x0,0x0}},
    {'T', {0x0,0x7fe,0x70,0x70,0x70,0x70,0x70,0x70,0x70,0x70,0x70,0x70,0x0,0x0}},
    {'U', {0x0,0x387,0x387,0x387,0x387,0x387,0x387,0x387,0x387,0x387,0x1ce,0xfc,0x0,0x0}},
    {'V', {0x0,0x707,0x787,0x387,0x38e,0x1ce,0x1ce,0x1dc,0xfc,0xfc,0xf8,0x78,0x0,0x0}},
    {'W', {0x0,0x471,0x471,0x679,0x6f9,0x6db,0x6db,0x7cf,0x7cf,0x78f,0x38f,0x0,0x0,0x0}},
    {'X', {0x0,0x387,0x3ce,0x1de,0xfc,0xf8,0x78,0xf8,0xfc,0x1de,0x38e,0x787,0x0,0x0}},
    {'Y', {0x0,0x70f,0x38e,0x3de,0x1fc,0xf8,0xf8,0x70,0x70,0x70,0x70,0x70,0x0,0x0}},
    {'Z', {0x0,0x3fe,0x1e,0x3e,0x3c,0x78,0xf8,0x1f0,0x1e0,0x3c0,0x3c0,0x3fe,0x0,0x0}},
    {'0', {0x0,0x7c,0xce,0x1ce,0x1c7,0x1c7,0x1c7,0x1c7,0x1c7,0x1ce,0xce,0x7c,0x0,0x0}},
    {'1', {0x0,0x78,0xb8,0x38,0x38,0x38,0x38,0x38,0x38,0x38,0x38,0xff,0x0,0x0}},
    {'2', {0x0,0xf8,0x19e,0xe,0xe,0xe,0x1c,0x3c,0x78,0xf0,0x1e0,0x1fe,0x0,0x0}},
    {'3', {0x0,0xfc,0x19e,0xe,0xe,0x1e,0x7c,0x1e,0xe,0xe,0x11e,0xfc,0x0,0x0}},
    {'4', {0x0,0x1c,0x3c,0x7c,0xfc,0xdc,0x1dc,0x19c,0x1ff,0x1c,0x1c,0x1c,0x0,0x0}},
    {'5', {0x0,0x1fe,0x1c0,0x1c0,0x1c0,0x1fc,0x18e,0xe,0xf,0xe,0x18e,0xfc,0x0,0x0}},
    {'6', {0x0,0x7c,0xe2,0x1c0,0x1c0,0x1fc,0x1ee,0x1c7,0x1c7,0x1c7,0xee,0x7c,0x0,0x0}},
    {'7', {0x0,0x1fe,0xe,0xe,0x1e,0x1c,0x3c,0x38,0x78,0x70,0x70,0xe0,0x0,0x0}},
    {'8', {0x0,0xfc,0x1ce,0x1ce,0x1ce,0xce,0xfc,0x1ce,0x1c7,0x1c7,0x1ce,0xfc,0x0,0x0}},
    {'9', {0x0,0x78,0x1cc,0x1ce,0x1ce,0x1cf,0x1cf,0xff,0xe,0xe,0x19c,0xf8,0x0,0x0}},
    {' ', {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'-', {0x0,0x0,0x0,0x0,0x0,0x0,0x7c,0x7c,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'/', {0x0,0x8,0x18,0x18,0x18,0x30,0x30,0x30,0x60,0x60,0x60,0xc0,0xc0,0x0}},
    {'.', {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x70,0x70,0x70,0x0,0x0}},
    {':', {0x0,0x0,0x0,0x0,0x30,0x30,0x30,0x0,0x0,0x30,0x30,0x30,0x0,0x0}},
    {'%', {0x0,0x706,0x58c,0x198,0x598,0x5b0,0x727,0x6d,0xcc,0xcc,0x18d,0x307,0x0,0x0}},
    {'+', {0x0,0x0,0x60,0x60,0x60,0x60,0x7fe,0x7fe,0x60,0x60,0x60,0x60,0x0,0x0}},
    {'(', {0x0,0x38,0x70,0x70,0x60,0xe0,0xe0,0xe0,0xe0,0xe0,0x60,0x70,0x70,0x38}},
    {')', {0x0,0xe0,0x60,0x70,0x70,0x30,0x38,0x38,0x38,0x30,0x70,0x70,0x60,0xe0}},
    {'<', {0x0,0x0,0x0,0x6,0x1e,0xfc,0x3e0,0x780,0x3e0,0xfc,0x1e,0x6,0x0,0x0}},
    {'>', {0x0,0x0,0x0,0x600,0x7c0,0x1f8,0x7e,0xe,0x3e,0x1f8,0x7c0,0x600,0x0,0x0}},
};
const std::uint16_t* menu_glyph_rows(char c) noexcept {
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    for (const MenuGlyph& g : kMenuFont)
        if (g.c == c) return g.rows;
    return kMenuFont[36].rows;  // space
}
std::uint32_t menu_text_width(const char* text,
                              std::uint32_t scale) noexcept {
    std::uint32_t n = 0;
    while (text && text[n]) ++n;
    return n ? n * 12 * scale - scale : 0;
}
void menu_text(Rgba8Staging* s, std::int32_t ox, std::int32_t oy,
               std::uint32_t x, std::uint32_t y,
               std::uint32_t scale, const char* text,
               Rgba color) noexcept {
    for (std::uint32_t i = 0; text && text[i]; ++i) {
        const std::uint16_t* rows = menu_glyph_rows(text[i]);
        const std::uint32_t gx = x + i * 12 * scale;
        for (std::uint32_t row = 0; row < 14; ++row)
            for (std::uint32_t col = 0; col < 11; ++col) {
                if (!(rows[row] & (1u << (10 - col)))) continue;
                for (std::uint32_t sy = 0; sy < scale; ++sy)
                    for (std::uint32_t sx = 0; sx < scale; ++sx) {
                        const std::int32_t px =
                            ox + static_cast<std::int32_t>(
                                     gx + col * scale + sx);
                        const std::int32_t py =
                            oy + static_cast<std::int32_t>(
                                     y + row * scale + sy);
                        if (px >= 0 && py >= 0 &&
                            px < static_cast<std::int32_t>(s->width) &&
                            py < static_cast<std::int32_t>(s->height))
                            put(s, static_cast<std::uint32_t>(px),
                                static_cast<std::uint32_t>(py),
                                color.r, color.g, color.b);
                    }
            }
    }
}
bool row_has_bar(RenderMenuRow row) noexcept {
    switch (row) {
        case RenderMenuRow::multiplier:
        case RenderMenuRow::temporal_strength:
        case RenderMenuRow::tile_budget:
        case RenderMenuRow::sharpness:
        case RenderMenuRow::veil_reduction:
        case RenderMenuRow::vibrance:
        case RenderMenuRow::clarity:
        case RenderMenuRow::deep_blacks:
        case RenderMenuRow::color_temperature:
        case RenderMenuRow::bubble_size:
            return true;
        default:
            return false;
    }
}
}  // namespace

namespace {
std::uint32_t render_menu_rasterize_at(const RenderMenuState& menu,
                                       Rgba8Staging* s,
                                       std::uint32_t frame_w,
                                       std::uint32_t frame_h,
                                       std::int32_t ox,
                                       std::int32_t oy) noexcept {
    RenderMenuPanel panel{};
    if (!render_menu_panel_geometry(frame_w, frame_h, &panel))
        return 0;
    auto put_at = [&](std::uint32_t x, std::uint32_t y, Rgba c) {
        const std::int32_t px = ox + static_cast<std::int32_t>(x);
        const std::int32_t py = oy + static_cast<std::int32_t>(y);
        if (px < 0 || py < 0 ||
            px >= static_cast<std::int32_t>(s->width) ||
            py >= static_cast<std::int32_t>(s->height))
            return;
        // Transparency faithful to the Carbon Pro proposal:
        // app VideoOut staging already holds the opaque
        // backdrop, so blend here and stay opaque; in-game
        // staging starts transparent, so keep RGB+alpha and
        // the span draw blends over the game frame.
        std::uint8_t* p = s->pixels +
            static_cast<std::uint32_t>(py) * s->stride_bytes +
            static_cast<std::uint32_t>(px) * 4;
        if (c.a != 255 && p[3] == 255) {
            const std::uint32_t a = c.a, ia = 255 - a;
            p[0] = static_cast<std::uint8_t>(
                (c.r * a + p[0] * ia) / 255);
            p[1] = static_cast<std::uint8_t>(
                (c.g * a + p[1] * ia) / 255);
            p[2] = static_cast<std::uint8_t>(
                (c.b * a + p[2] * ia) / 255);
            p[3] = 255;
        } else {
            p[0] = c.r; p[1] = c.g; p[2] = c.b; p[3] = c.a;
        }
    };
    static const char* const kLabels[] = {
        "EFFECTS", "MULTIPLIER", "MODE", "FPS TARGET", "DYN RES",
        "TEMPORAL", "TILE BUDGET", "SHARPNESS", "VEIL",
        "VIBRANCE", "CLARITY", "DEEP BLACKS", "COLOR TEMP",
        "ENHANCE", "FPS COUNTER", "PREDICTION", "FRAME GEN",
        "TEMP SHOW", "TEMP ALERT", "BUBBLE STYLE",
        "BUBBLE SIZE", "THEMES", "RESET",
        "CLOSE"};
    static_assert(sizeof(kLabels) / sizeof(kLabels[0]) ==
                      static_cast<std::size_t>(
                          RenderMenuRow::count),
                  "one label per menu row");
    const MenuTheme theme = valid_theme(menu.pending.menu_theme);
    const MenuPalette pal = menu_palette(theme);
    const std::uint32_t unit = panel.unit;
    // Layout metrics scale with frame height (1080p values
    // are the presented preview's): pad 28, radius 18, weave
    // cell 8, font scale 2 at 1080p -> 56/36/16/4 at 2160p.
    auto px1080 = [frame_h](std::uint32_t v) {
        const std::uint32_t r = v * frame_h / 1080;
        return r ? r : 1;
    };
    const std::uint32_t pad = px1080(28);
    const std::uint32_t radius = px1080(18);
    std::uint32_t scale = (panel.row_h + 9) / 19;
    if (scale == 0) scale = 1;
    const std::uint32_t text_h = 14 * scale;
    auto panel_pixel = [&](std::uint32_t x, std::uint32_t y) {
        if (pal.carbon_weave) {
            const std::uint32_t cell = px1080(8);
            if (((x / cell + y / cell) & 1u) == 0)
                return pal.weave;
        }
        return pal.panel;
    };
    auto inside_panel = [&](std::uint32_t x, std::uint32_t y) {
        const std::uint32_t lx = x - panel.x;
        const std::uint32_t ly = y - panel.y;
        const std::uint32_t cx = lx < radius ? radius - lx
            : (lx >= panel.w - radius
                   ? lx - (panel.w - radius - 1) : 0);
        const std::uint32_t cy = ly < radius ? radius - ly
            : (ly >= panel.h - radius
                   ? ly - (panel.h - radius - 1) : 0);
        return cx * cx + cy * cy <= radius * radius;
    };
    std::uint32_t written = 0;
    // Panel body (rounded card). Every written pixel is
    // opaque (alpha 255): the in-game sorted-write blit
    // rejects translucent pixels, and the app background is
    // filled opaque separately.
    for (std::uint32_t y = panel.y; y < panel.y + panel.h; ++y)
        for (std::uint32_t x = panel.x; x < panel.x + panel.w;
             ++x) {
            if (!inside_panel(x, y)) continue;
            Rgba px = panel_pixel(x, y);
            const bool border =
                x < panel.x + unit || y < panel.y + unit ||
                x >= panel.x + panel.w - unit ||
                y >= panel.y + panel.h - unit;
            if (border) px = pal.accent;
            put_at(x, y, px);
            ++written;
        }
    // Header: title left, theme name right, accent rule.
    // Tray app (tabs_enabled) adds the Default/Per-game tab
    // bar under the title, in the same palette as the
    // in-game panel (Carbon Pro by default): selected tab
    // graphite with the teal accent underline.
    {
        const std::uint32_t tab_h =
            menu.tabs_enabled ? 22 * unit : 0;
        const std::uint32_t ty = panel.y +
            (panel.header_h - tab_h > text_h
                 ? (panel.header_h - tab_h - text_h) / 2
                 : 0);
        char title_id[10] = {};
        const bool per_game_profile =
            menu.tabs_enabled &&
            menu.tab == RenderMenuTab::per_game &&
            !menu.per_game_list_open && !menu.title_editor_open &&
            title_id_from_title_key(menu.title_key, title_id,
                                    sizeof(title_id));
        menu_text(s, ox, oy, panel.x + pad, ty, scale,
                  menu.themes_open ? "THEMES"
                  : menu.title_editor_open ? "NEW GAME"
                  : menu.per_game_list_open ? "PER-GAME"
                  : per_game_profile ? title_id
                                     : "DLSZIKA",
                  pal.text);
        if (menu.tabs_enabled && tab_h > 0) {
            const std::uint32_t tab_y =
                panel.y + panel.header_h - tab_h;
            const char* const kTabLabels[2] = {"DEFAULT",
                                               "PER-GAME"};
            std::uint32_t tab_x = panel.x + pad;
            for (std::uint32_t t = 0; t < 2; ++t) {
                const bool active =
                    static_cast<std::uint32_t>(menu.tab) == t;
                const std::uint32_t tw =
                    menu_text_width(kTabLabels[t], scale);
                const std::uint32_t pill_w = tw + 24 * unit;
                if (active)
                    for (std::uint32_t y = tab_y;
                         y < tab_y + tab_h; ++y)
                        for (std::uint32_t x = tab_x;
                             x < tab_x + pill_w; ++x) {
                            if (!inside_panel(x, y)) continue;
                            put_at(x, y,
                                   y >= tab_y + tab_h - 3 * unit
                                       ? pal.accent
                                       : pal.selected);
                        }
                menu_text(s, ox, oy, tab_x + 12 * unit,
                          tab_y + (tab_h > text_h
                                       ? (tab_h - text_h) / 2
                                       : 0),
                          scale, kTabLabels[t],
                          active ? pal.text : pal.muted);
                tab_x += pill_w + 12 * unit;
            }
        }
        char value[24];
        if (render_menu_row_value_text(menu.pending,
                                       RenderMenuRow::themes,
                                       value, sizeof(value))) {
            const std::uint32_t tw =
                menu_text_width(value, scale);
            if (tw + pad * 2 < panel.w)
                menu_text(s, ox, oy, panel.x + panel.w - pad - tw, ty,
                          scale, value, pal.accent);
        }
        for (std::uint32_t x = panel.x + pad;
             x < panel.x + panel.w - pad; ++x)
            for (std::uint32_t y = panel.y + panel.header_h -
                                   2 * unit;
                 y < panel.y + panel.header_h; ++y)
                put_at(x, y, pal.accent);
    }
    // Footer: controls hint.
    {
        const char* hint =
            menu.title_editor_open
                ? "UP/DOWN CHAR  LEFT/RIGHT SLOT  X CREATE  O BACK"
            : menu.per_game_list_open
                ? "UP/DOWN MOVE  X OPEN  L1/R1 TAB  O DEFAULT"
            : menu.tabs_enabled
                ? "L1/R1 TAB  LEFT/RIGHT ADJUST  X SAVE  O BACK"
                : "UP/DOWN MOVE  LEFT/RIGHT ADJUST  X SAVE  O BACK";
        const std::uint32_t hint_scale = scale > 1 ? scale / 2 : 1;
        const std::uint32_t tw = menu_text_width(hint, hint_scale);
        const std::uint32_t ty = panel.y + panel.h -
                                 panel.footer_h +
                                 (panel.footer_h > 14 * hint_scale
                                      ? (panel.footer_h -
                                         14 * hint_scale) / 2
                                      : 0);
        if (tw + pad * 2 <= panel.w)
            menu_text(s, ox, oy, panel.x + (panel.w - tw) / 2, ty,
                      hint_scale, hint, pal.muted);
    }
    const std::uint32_t rows_top = panel.y + panel.header_h;
    if (menu.tabs_enabled && menu.title_editor_open) {
        // Title-id editor: 9 slots (4 letters + 5 digits),
        // cursor slot graphite with accent frame.
        std::uint32_t slot_w = 52 * unit;
        const std::uint32_t slot_fit =
            panel.w > pad * 2 + 64 * unit
                ? (panel.w - pad * 2 - 64 * unit) / 9
                : 12 * unit;
        if (slot_w > slot_fit) slot_w = slot_fit;
        const std::uint32_t slot_h = 64 * unit;
        const std::uint32_t total_w = slot_w * 9 + 8 * 8 * unit;
        const std::uint32_t x0 =
            panel.x + (panel.w > total_w
                           ? (panel.w - total_w) / 2
                           : pad);
        const std::uint32_t y0 = rows_top + 48 * unit;
        menu_text(s, ox, oy, x0, rows_top + 16 * unit, scale,
                  "TITLE ID", pal.muted);
        for (std::uint32_t i = 0; i < 9; ++i) {
            const std::uint32_t sx = x0 + i * (slot_w + 8 * unit);
            const bool cursor = i == menu.title_editor_cursor;
            for (std::uint32_t y = y0; y < y0 + slot_h; ++y)
                for (std::uint32_t x = sx; x < sx + slot_w; ++x) {
                    if (!inside_panel(x, y)) continue;
                    const bool frame =
                        x < sx + 2 * unit || y < y0 + 2 * unit ||
                        x >= sx + slot_w - 2 * unit ||
                        y >= y0 + slot_h - 2 * unit;
                    put_at(x, y,
                           cursor && frame ? pal.accent
                           : cursor        ? pal.selected
                                           : panel_pixel(x, y));
                }
            char glyph[2] = {menu.title_editor[i], '\0'};
            const std::uint32_t tw = menu_text_width(glyph, scale);
            menu_text(s, ox, oy, sx + (slot_w - tw) / 2,
                      y0 + (slot_h - text_h) / 2, scale, glyph,
                      cursor ? pal.text : pal.muted);
        }
        menu_text(s, ox, oy, x0, y0 + slot_h + 24 * unit, scale,
                  "FROM DEFAULT PROFILE", pal.muted);
        return written;
    }
    if (menu.tabs_enabled && menu.per_game_list_open) {
        // Saved per-game profiles + "+ NEW GAME", windowed
        // around the cursor when they outgrow the panel.
        const std::uint32_t items =
            static_cast<std::uint32_t>(menu.per_game_count) + 1;
        const std::uint32_t visible =
            (panel.h - panel.header_h - panel.footer_h) /
            panel.row_h;
        std::uint32_t first = 0;
        if (items > visible &&
            menu.per_game_cursor >= visible)
            first = menu.per_game_cursor - visible + 1;
        if (menu.per_game_count == 0)
            menu_text(s, ox, oy, panel.x + pad,
                      rows_top + panel.row_h / 4, scale,
                      "NO GAME PROFILES YET", pal.muted);
        for (std::uint32_t v = 0; v < visible && first + v < items;
             ++v) {
            const std::uint32_t item = first + v;
            const bool cursor = item == menu.per_game_cursor;
            const std::uint32_t row_y =
                rows_top + v * panel.row_h +
                (menu.per_game_count == 0 ? panel.row_h : 0);
            if (row_y + panel.row_h >
                panel.y + panel.h - panel.footer_h)
                break;
            if (cursor)
                for (std::uint32_t y = row_y;
                     y < row_y + panel.row_h; ++y)
                    for (std::uint32_t x = panel.x + 2 * unit;
                         x < panel.x + panel.w - 2 * unit; ++x) {
                        if (!inside_panel(x, y)) continue;
                        put_at(x, y,
                               x < panel.x + 2 * unit + 6 * unit
                                   ? pal.accent
                                   : pal.selected);
                    }
            char label[24];
            if (item < menu.per_game_count) {
                if (!title_id_from_title_key(
                        menu.per_game_keys[item], label,
                        sizeof(label))) {
                    // Opaque legacy key: show it, never guess
                    // a title id for it.
                    std::uint64_t key = menu.per_game_keys[item];
                    char digits[20];
                    int n = 0;
                    if (key == 0) digits[n++] = '0';
                    while (key) {
                        digits[n++] =
                            static_cast<char>('0' + key % 10);
                        key /= 10;
                    }
                    int o = 0;
                    for (const char* pre = "KEY "; *pre; ++pre)
                        label[o++] = *pre;
                    while (n) label[o++] = digits[--n];
                    label[o] = '\0';
                }
            } else {
                const char* add = "+ NEW GAME";
                std::uint32_t o = 0;
                while (add[o]) { label[o] = add[o]; ++o; }
                label[o] = '\0';
            }
            const std::uint32_t ty =
                row_y + (panel.row_h > text_h
                             ? (panel.row_h - text_h) / 2
                             : 0);
            menu_text(s, ox, oy, panel.x + pad, ty, scale, label,
                      cursor ? pal.text
                      : item < menu.per_game_count ? pal.muted
                                                   : pal.accent);
            if (item < menu.per_game_count) {
                const std::uint32_t tw =
                    menu_text_width("CUSTOM", scale);
                menu_text(s, ox, oy,
                          panel.x + panel.w - pad - tw, ty, scale,
                          "CUSTOM", pal.accent);
            }
        }
        return written;
    }
    if (menu.themes_open) {
        const std::uint32_t theme_rows =
            static_cast<std::uint32_t>(MenuTheme::count);
        const std::uint32_t row_h =
            (panel.h - panel.header_h - panel.footer_h) /
            theme_rows;
        for (std::uint32_t r = 0; r < theme_rows; ++r) {
            const auto row_theme = static_cast<MenuTheme>(r);
            const MenuPalette row_pal = menu_palette(row_theme);
            const bool cursor = r == menu.theme_cursor;
            const std::uint32_t row_y = rows_top + r * row_h;
            if (cursor)
                for (std::uint32_t y = row_y; y < row_y + row_h;
                     ++y)
                    for (std::uint32_t x = panel.x + 2 * unit;
                         x < panel.x + panel.w - 2 * unit; ++x) {
                        if (!inside_panel(x, y)) continue;
                        Rgba px = pal.selected;
                        if (x < panel.x + 2 * unit + 6 * unit)
                            px = pal.accent;
                        put_at(x, y, px);
                    }
            // Theme swatch: its selected + accent colors.
            const std::uint32_t sw = 44 * unit;
            const std::uint32_t sw_x = panel.x + pad;
            const std::uint32_t sw_y =
                row_y + (row_h - 20 * unit) / 2;
            for (std::uint32_t y = sw_y; y < sw_y + 20 * unit;
                 ++y)
                for (std::uint32_t x = sw_x; x < sw_x + sw; ++x)
                    put_at(x, y, x < sw_x + sw / 2 ? row_pal.selected : row_pal.accent);
            TitleRenderConfig probe = menu.pending;
            probe.menu_theme = row_theme;
            char name[24];
            const std::uint32_t ty =
                row_y + (row_h - text_h) / 2;
            if (render_menu_row_value_text(
                    probe, RenderMenuRow::themes, name,
                    sizeof(name)))
                menu_text(s, ox, oy, sw_x + sw + 16 * unit, ty, scale,
                          name, cursor ? pal.text : pal.muted);
            if (row_theme == menu.saved.menu_theme) {
                const std::uint32_t tw =
                    menu_text_width("ACTIVE", scale);
                menu_text(s, ox, oy, panel.x + panel.w - pad - tw, ty,
                          scale, "ACTIVE", pal.accent);
            }
        }
        return written;
    }
    const std::uint32_t rows =
        static_cast<std::uint32_t>(RenderMenuRow::count);
    // Bar starts past the longest numeric label at font
    // scale 3 ("TILE BUDGET" ends at pad+396 on the 960px
    // 2160p panel); 52% clears it at every scale.
    const std::uint32_t bar_x = panel.x + panel.w * 52 / 100;
    const std::uint32_t bar_w = panel.w * 18 / 100;
    for (std::uint32_t r = 0; r < rows; ++r) {
        const bool selected =
            r == static_cast<std::uint32_t>(menu.row);
        const auto row = static_cast<RenderMenuRow>(r);
        const std::uint32_t row_y = rows_top + r * panel.row_h;
        if (selected)
            for (std::uint32_t y = row_y;
                 y < row_y + panel.row_h; ++y)
                for (std::uint32_t x = panel.x + 2 * unit;
                     x < panel.x + panel.w - 2 * unit; ++x) {
                    if (!inside_panel(x, y)) continue;
                    Rgba px = pal.selected;
                    if (x < panel.x + 2 * unit + 6 * unit)
                        px = pal.accent;
                    put_at(x, y, px);
                }
        // Label and value share one baseline (same text_y):
        // the value can never drift a row away from its label.
        const std::uint32_t ty =
            row_y + (panel.row_h > text_h
                         ? (panel.row_h - text_h) / 2
                         : 0);
        menu_text(s, ox, oy, panel.x + pad, ty, scale, kLabels[r],
                  selected ? pal.text : pal.muted);
        if (row_has_bar(row)) {
            const std::uint32_t pct =
                row_value_percent_clamped(menu.pending, row);
            const std::uint32_t track_h = 6 * unit;
            const std::uint32_t track_y =
                row_y + (panel.row_h - track_h) / 2;
            const std::uint32_t fill_w = bar_w * pct / 100;
            for (std::uint32_t y = track_y;
                 y < track_y + track_h; ++y)
                for (std::uint32_t x = bar_x; x < bar_x + bar_w;
                     ++x) {
                    const Rgba px = x < bar_x + fill_w
                                        ? pal.accent
                                        : pal.selected;
                    put_at(x, y, px);
                }
        }
        char value[24];
        if (render_menu_row_value_text(menu.pending, row, value,
                                       sizeof(value))) {
            const std::uint32_t tw =
                menu_text_width(value, scale);
            if (tw + pad < panel.w)
                menu_text(s, ox, oy, panel.x + panel.w - pad - tw, ty,
                          scale, value,
                          selected ? pal.accent : pal.text);
        }
    }
    return written;
}
}  // namespace

std::uint32_t render_menu_rasterize(const RenderMenuState& menu,
                                    Rgba8Staging* s) noexcept {
    if (!menu.open || !s || !s->pixels || s->width == 0 ||
        s->height == 0 || s->stride_bytes < s->width * 4)
        return 0;
    return render_menu_rasterize_at(menu, s, s->width, s->height,
                                    0, 0);
}

// Panel-sized staging variant for the in-game overlay: the
// staging buffer is exactly the panel (geometry computed
// from the display frame size), so the plugin never needs a
// full-frame staging allocation to draw the menu.
std::uint32_t render_menu_rasterize_panel(
    const RenderMenuState& menu, Rgba8Staging* s,
    std::uint32_t frame_w, std::uint32_t frame_h) noexcept {
    if (!menu.open || !s || !s->pixels || s->width == 0 ||
        s->height == 0 || s->stride_bytes < s->width * 4)
        return 0;
    RenderMenuPanel panel{};
    if (!render_menu_panel_geometry(frame_w, frame_h, &panel) ||
        s->width < panel.w || s->height < panel.h)
        return 0;
    return render_menu_rasterize_at(
        menu, s, frame_w, frame_h,
        -static_cast<std::int32_t>(panel.x),
        -static_cast<std::int32_t>(panel.y));
}
}  // namespace pne::gcn8
