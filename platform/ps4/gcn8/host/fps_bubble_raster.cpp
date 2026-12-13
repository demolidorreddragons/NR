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
            return {{222, 230, 240, 255}, {222, 230, 240, 255},
                    {190, 214, 242, 255}, {0, 122, 255, 255},
                    {28, 28, 30, 255}, {92, 102, 116, 255},
                    false};
        case MenuTheme::ps5_clean:  // clean white, PS blue
            return {{245, 247, 250, 255}, {245, 247, 250, 255},
                    {214, 229, 250, 255}, {0, 112, 204, 255},
                    {17, 24, 39, 255}, {100, 116, 139, 255},
                    false};
        case MenuTheme::neon_jelly:  // purple jelly, pink neon
            return {{28, 8, 42, 255}, {28, 8, 42, 255},
                    {92, 30, 140, 255}, {255, 45, 149, 255},
                    {253, 244, 255, 255}, {216, 180, 254, 255},
                    false};
        case MenuTheme::carbon_pro:  // default, carbon weave
            return {{18, 20, 24, 255}, {28, 31, 38, 255},
                    {40, 47, 58, 255}, {45, 212, 191, 255},
                    {245, 247, 250, 255}, {148, 163, 184, 255},
                    true};
        case MenuTheme::aurora:  // northern-lights green
            return {{4, 34, 34, 255}, {4, 34, 34, 255},
                    {16, 86, 66, 255}, {110, 231, 160, 255},
                    {240, 253, 244, 255}, {150, 220, 190, 255},
                    false};
        case MenuTheme::minimal_white:  // plain white/black
            return {{255, 255, 255, 255}, {255, 255, 255, 255},
                    {229, 231, 235, 255}, {17, 24, 39, 255},
                    {17, 24, 39, 255}, {107, 114, 128, 255},
                    false};
        case MenuTheme::cyber_hud:  // black HUD, cyan lines
            return {{2, 14, 18, 255}, {2, 14, 18, 255},
                    {8, 52, 64, 255}, {0, 255, 255, 255},
                    {207, 250, 254, 255}, {103, 232, 249, 255},
                    false};
        case MenuTheme::sunset:  // warm dusk orange
            return {{42, 18, 16, 255}, {42, 18, 16, 255},
                    {124, 45, 18, 255}, {251, 146, 60, 255},
                    {255, 247, 237, 255}, {253, 186, 116, 255},
                    false};
        case MenuTheme::deep_lens:  // deep blue glass lens
            return {{8, 22, 52, 255}, {8, 22, 52, 255},
                    {30, 62, 126, 255}, {125, 211, 252, 255},
                    {240, 249, 255, 255}, {147, 197, 253, 255},
                    false};
        case MenuTheme::goldhen_dark:  // black and gold
            return {{18, 15, 8, 255}, {18, 15, 8, 255},
                    {74, 58, 18, 255}, {251, 191, 36, 255},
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
    // 23 rows at height/24: top margin height/32 keeps the
    // panel inside the frame (height/16 overflowed).
    const std::uint32_t y0 = s->height / 32;
    if (x0 + panel_w > s->width || y0 + row_h * rows > s->height)
        return 0;
    static const char* const kLabels[] = {
        "MULTIPLIER", "MODE", "FPS TARGET", "DYN RES",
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
    // Label left, value text right, percent bar as a thin
    // strip along the row bottom. The value is the point:
    // a bar alone cannot tell PERF from BALANCED, OFF from
    // AUTO, or 30 from UNLOCKED. Font scale follows the row
    // height (the old fixed scale 2 was 6x10 px glyphs on a
    // 2160p panel), shrunk until the longest label and the
    // longest value ("MINIMAL WHITE") both fit their areas.
    const std::uint32_t label_w = panel_w * 52 / 100;
    const std::uint32_t value_w = panel_w - label_w - 8;
    std::uint32_t scale = row_h / 14;
    if (scale < 1) scale = 1;
    if (scale > 8) scale = 8;
    while (scale > 1 &&
           (overlay_text_width("BUBBLE STYLE", scale) > label_w ||
            overlay_text_width("MINIMAL WHITE", scale) > value_w ||
            5 * scale > row_h))
        --scale;
    const std::uint32_t bar_h = row_h >= 12 ? 3 : 1;
    const MenuTheme theme = valid_theme(menu.pending.menu_theme);
    const MenuPalette pal = menu_palette(theme);
    const std::uint32_t weave_cell = row_h / 8 >= 2 ? row_h / 8 : 2;
    const std::uint32_t accent_w = panel_w / 80 >= 2 ? panel_w / 80 : 2;
    auto panel_pixel = [&](std::uint32_t x, std::uint32_t y) {
        if (pal.carbon_weave &&
            ((x / weave_cell + y / weave_cell) % 2 == 0))
            return pal.weave;
        return pal.panel;
    };
    std::uint32_t written = 0;
    if (menu.themes_open) {
        // Themes submenu: header + the 10 themes, each row
        // previewing its own palette (swatch + accent), the
        // cursor row in the previewed theme, "ACTIVE" on the
        // saved theme. Panel frame uses the preview palette.
        const std::uint32_t theme_rows =
            static_cast<std::uint32_t>(MenuTheme::count);
        const std::uint32_t total_rows = theme_rows + 1;
        for (std::uint32_t r = 0; r < total_rows; ++r) {
            const std::uint32_t row_y = y0 + r * row_h;
            const bool header = r == 0;
            const auto row_theme = static_cast<MenuTheme>(
                header ? 0 : r - 1);
            const MenuPalette row_pal =
                header ? pal : menu_palette(row_theme);
            const bool cursor =
                !header && (r - 1) == menu.theme_cursor;
            for (std::uint32_t y = row_y; y < row_y + row_h; ++y)
                for (std::uint32_t x = x0; x < x0 + panel_w; ++x) {
                    Rgba px = cursor ? pal.selected
                                     : panel_pixel(x, y);
                    if (x < x0 + accent_w)
                        px = cursor ? pal.accent : row_pal.accent;
                    // Swatch of this theme's selected color.
                    if (!header && x >= x0 + label_w + 4 &&
                        x < x0 + label_w + 4 + value_w / 3 &&
                        y >= row_y + row_h / 4 &&
                        y < row_y + row_h - row_h / 4)
                        px = row_pal.selected;
                    put(s, x, y, px.r, px.g, px.b);
                    ++written;
                }
            if (5 * scale > row_h) continue;
            const std::uint32_t text_y =
                row_y + (row_h - 5 * scale) / 2;
            if (header) {
                overlay_text_rasterize(s, x0 + accent_w + 4,
                                       text_y, scale, "THEMES",
                                       pal.accent.r, pal.accent.g,
                                       pal.accent.b);
                continue;
            }
            TitleRenderConfig probe = menu.pending;
            probe.menu_theme = row_theme;
            char name[24];
            if (render_menu_row_value_text(
                    probe, RenderMenuRow::themes, name,
                    sizeof(name)) &&
                overlay_text_width(name, scale) <= label_w)
                overlay_text_rasterize(
                    s, x0 + accent_w + 4, text_y, scale, name,
                    cursor ? pal.text.r : pal.muted.r,
                    cursor ? pal.text.g : pal.muted.g,
                    cursor ? pal.text.b : pal.muted.b);
            if (row_theme == menu.saved.menu_theme) {
                const std::uint32_t tw =
                    overlay_text_width("ACTIVE", scale);
                if (tw <= value_w)
                    overlay_text_rasterize(
                        s, x0 + panel_w - 4 - tw, text_y, scale,
                        "ACTIVE", pal.accent.r, pal.accent.g,
                        pal.accent.b);
            }
        }
        return written;
    }
    for (std::uint32_t r = 0; r < rows; ++r) {
        const bool selected =
            r == static_cast<std::uint32_t>(menu.row);
        const auto row = static_cast<RenderMenuRow>(r);
        const std::uint32_t pct =
            row_value_percent_clamped(menu.pending, row);
        const std::uint32_t bar_w = value_w * pct / 100;
        const std::uint32_t row_y = y0 + r * row_h;
        for (std::uint32_t y = row_y; y < row_y + row_h; ++y)
            for (std::uint32_t x = x0; x < x0 + panel_w; ++x) {
                const bool in_bar =
                    x >= x0 + label_w + 4 &&
                    x < x0 + label_w + 4 + bar_w &&
                    y >= row_y + row_h - bar_h - 1 &&
                    y < row_y + row_h - 1;
                Rgba px = selected ? pal.selected
                                   : panel_pixel(x, y);
                if (in_bar) px = pal.accent;
                if (selected && x < x0 + accent_w) px = pal.accent;
                put(s, x, y, px.r, px.g, px.b);
                ++written;
            }
        if (5 * scale > row_h) continue;
        const std::uint32_t text_y =
            row_y + (row_h - 5 * scale) / 2;
        if (overlay_text_width(kLabels[r], scale) <= label_w)
            overlay_text_rasterize(
                s, x0 + accent_w + 4, text_y, scale, kLabels[r],
                selected ? pal.text.r : pal.muted.r,
                selected ? pal.text.g : pal.muted.g,
                selected ? pal.text.b : pal.muted.b);
        char value[24];
        if (render_menu_row_value_text(menu.pending, row, value,
                                       sizeof(value))) {
            const std::uint32_t text_w =
                overlay_text_width(value, scale);
            if (text_w <= value_w)
                overlay_text_rasterize(
                    s, x0 + panel_w - 4 - text_w, text_y, scale,
                    value, selected ? pal.accent.r : pal.text.r,
                    selected ? pal.accent.g : pal.text.g,
                    selected ? pal.accent.b : pal.text.b);
        }
    }
    return written;
}
}  // namespace pne::gcn8
