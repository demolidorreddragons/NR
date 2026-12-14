#include "fps_bubble_raster.h"
#include <cstddef>

namespace pne::gcn8 {
namespace {
void put(Rgba8Staging* s, std::uint32_t x, std::uint32_t y,
         std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    std::uint8_t* p = s->pixels +
        static_cast<std::size_t>(y) * s->stride_bytes +
        static_cast<std::size_t>(x) * 4;
    p[0]=r; p[1]=g; p[2]=b; p[3]=255;
}
void put_rgba(Rgba8Staging* s, std::uint32_t x, std::uint32_t y,
              std::uint8_t r, std::uint8_t g, std::uint8_t b,
              std::uint8_t a) {
    std::uint8_t* p = s->pixels +
        static_cast<std::size_t>(y) * s->stride_bytes +
        static_cast<std::size_t>(x) * 4;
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
           static_cast<std::uint64_t>(s->stride_bytes) >=
               static_cast<std::uint64_t>(s->width) * 4;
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
    std::uint64_t n = 0;
    while (text[n]) ++n;
    const std::uint64_t w = n ? n * 4 * scale - scale : 0;
    return w > 0xffffffffull ? 0xffffffffu
                              : static_cast<std::uint32_t>(w);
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
        const std::uint64_t gx =
            static_cast<std::uint64_t>(x) +
            static_cast<std::uint64_t>(i) * 4 * scale;
        for (int row = 0; row < 5; ++row)
            for (int col = 0; col < 3; ++col) {
                if (!(rows[row] & (1 << (2 - col)))) continue;
                for (std::uint32_t sy = 0; sy < scale; ++sy)
                    for (std::uint32_t sx = 0; sx < scale; ++sx) {
                        const std::uint64_t px =
                            gx + (std::uint64_t)col * scale + sx;
                        const std::uint64_t py =
                            static_cast<std::uint64_t>(y) +
                            (std::uint64_t)row * scale + sy;
                        if (px < s->width && py < s->height) {
                            put(s, static_cast<std::uint32_t>(px),
                                static_cast<std::uint32_t>(py),
                                r, g, b);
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
                        const std::uint64_t px =
                            static_cast<std::uint64_t>(x) + skew +
                            static_cast<std::uint64_t>(i) * 4 *
                                scale +
                            static_cast<std::uint64_t>(col) *
                                scale +
                            sx;
                        const std::uint64_t py =
                            static_cast<std::uint64_t>(y) +
                            static_cast<std::uint64_t>(row) *
                                scale +
                            sy;
                        if (px < s->width && py < s->height)
                            put_rgba(
                                s, static_cast<std::uint32_t>(px),
                                static_cast<std::uint32_t>(py),
                                color.r, color.g, color.b,
                                color.a);
                    }
            }
        }
    }
}
}  // namespace

std::uint32_t fps_bubble_rasterize(const FpsOverlay& o,
                                   Rgba8Staging* s) noexcept {
    if (!o.visible || !staging_valid(s)) return 0;
    const std::uint64_t margin64 =
        static_cast<std::uint64_t>(s->height) *
        o.margin_permille / 1000;
    std::uint64_t d64 = static_cast<std::uint64_t>(s->height) *
                        o.diameter_permille / 1000;
    if (d64 < 8) d64 = 8;
    if (margin64 + d64 > s->width ||
        margin64 + d64 > s->height)
        return 0;
    const std::uint32_t margin =
        static_cast<std::uint32_t>(margin64);
    const std::uint32_t d = static_cast<std::uint32_t>(d64);
    // Half-pixel centre (doubled coordinates): with an
    // integer centre at margin+d/2 an even diameter clips
    // the right/bottom rim column, so the circle sat half
    // a pixel left/up inside its d x d box.
    const std::int64_t cx2 = 2 * (std::int64_t)margin + d;
    const std::int64_t cy2 = cx2;
    const std::int64_t rad2 = (std::int64_t)d;  // 2*radius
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
            const std::int64_t dx2 = 2 * (std::int64_t)x - cx2;
            const std::int64_t dy2 = 2 * (std::int64_t)y - cy2;
            const std::int64_t dist2 = dx2 * dx2 + dy2 * dy2;
            if (dist2 > rad2 * rad2) continue;
            std::int64_t inner2 =
                rad2 - 2 * (std::int64_t)border;
            if (inner2 < 0) inner2 = 0;
            const bool rim = dist2 > inner2 * inner2;
            const std::uint32_t vnum = y - margin;
            Rgba px{16, 16, 20, 255};
            switch (style) {
                case BubbleStyle::deep_lens:
                case BubbleStyle::inclined: {
                    px = Rgba{190, 225, 255, 34};
                    // Lens highlight, upper-left.
                    if (dx2 + dy2 < -rad2 * 3 / 5)
                        px = Rgba{255, 255, 255, 92};
                    // Deeper lower rim of the lens.
                    if (dy2 > rad2 * 3 / 5)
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
                    const std::int64_t ring2 = rad2 * 3 / 4;
                    std::int64_t ring_in2 =
                        ring2 - 2 * (std::int64_t)border;
                    if (ring_in2 < 0) ring_in2 = 0;
                    if (rim || (dist2 <= ring2 * ring2 &&
                                dist2 > ring_in2 * ring_in2))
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
                    std::int64_t ring_in2 =
                        inner2 - 2 * (std::int64_t)border;
                    if (ring_in2 < 0) ring_in2 = 0;
                    if (rim) px = Rgba{255, 255, 255, 245};
                    else if (dist2 > ring_in2 * ring_in2)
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
        case RenderMenuRow::color_temperature: {
            std::int32_t v = c.color_temperature;
            if (v < -100) v = -100;
            if (v > 100) v = 100;
            return static_cast<std::uint32_t>(v + 100) / 2;
        }
        case RenderMenuRow::image_enhance_preset: return 0;  // action row
        case RenderMenuRow::fps_counter: return c.fps_counter ? 100 : 0;
        case RenderMenuRow::frame_prediction:
            return c.frame_prediction ? 100 : 0;
        case RenderMenuRow::frame_generator:
            return static_cast<std::uint32_t>(c.frame_generator) * 50;
        case RenderMenuRow::temperature_display:
            return c.temperature_display ? 100 : 0;
        case RenderMenuRow::temperature_alert: {
            std::int32_t v = c.temperature_alert_c;
            if (v < kTemperatureAlertMinC)
                v = kTemperatureAlertMinC;
            if (v > kTemperatureAlertMaxC)
                v = kTemperatureAlertMaxC;
            return static_cast<std::uint32_t>(
                (v - kTemperatureAlertMinC) * 100 /
                (kTemperatureAlertMaxC -
                 kTemperatureAlertMinC));
        }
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
// panel (smooth single color, no checker/weave in any
// theme -- Deniz order 2026-12-13), selected row,
// accent (bar/frame/value), text, muted text. Apple Glass,
// PS5 Clean and Minimal White are the light themes (dark
// text); the rest are dark panels with light text, each
// accent matching its name.
struct MenuPalette {
    Rgba panel, selected, accent, text, muted;
};
MenuPalette menu_palette(MenuTheme theme) noexcept {
    switch (theme) {
        case MenuTheme::apple_glass:  // frosted light glass
            return {{222, 230, 240, 210},
                    {190, 214, 242, 235}, {0, 122, 255, 255},
                    {28, 28, 30, 255}, {92, 102, 116, 255}};
        case MenuTheme::ps5_clean:  // clean white, PS blue
            return {{245, 247, 250, 210},
                    {214, 229, 250, 235}, {0, 112, 204, 255},
                    {17, 24, 39, 255}, {100, 116, 139, 255}};
        case MenuTheme::neon_jelly:  // purple jelly, pink neon
            return {{28, 8, 42, 210},
                    {92, 30, 140, 235}, {255, 45, 149, 255},
                    {253, 244, 255, 255}, {216, 180, 254, 255}};
        case MenuTheme::carbon_pro:  // smooth panel
            // Smooth translucent graphite, no checker/weave
            // pattern (Deniz order 2026-12-13): single panel
            // color at alpha 210, selected row alpha 235.
            return {{16, 18, 24, 210},
                    {34, 42, 54, 235}, {45, 212, 191, 255},
                    {245, 247, 250, 255}, {148, 163, 184, 255}};
        case MenuTheme::aurora:  // northern-lights green
            return {{4, 34, 34, 210},
                    {16, 86, 66, 235}, {110, 231, 160, 255},
                    {240, 253, 244, 255}, {150, 220, 190, 255}};
        case MenuTheme::minimal_white:  // default, light card
            // Smooth light panel, more translucent than the
            // other themes (Deniz order 2026-12-13): panel
            // alpha 175, selected row alpha 205, dark text.
            return {{238, 242, 247, 175},
                    {214, 221, 231, 205}, {17, 24, 39, 255},
                    {17, 24, 39, 255}, {100, 110, 124, 255}};
        case MenuTheme::cyber_hud:  // black HUD, cyan lines
            return {{2, 14, 18, 210},
                    {8, 52, 64, 235}, {0, 255, 255, 255},
                    {207, 250, 254, 255}, {103, 232, 249, 255}};
        case MenuTheme::sunset:  // warm dusk orange
            return {{42, 18, 16, 210},
                    {124, 45, 18, 235}, {251, 146, 60, 255},
                    {255, 247, 237, 255}, {253, 186, 116, 255}};
        case MenuTheme::deep_lens:  // deep blue glass lens
            return {{8, 22, 52, 210},
                    {30, 62, 126, 235}, {125, 211, 252, 255},
                    {240, 249, 255, 255}, {147, 197, 253, 255}};
        case MenuTheme::goldhen_dark:  // black and gold
            return {{18, 15, 8, 210},
                    {74, 58, 18, 235}, {251, 191, 36, 255},
                    {255, 251, 235, 255}, {217, 199, 160, 255}};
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
    if (!out || width < 320 || height < 240 ||
        width > 16384 || height > 16384)
        return false;
    const std::uint32_t unit = height >= 1800 ? 2 : 1;
    // Left-side panel (Deniz spec 2026-12-13): translucent
    // smooth card anchored to the left edge, game visible
    // right. 652x950 at 1920x1080, capped 960x1440 above.
    std::uint32_t panel_w = width * 340 / 1000;
    if (panel_w > 960) panel_w = 960;
    if (panel_w < 300) panel_w = 300;
    if (panel_w > width) panel_w = width;
    std::uint32_t panel_h = height * 88 / 100;
    if (panel_h > 1440) panel_h = 1440;
    if (panel_h > height) panel_h = height;
    std::uint32_t header_h = height * 84 / 1080;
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
// Proportional bitmap font for menu text: Noto Sans
// Regular only (font option 01, Deniz order 2026-12-13 --
// no bold anywhere, mixed case like the Minimal White
// reference card), 24 rows tall, per-character advance in
// glyph units. Bit 23 = leftmost pixel. Regenerate with
// tools/gen_menu_font.py; the 3x5 overlay font stays for
// the bubble digits only.
struct MenuGlyph {
    char c;
    std::uint8_t advance;
    std::uint64_t rows[48];
};
constexpr MenuGlyph kMenuFont[] = {
    // BEGIN GENERATED MENU FONT (tools/gen_menu_font.py)
    {'A', 22, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x3000000000,0x7800000000,0x7800000000,0xfc00000000,0xfc00000000,0xee00000000,0x1ce00000000,0x1ce00000000,0x3cf00000000,0x38700000000,0x38700000000,0x78380000000,0x70380000000,0xf03c0000000,0xe01c0000000,0xfffc0000000,0x1fffe0000000,0x1fffe0000000,0x1c00f0000000,0x3c00f0000000,0x380070000000,0x780078000000,0x700038000000,0x700038000000,0xf0003c000000,0xe0001c000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'B', 23, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xffc00000000,0x1fffc0000000,0x1fffe0000000,0x1e01f0000000,0x1e00f0000000,0x1e0070000000,0x1e0070000000,0x1e0070000000,0x1e0070000000,0x1e00f0000000,0x1e03e0000000,0x1fff80000000,0x1fff80000000,0x1fffe0000000,0x1e00f0000000,0x1e0078000000,0x1e0078000000,0x1e0038000000,0x1e0038000000,0x1e0038000000,0x1e0078000000,0x1e00f8000000,0x1e03f0000000,0x1fffe0000000,0x1fffc0000000,0xffc00000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'C', 22, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x3fe0000000,0xfff8000000,0x3fff0000000,0x7c030000000,0xf8000000000,0xf0000000000,0x1e0000000000,0x1c0000000000,0x1c0000000000,0x3c0000000000,0x3c0000000000,0x3c0000000000,0x3c0000000000,0x3c0000000000,0x3c0000000000,0x3c0000000000,0x3c0000000000,0x1c0000000000,0x1e0000000000,0x1e0000000000,0xf0000000000,0xf8000000000,0x7c030000000,0x3fff0000000,0x1fff0000000,0x3fc0000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'D', 25, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1ffc00000000,0x1fff80000000,0x1fffe0000000,0x1e03f0000000,0x1e00f8000000,0x1e0078000000,0x1e003c000000,0x1e001c000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e000e000000,0x1e000e000000,0x1e000e000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e001c000000,0x1e003c000000,0x1e003c000000,0x1e0078000000,0x1c01f0000000,0x1e07e0000000,0x1fffc0000000,0x1fff00000000,0xff000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'E', 19, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1fff80000000,0x1fff80000000,0x1fff80000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1fff80000000,0x1fff80000000,0x1fff00000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1fff80000000,0x1fff80000000,0xfff80000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'F', 18, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1fff80000000,0x1fff80000000,0x1fff80000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1fff80000000,0x1fff80000000,0x1fff00000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0xc0000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'G', 25, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x3ff0000000,0xfffc000000,0x3fffc000000,0x7c018000000,0x78000000000,0xf0000000000,0x1e0000000000,0x1c0000000000,0x1c0000000000,0x3c0000000000,0x3c0000000000,0x380000000000,0x3803fe000000,0x3803fe000000,0x3803fe000000,0x3c001e000000,0x3c001e000000,0x1c001e000000,0x1c001e000000,0x1e001e000000,0xf001e000000,0xf801e000000,0x7e01e000000,0x3fffe000000,0xfffc000000,0x3fe0000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'H', 26, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xc000c000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1ffffe000000,0x1ffffe000000,0x1ffffe000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0x1e001e000000,0xc000c000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'I', 12, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x3fc000000000,0x7fe000000000,0x3fc000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0xf0000000000,0x3fc000000000,0x7fe000000000,0x3fc000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'J', 9, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x3c0000000000,0xf80000000000,0xf00000000000,0xe00000000000,0x0,0x0,0x0,0x0}},
    {'K', 21, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1c0070000000,0x1e00f0000000,0x1c01e0000000,0x1c03c0000000,0x1c0380000000,0x1c0700000000,0x1c0f00000000,0x1c1e00000000,0x1c3c00000000,0x1e7800000000,0x1ef000000000,0x1ce000000000,0x1ff000000000,0x1ff800000000,0x1f7800000000,0x1e3c00000000,0x1c1e00000000,0x1e0f00000000,0x1c0f00000000,0x1c0780000000,0x1c03c0000000,0x1c01c0000000,0x1c01e0000000,0x1c00f0000000,0x1e0078000000,0xc0038000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'L', 18, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1c0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1fff80000000,0x1fff80000000,0x1fff80000000,0xfff80000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'M', 32, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xf0000f00000,0x1f8001f80000,0x1f8001f80000,0x1f8001f80000,0x1fc003f80000,0x1dc003f80000,0x1de007b80000,0x1ce007780000,0x1ce007780000,0x1cf00e780000,0x1c700e780000,0x1c700e780000,0x1c781c780000,0x1c381c780000,0x1c3c3c780000,0x1c1c38780000,0x1c1c38780000,0x1c1e70780000,0x1c0e70780000,0x1c0e70780000,0x1c07e0780000,0x1c07e0780000,0x1c07c0780000,0x1c03c0780000,0x1c03c0780000,0xc0180300000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'N', 27, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xe0006000000,0x1f000f000000,0x1f800f000000,0x1f800f000000,0x1fc00f000000,0x1fe00f000000,0x1de00f000000,0x1cf00f000000,0x1c780f000000,0x1c780f000000,0x1c3c0f000000,0x1c1e0f000000,0x1c1e0f000000,0x1c0f0f000000,0x1c0f8f000000,0x1c078f000000,0x1c03cf000000,0x1c03c7000000,0x1c01e7000000,0x1c00f7000000,0x1c00ff000000,0x1c007f000000,0x1c003f000000,0x1c003f000000,0x1e001f000000,0xc000e000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'O', 27, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x7fc0000000,0x1fff0000000,0x3fff8000000,0x7c07c000000,0xf001e000000,0xe000e000000,0x1e000f000000,0x1c0007000000,0x3c0007000000,0x3c0007800000,0x3c0007800000,0x3c0007800000,0x3c0007800000,0x3c0007800000,0x3c0007800000,0x3c0007800000,0x3c0007800000,0x1c0007000000,0x1c0007000000,0x1e000f000000,0xf000e000000,0xf001e000000,0x7c07c000000,0x3fff8000000,0x1ffe0000000,0x3f80000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'P', 21, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1ff800000000,0x1fff00000000,0x1fff80000000,0x1e07c0000000,0x1e01e0000000,0x1e01e0000000,0x1e00e0000000,0x1e00e0000000,0x1e00e0000000,0x1e00e0000000,0x1e01e0000000,0x1e01c0000000,0x1e07c0000000,0x1fff80000000,0x1ffe00000000,0x1ff000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0xc0000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'Q', 27, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x7fc0000000,0x1fff0000000,0x3fff8000000,0x7c07c000000,0xf001e000000,0xe000e000000,0x1e000f000000,0x1c0007000000,0x3c0007000000,0x3c0007800000,0x3c0007800000,0x3c0007800000,0x3c0007800000,0x3c0007800000,0x3c0007800000,0x3c0007800000,0x3c0007800000,0x1c0007000000,0x1c0007000000,0x1e000f000000,0xf000e000000,0xf001e000000,0x7c07c000000,0x3fff8000000,0x1fff0000000,0x3fc0000000,0x1e0000000,0xf0000000,0x78000000,0x7c000000,0x3e000000,0x1e000000,0x0,0x0,0x0,0x0}},
    {'R', 22, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xff800000000,0x1fff00000000,0x1fffc0000000,0x1e07e0000000,0x1e01e0000000,0x1e00e0000000,0x1e00f0000000,0x1e00f0000000,0x1e00f0000000,0x1e00e0000000,0x1e01e0000000,0x1e03c0000000,0x1fff80000000,0x1fff00000000,0x1ffe00000000,0x1e0e00000000,0x1e0f00000000,0x1e0780000000,0x1e0380000000,0x1e03c0000000,0x1e01c0000000,0x1e01e0000000,0x1e00f0000000,0x1e00f0000000,0x1e0078000000,0xc0038000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'S', 19, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x3fe00000000,0xfff80000000,0x1fff00000000,0x1e0300000000,0x3c0000000000,0x380000000000,0x380000000000,0x380000000000,0x3c0000000000,0x1e0000000000,0x1f8000000000,0xfe000000000,0x7f800000000,0x1fe00000000,0x3f00000000,0xf80000000,0x780000000,0x380000000,0x380000000,0x380000000,0x380000000,0x780000000,0x300f00000000,0x3fff00000000,0x3ffc00000000,0xff000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'T', 19, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xffffe0000000,0xffffe0000000,0xffffe0000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0xe000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'U', 25, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1c001c000000,0x1e003c000000,0xe0038000000,0xf0078000000,0x780f0000000,0x3ffe0000000,0x1ffc0000000,0x7f00000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'V', 21, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xe00038000000,0xf00078000000,0x700070000000,0x7000f0000000,0x7800e0000000,0x3800e0000000,0x3c01e0000000,0x3c01c0000000,0x1c01c0000000,0x1e03c0000000,0x1e0380000000,0xe0380000000,0xf0780000000,0x70700000000,0x70700000000,0x78f00000000,0x38e00000000,0x38e00000000,0x3de00000000,0x1dc00000000,0x1dc00000000,0x1f800000000,0xf800000000,0xf800000000,0xf000000000,0x7000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'W', 32, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x7003800e0000,0x7003c00f0000,0x7003c00e0000,0x7807e00e0000,0x7807e01e0000,0x3807e01c0000,0x380fe01c0000,0x3c0e701c0000,0x3c0e703c0000,0x1c0e70380000,0x1c1c78380000,0x1e1c38380000,0x1e1c38780000,0xe3c3c700000,0xe381c700000,0xf381c700000,0x7381cf00000,0x7701ee00000,0x7700ee00000,0x7700ee00000,0x3f00fc00000,0x3e007c00000,0x3e007c00000,0x3e007c00000,0x1c003800000,0x1c003800000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'X', 20, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x7000e0000000,0x7801e0000000,0x3801c0000000,0x1c03c0000000,0x1e0380000000,0xe0700000000,0xf0f00000000,0x70e00000000,0x39c00000000,0x3dc00000000,0x1f800000000,0xf000000000,0xf000000000,0xf800000000,0x1f800000000,0x3fc00000000,0x39c00000000,0x70e00000000,0xf0f00000000,0xe0700000000,0x1e0780000000,0x1c03c0000000,0x3801c0000000,0x7801e0000000,0x7000f0000000,0x600070000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'Y', 20, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xf00070000000,0xf000f0000000,0x7801e0000000,0x3801e0000000,0x3c03c0000000,0x1c0380000000,0x1e0780000000,0xe0700000000,0xf0f00000000,0x70e00000000,0x79e00000000,0x3dc00000000,0x3fc00000000,0x1f800000000,0xf000000000,0xf000000000,0xf000000000,0xf000000000,0xf000000000,0xf000000000,0xf000000000,0xf000000000,0xf000000000,0xf000000000,0xf000000000,0x6000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'Z', 20, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x3fffc0000000,0x3fffc0000000,0x3fffc0000000,0x3c0000000,0x380000000,0x780000000,0xf00000000,0xe00000000,0x1e00000000,0x3c00000000,0x3800000000,0x7800000000,0xf000000000,0xe000000000,0x1e000000000,0x3c000000000,0x38000000000,0x78000000000,0xf0000000000,0xe0000000000,0x1e0000000000,0x3c0000000000,0x3fffc0000000,0x7fffe0000000,0x7fffe0000000,0x3fffc0000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'a', 20, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1f800000000,0xffe00000000,0xfff00000000,0xe0780000000,0x780000000,0x380000000,0x380000000,0x380000000,0x1ff80000000,0xfff80000000,0x1fc780000000,0x3c0380000000,0x380380000000,0x380380000000,0x380780000000,0x380780000000,0x3c1f80000000,0x3ffb80000000,0x1ff380000000,0x7e180000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'b', 21, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x180000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c7c00000000,0x1dff00000000,0x1fff80000000,0x1f03c0000000,0x1e01c0000000,0x1e01e0000000,0x1c00e0000000,0x1c00e0000000,0x1c00e0000000,0x1c00e0000000,0x1c00e0000000,0x1c00e0000000,0x1c00e0000000,0x1c00e0000000,0x1e01e0000000,0x1e01c0000000,0x1f03c0000000,0x1fff80000000,0x19ff00000000,0x187c00000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'c', 17, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xfc00000000,0x3ff00000000,0xffe00000000,0xf0200000000,0x1e0000000000,0x1c0000000000,0x3c0000000000,0x3c0000000000,0x380000000000,0x380000000000,0x380000000000,0x380000000000,0x380000000000,0x3c0000000000,0x1c0000000000,0x1e0000000000,0xf0300000000,0xfff00000000,0x3ff00000000,0xfc00000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'d', 21, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xc0000000,0x1c0000000,0x1c0000000,0x1c0000000,0x1c0000000,0x1c0000000,0x1c0000000,0x1c0000000,0x1f1c0000000,0x7fdc0000000,0xfffc0000000,0x1f07c0000000,0x1e03c0000000,0x3c03c0000000,0x3c01c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3c03c0000000,0x1c03c0000000,0x1e07c0000000,0xfffc0000000,0x7fdc0000000,0x1f0c0000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'e', 20, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xf800000000,0x3fe00000000,0xfff00000000,0xf0780000000,0x1e0380000000,0x1c03c0000000,0x3c01c0000000,0x3801c0000000,0x3fffc0000000,0x3fffc0000000,0x3fffc0000000,0x380000000000,0x380000000000,0x3c0000000000,0x1c0000000000,0x1e0000000000,0xf0080000000,0x7ffc0000000,0x3ff80000000,0xfe00000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'f', 12, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x6000000000,0x3f000000000,0x7f000000000,0xf8000000000,0xf0000000000,0xe0000000000,0xe0000000000,0xe0000000000,0x1fe000000000,0x7ff000000000,0xfff000000000,0xe0000000000,0xe0000000000,0xe0000000000,0xe0000000000,0xe0000000000,0xe0000000000,0xe0000000000,0xe0000000000,0xe0000000000,0xe0000000000,0xe0000000000,0xe0000000000,0xe0000000000,0xe0000000000,0xe0000000000,0xe0000000000,0xc0000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'g', 21, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1f0c0000000,0x7fdc0000000,0xfffc0000000,0x1f07c0000000,0x1c03c0000000,0x3c03c0000000,0x3c01c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3c01c0000000,0x3c03c0000000,0x1c03c0000000,0x1f07c0000000,0xfffc0000000,0x7fdc0000000,0x1f1c0000000,0x1c0000000,0x1c0000000,0x1c0000000,0x3c0000000,0x180780000000,0x1fff00000000,0x1ffe00000000,0x3f800000000,0x0,0x0}},
    {'h', 21, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x180000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c7e00000000,0x1dff00000000,0x1fff80000000,0x1f03c0000000,0x1e01c0000000,0x1e01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1800c0000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'i', 9, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x180000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x0,0x0,0x0,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'j', 9, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x180000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x0,0x0,0x0,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x3c0000000000,0xf80000000000,0xf80000000000,0xe00000000000,0x0,0x0}},
    {'k', 19, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c01c0000000,0x1c03c0000000,0x1c0780000000,0x1c0f00000000,0x1c1e00000000,0x1c3c00000000,0x1c7800000000,0x1cf000000000,0x1de000000000,0x1fe000000000,0x1ff000000000,0x1f7800000000,0x1e3800000000,0x1c3c00000000,0x1c1e00000000,0x1c0f00000000,0x1c0780000000,0x1c0780000000,0x1c03c0000000,0x1c01c0000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'l', 9, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'m', 33, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x187c07c00000,0x1dff1ff00000,0x1fffbff80000,0x1f07f07c0000,0x1e03e03c0000,0x1e01e01c0000,0x1e01c01c0000,0x1c01c01c0000,0x1c01c01c0000,0x1c01c01c0000,0x1c01c01c0000,0x1c01c01c0000,0x1c01c01c0000,0x1c01c01c0000,0x1c01c01c0000,0x1c01c01c0000,0x1c01c01c0000,0x1c01c01c0000,0x1c01c01c0000,0x1c01c01c0000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'n', 21, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x187e00000000,0x1dff00000000,0x1fff80000000,0x1f03c0000000,0x1e01c0000000,0x1e01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1800c0000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'o', 21, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xf800000000,0x3fe00000000,0xfff80000000,0xf0780000000,0x1e03c0000000,0x3c01e0000000,0x3c01e0000000,0x3800e0000000,0x3800e0000000,0x3800e0000000,0x3800e0000000,0x3800e0000000,0x3800e0000000,0x3c01e0000000,0x1c01e0000000,0x1e03c0000000,0xf0780000000,0xfff80000000,0x3fe00000000,0xf800000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'p', 21, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x187c00000000,0x1dff00000000,0x1fff80000000,0x1f07c0000000,0x1e01c0000000,0x1e01e0000000,0x1c01e0000000,0x1c00e0000000,0x1c00e0000000,0x1c00e0000000,0x1c00e0000000,0x1c00e0000000,0x1c00e0000000,0x1c01e0000000,0x1e01e0000000,0x1e03c0000000,0x1f07c0000000,0x1fff80000000,0x1dff00000000,0x1c7c00000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x0,0x0}},
    {'q', 21, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1f0c0000000,0x7fdc0000000,0xfffc0000000,0x1f07c0000000,0x1c03c0000000,0x3c03c0000000,0x3c01c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3c01c0000000,0x3c03c0000000,0x1c03c0000000,0x1f07c0000000,0xfffc0000000,0x7fdc0000000,0x1f1c0000000,0x1c0000000,0x1c0000000,0x1c0000000,0x1c0000000,0x1c0000000,0x1c0000000,0x1c0000000,0x1c0000000,0x0,0x0}},
    {'r', 15, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x183c00000000,0x1cfc00000000,0x1dfc00000000,0x1fc000000000,0x1f0000000000,0x1f0000000000,0x1e0000000000,0x1e0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'s', 17, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x3f000000000,0xffe00000000,0x1ffe00000000,0x3c0c00000000,0x380000000000,0x380000000000,0x3c0000000000,0x3e0000000000,0x1fc000000000,0x7f000000000,0x1fc00000000,0x7e00000000,0x1e00000000,0xe00000000,0xe00000000,0xe00000000,0x301e00000000,0x3ffc00000000,0x3ff800000000,0xfe000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'t', 13, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xc0000000000,0xe0000000000,0xe0000000000,0x1c0000000000,0x1ff000000000,0x7ff000000000,0xfff000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0x1e0000000000,0xf0000000000,0xff000000000,0x7f000000000,0x3f000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'u', 21, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1800c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c01c0000000,0x1c03c0000000,0x1c03c0000000,0x1e07c0000000,0xfffc0000000,0x7fdc0000000,0x3f0c0000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'v', 18, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xe00180000000,0xf003c0000000,0x700380000000,0x700780000000,0x780780000000,0x380700000000,0x3c0f00000000,0x1c0e00000000,0x1c0e00000000,0x1e1e00000000,0xe1c00000000,0xe1c00000000,0xf3800000000,0x73800000000,0x73800000000,0x3f000000000,0x3f000000000,0x3f000000000,0x1e000000000,0x1c000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'w', 27, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x600e00c00000,0xf00f01e00000,0x701f01c00000,0x701f01c00000,0x781f81c00000,0x383b83c00000,0x383b83800000,0x383b83800000,0x3c79c3800000,0x1c71c7000000,0x1c71c7000000,0x1cf0e7000000,0x1ee0e7000000,0xee0ee000000,0xee0ee000000,0xfc07e000000,0x7c07e000000,0x7c07c000000,0x7803c000000,0x38038000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'x', 19, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x300180000000,0x780380000000,0x3c0780000000,0x1e0f00000000,0xe0e00000000,0xf1e00000000,0x7bc00000000,0x3f800000000,0x1f000000000,0x1f000000000,0x1f000000000,0x3f800000000,0x3f800000000,0x7bc00000000,0xf1e00000000,0x1e0e00000000,0x1c0700000000,0x3c0780000000,0x7803c0000000,0x7001c0000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'y', 18, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xe001c0000000,0xf003c0000000,0x700380000000,0x780780000000,0x380780000000,0x380700000000,0x3c0f00000000,0x1c0e00000000,0x1c0e00000000,0xe1e00000000,0xe1c00000000,0xf1c00000000,0x73c00000000,0x73800000000,0x3b800000000,0x3f000000000,0x3f000000000,0x1f000000000,0x1e000000000,0x1e000000000,0x1e000000000,0x1c000000000,0x3c000000000,0x38000000000,0x78000000000,0xff0000000000,0xfe0000000000,0x780000000000,0x0,0x0}},
    {'z', 16, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x3ffc00000000,0x3ffe00000000,0x3ffe00000000,0x1c00000000,0x3c00000000,0x7800000000,0x7000000000,0xe000000000,0x1e000000000,0x1c000000000,0x38000000000,0x78000000000,0x70000000000,0xe0000000000,0x1e0000000000,0x3c0000000000,0x380000000000,0x7ffe00000000,0x7ffe00000000,0x3ffc00000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'0', 20, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1f800000000,0x7fe00000000,0xfff00000000,0x1e0700000000,0x1c0780000000,0x1c0380000000,0x3c03c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3c03c0000000,0x1c0380000000,0x1e0780000000,0xf0f00000000,0xfff00000000,0x7fe00000000,0x1f800000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'1', 20, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x3000000000,0xf800000000,0x1f000000000,0x3f000000000,0x7f000000000,0x1f7000000000,0x1e7000000000,0x87000000000,0x7000000000,0x7000000000,0x7000000000,0x7000000000,0x7000000000,0x7000000000,0x7000000000,0x7000000000,0x7000000000,0x7000000000,0x7000000000,0x7000000000,0x7000000000,0x7000000000,0x7000000000,0x7000000000,0x7800000000,0x3000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'2', 20, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x3f800000000,0xffe00000000,0x1fff00000000,0x3c0f80000000,0x180780000000,0x380000000,0x380000000,0x380000000,0x380000000,0x780000000,0x700000000,0xf00000000,0xe00000000,0x1c00000000,0x3c00000000,0x7800000000,0xf000000000,0x1e000000000,0x3c000000000,0x78000000000,0xf0000000000,0x1e0000000000,0x3fffc0000000,0x3fffc0000000,0x3fffc0000000,0x3fffc0000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'3', 20, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x7f800000000,0x1ffe00000000,0x3fff00000000,0x3c0780000000,0x100780000000,0x380000000,0x380000000,0x380000000,0x780000000,0x700000000,0x1f00000000,0x7fc00000000,0x7f800000000,0x7ff00000000,0xf80000000,0x380000000,0x3c0000000,0x1c0000000,0x1c0000000,0x1c0000000,0x3c0000000,0x380000000,0x700f80000000,0x7fff00000000,0x3ffe00000000,0xff000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'4', 20, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xf00000000,0xf00000000,0x1f00000000,0x3f00000000,0x7f00000000,0x7700000000,0xe700000000,0x1e700000000,0x1c700000000,0x38700000000,0x70700000000,0x70700000000,0xe0700000000,0x1c0700000000,0x3c0700000000,0x380700000000,0x700700000000,0x7fffe0000000,0x7fffe0000000,0x7fffe0000000,0x700000000,0x700000000,0x700000000,0x700000000,0x700000000,0x600000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'5', 20, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xfff00000000,0xfff00000000,0x1fff00000000,0x1e0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1c0000000000,0x1ff800000000,0x1ffe00000000,0x1fff00000000,0xf80000000,0x3c0000000,0x3c0000000,0x1c0000000,0x1c0000000,0x1c0000000,0x1c0000000,0x3c0000000,0x780000000,0x300f80000000,0x3fff00000000,0x3ffc00000000,0x7f000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'6', 20, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x7f00000000,0x1ff80000000,0x3ff00000000,0x78000000000,0xf0000000000,0xe0000000000,0x1e0000000000,0x1c0000000000,0x3c0000000000,0x3c0000000000,0x38fe00000000,0x3bff00000000,0x3fff80000000,0x3e03c0000000,0x3c03c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3c01c0000000,0x1c01c0000000,0x1e03c0000000,0xf0780000000,0x7ff00000000,0x3fe00000000,0xf800000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'7', 20, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x3fffc0000000,0x7fffc0000000,0x7fffc0000000,0x3c0000000,0x3c0000000,0x380000000,0x780000000,0x700000000,0xf00000000,0xe00000000,0xe00000000,0x1c00000000,0x1c00000000,0x3c00000000,0x3800000000,0x7800000000,0x7000000000,0xf000000000,0xe000000000,0x1e000000000,0x1c000000000,0x3c000000000,0x3c000000000,0x38000000000,0x78000000000,0x70000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'8', 20, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x3fc00000000,0x7fe00000000,0xfff00000000,0x1e0780000000,0x1c0380000000,0x3c03c0000000,0x3c03c0000000,0x1c0380000000,0x1c0380000000,0x1e0700000000,0xf9e00000000,0x7fc00000000,0x3f800000000,0x7fe00000000,0xf1f00000000,0x1c0780000000,0x3c03c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3c03c0000000,0x3e0780000000,0x1fff80000000,0xffe00000000,0x1f800000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'9', 20, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x3f800000000,0x7fe00000000,0xfff00000000,0x1e0f00000000,0x3c0780000000,0x380380000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3801c0000000,0x3c03c0000000,0x1e07c0000000,0x1fffc0000000,0xffdc0000000,0x3f1c0000000,0x1c0000000,0x3c0000000,0x380000000,0x780000000,0x700000000,0xf00000000,0x3e00000000,0x1ffc00000000,0x1ff800000000,0xfc000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {' ', 9, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'-', 11, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x7fc000000000,0x7fc000000000,0x3f8000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'/', 13, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x3000000000,0x7000000000,0x7000000000,0xe000000000,0xe000000000,0xe000000000,0x1c000000000,0x1c000000000,0x3c000000000,0x38000000000,0x38000000000,0x78000000000,0x70000000000,0x70000000000,0xe0000000000,0xe0000000000,0xe0000000000,0x1c0000000000,0x1c0000000000,0x3c0000000000,0x380000000000,0x380000000000,0x780000000000,0x700000000000,0x700000000000,0x600000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'.', 9, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1c0000000000,0x3c0000000000,0x3e0000000000,0x3c0000000000,0x1c0000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {':', 9, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1c0000000000,0x3c0000000000,0x3e0000000000,0x3c0000000000,0x1c0000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x1c0000000000,0x3c0000000000,0x3e0000000000,0x3c0000000000,0x1c0000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'%', 29, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xf800c000000,0x1fc01c000000,0x1ce01c000000,0x386038000000,0x387038000000,0x307070000000,0x307060000000,0x3070e0000000,0x3071c0000000,0x3071c0000000,0x38738f000000,0x38739f800000,0x38e73fc00000,0x1fe770e00000,0xfce70e00000,0x70c70e00000,0x1c70600000,0x3870600000,0x3870600000,0x7070600000,0x7070e00000,0xe070e00000,0xe030e00000,0x1c03fc00000,0x1c01f800000,0x1800f000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'+', 20, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x6000000000,0x6000000000,0x6000000000,0x6000000000,0x6000000000,0x6000000000,0x6000000000,0xf000000000,0x3fffc0000000,0x3fffc0000000,0xf000000000,0x6000000000,0x6000000000,0x6000000000,0x6000000000,0x6000000000,0x6000000000,0x6000000000,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0}},
    {'(', 11, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x18000000000,0x38000000000,0x70000000000,0xf0000000000,0xe0000000000,0x1e0000000000,0x1e0000000000,0x1c0000000000,0x3c0000000000,0x3c0000000000,0x380000000000,0x380000000000,0x380000000000,0x780000000000,0x780000000000,0x780000000000,0x780000000000,0x780000000000,0x780000000000,0x380000000000,0x380000000000,0x380000000000,0x3c0000000000,0x3c0000000000,0x1c0000000000,0x1e0000000000,0xe0000000000,0xf0000000000,0x70000000000,0x78000000000,0x38000000000,0x0,0x0,0x0,0x0,0x0}},
    {')', 11, {0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x700000000000,0x380000000000,0x3c0000000000,0x1c0000000000,0xe0000000000,0xe0000000000,0xf0000000000,0x70000000000,0x78000000000,0x78000000000,0x38000000000,0x38000000000,0x38000000000,0x38000000000,0x3c000000000,0x3c000000000,0x3c000000000,0x3c000000000,0x38000000000,0x38000000000,0x38000000000,0x78000000000,0x78000000000,0x70000000000,0x70000000000,0xf0000000000,0xe0000000000,0x1e0000000000,0x1c0000000000,0x380000000000,0x780000000000,0x0,0x0,0x0,0x0,0x0}},
    // END GENERATED MENU FONT
};
const MenuGlyph& menu_glyph(char c) noexcept {
    for (const MenuGlyph& g : kMenuFont)
        if (g.c == c) return g;
    for (const MenuGlyph& g : kMenuFont)
        if (g.c == ' ') return g;
    return kMenuFont[0];
}
std::uint32_t menu_glyph_dest_w(const MenuGlyph& g,
                                std::uint32_t height) noexcept {
    const std::uint32_t w = g.advance * height / 48;
    return w ? w : 1;
}
std::uint32_t menu_text_width_h(const char* text,
                                std::uint32_t height) noexcept {
    std::uint32_t w = 0;
    for (std::uint32_t i = 0; text && text[i]; ++i)
        w += menu_glyph_dest_w(menu_glyph(text[i]), height);
    return w;
}
std::uint32_t menu_text_width(const char* text,
                              std::uint32_t height) noexcept {
    return menu_text_width_h(text, height);
}
void menu_text_h(Rgba8Staging* s, std::int32_t ox, std::int32_t oy,
                 std::uint32_t x, std::uint32_t y,
                 std::uint32_t height, const char* text,
                 Rgba color) noexcept {
    std::uint32_t gx = x;
    for (std::uint32_t i = 0; text && text[i]; ++i) {
        const MenuGlyph& g = menu_glyph(text[i]);
        const std::uint32_t dest_w =
            menu_glyph_dest_w(g, height);
        for (std::uint32_t dy = 0; dy < height; ++dy) {
            // Box sampling: a dest pixel is lit if any
            // source pixel under its footprint is lit, so
            // thin regular-weight stems survive downscale
            // (tab/footer text) instead of being skipped.
            const std::uint32_t row0 = dy * 48 / height;
            std::uint32_t row1 = (dy + 1) * 48 / height;
            if (row1 <= row0) row1 = row0 + 1;
            for (std::uint32_t dx = 0; dx < dest_w; ++dx) {
                const std::uint32_t col0 =
                    dx * g.advance / dest_w;
                std::uint32_t col1 =
                    (dx + 1) * g.advance / dest_w;
                if (col1 <= col0) col1 = col0 + 1;
                // Antialiased coverage: fraction of the
                // 48-row source footprint that is lit,
                // blended over the panel pixel, matching
                // the smooth lettering Deniz chose.
                std::uint32_t lit = 0, total = 0;
                for (std::uint32_t r = row0; r < row1; ++r)
                    for (std::uint32_t c = col0; c < col1; ++c) {
                        ++total;
                        if (g.rows[r] & (1ull << (47 - c)))
                            ++lit;
                    }
                if (!lit || !total) continue;
                const std::int64_t px =
                    static_cast<std::int64_t>(ox) + gx + dx;
                const std::int64_t py =
                    static_cast<std::int64_t>(oy) + y + dy;
                if (px < 0 || py < 0 ||
                    px >= static_cast<std::int64_t>(s->width) ||
                    py >= static_cast<std::int64_t>(s->height))
                    continue;
                std::uint8_t* dst = s->pixels +
                    static_cast<std::size_t>(py) *
                        s->stride_bytes +
                    static_cast<std::size_t>(px) * 4;
                // Source-over with coverage as the text
                // alpha, over a possibly translucent panel
                // pixel (alpha 175/210 in game, opaque in
                // the app). Blending RGB as if the panel
                // were opaque and only raising alpha
                // afterwards dimmed the glyph edge toward
                // the panel colour and left a panel halo
                // once the span draw blended over the game;
                // premultiplied math is exact for both.
                const std::uint32_t cov = lit * 255 / total;
                const std::uint32_t da = dst[3];
                const std::uint32_t out_a =
                    cov + da * (255 - cov) / 255;
                if (out_a == 0) continue;
                auto chan = [&](std::uint8_t sc,
                                std::uint8_t dc) {
                    const std::uint32_t premul =
                        sc * cov +
                        dc * da * (255 - cov) / 255;
                    std::uint32_t v = premul / out_a;
                    return static_cast<std::uint8_t>(
                        v > 255 ? 255 : v);
                };
                dst[0] = chan(color.r, dst[0]);
                dst[1] = chan(color.g, dst[1]);
                dst[2] = chan(color.b, dst[2]);
                dst[3] = static_cast<std::uint8_t>(out_a);
            }
        }
        gx += dest_w;
    }
}
void menu_text(Rgba8Staging* s, std::int32_t ox, std::int32_t oy,
               std::uint32_t x, std::uint32_t y,
               std::uint32_t height, const char* text,
               Rgba color) noexcept {
    menu_text_h(s, ox, oy, x, y, height, text, color);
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
        const std::int64_t px =
            static_cast<std::int64_t>(ox) + x;
        const std::int64_t py =
            static_cast<std::int64_t>(oy) + y;
        if (px < 0 || py < 0 ||
            px >= static_cast<std::int64_t>(s->width) ||
            py >= static_cast<std::int64_t>(s->height))
            return;
        // Source-over for every layer, in both surfaces:
        // the app staging holds the opaque backdrop, the
        // in-game staging starts transparent and the span
        // draw blends the result over the game frame. The
        // old code overwrote a translucent panel pixel
        // with the selected-row colour at its raw alpha
        // (205 over alpha-175 Minimal White stayed 205,
        // losing the panel under it), so the in-game card
        // composited differently from the app card and
        // the selected row let more game through than the
        // palette specifies. Premultiplied math makes
        // the two surfaces identical up to the backdrop.
        std::uint8_t* p = s->pixels +
            static_cast<std::size_t>(py) * s->stride_bytes +
            static_cast<std::size_t>(px) * 4;
        if (c.a == 255 || p[3] == 0) {
            p[0] = c.r; p[1] = c.g; p[2] = c.b; p[3] = c.a;
            return;
        }
        const std::uint32_t a = c.a, da = p[3];
        const std::uint32_t out_a = a + da * (255 - a) / 255;
        auto chan = [&](std::uint8_t sc, std::uint8_t dc) {
            const std::uint32_t premul =
                sc * a + dc * da * (255 - a) / 255;
            const std::uint32_t v = premul / out_a;
            return static_cast<std::uint8_t>(v > 255 ? 255 : v);
        };
        p[0] = chan(c.r, p[0]);
        p[1] = chan(c.g, p[1]);
        p[2] = chan(c.b, p[2]);
        p[3] = static_cast<std::uint8_t>(out_a);
    };
    // Mixed-case labels, regular weight, like the
    // Minimal White reference card (Deniz 2026-12-13).
    static const char* const kLabels[] = {
        "Effects", "Multiplier", "Mode", "FPS Target", "Dyn Res",
        "Temporal", "Tile Budget", "Sharpness", "Veil",
        "Vibrance", "Clarity", "Deep Blacks", "Color Temp",
        "Enhance", "FPS Counter", "Prediction", "Frame Gen",
        "Temp Show", "Temp Alert", "Bubble Style",
        "Bubble Size", "Themes", "Reset",
        "Close"};
    static_assert(sizeof(kLabels) / sizeof(kLabels[0]) ==
                      static_cast<std::size_t>(
                          RenderMenuRow::count),
                  "one label per menu row");
    const MenuTheme theme = valid_theme(menu.pending.menu_theme);
    const MenuPalette pal = menu_palette(theme);
    const std::uint32_t unit = panel.unit;
    // Layout metrics scale with frame height (1080p values
    // are the presented preview's): pad 28, radius 18.
    auto px1080 = [frame_h](std::uint32_t v) {
        const std::uint32_t r = v * frame_h / 1080;
        return r ? r : 1;
    };
    const std::uint32_t pad = px1080(28);
    const std::uint32_t radius = px1080(18);
    // Text height proportional to the row (28px in the
    // 34px row at 1080p, as presented). The old integer
    // font scale stepped 14/28/42: glyphs overflowed the
    // 11px row at 360p and sat at half row height at
    // 720p/1440p. The AA rasterizer takes any height.
    std::uint32_t text_h = panel.row_h * 14 / 17;
    if (text_h < 7) text_h = 7;
    if (text_h > panel.row_h) text_h = panel.row_h;
    auto panel_pixel = [&](std::uint32_t, std::uint32_t) {
        return pal.panel;  // smooth, no checker pattern
    };
    auto inside_panel = [&](std::uint32_t x, std::uint32_t y) {
        // Symmetric rounded corners in pixel-centre
        // coordinates; the old form shifted the right and
        // bottom arcs one pixel inward vs left/top.
        const std::uint32_t lx = x - panel.x;
        const std::uint32_t ly = y - panel.y;
        const std::uint32_t cx =
            lx < radius ? radius - 1 - lx
            : (lx >= panel.w - radius
                   ? lx - (panel.w - radius) : 0);
        const std::uint32_t cy =
            ly < radius ? radius - 1 - ly
            : (ly >= panel.h - radius
                   ? ly - (panel.h - radius) : 0);
        const std::uint32_t r = radius - 1;
        return cx * cx + cy * cy <= r * r;
    };
    std::uint32_t written = 0;
    // Panel body (rounded card, smooth translucent fill;
    // the in-game span blit blends it over the game, the
    // app backdrop is already opaque under it).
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
    // Header: larger regular title left, theme name
    // right, accent rule. Tray app (tabs_enabled) adds
    // the Default/Per-game tab bar under the title.
    {
        const std::uint32_t tab_h =
            menu.tabs_enabled ? 22 * unit : 0;
        // Cap at the 48-row font source: above it the
        // rasterizer upscales and rows duplicate unevenly
        // (63px title at 2160p read jagged).
        std::uint32_t title_h = text_h * 3 / 2;
        if (title_h > 48) title_h = 48;
        const std::uint32_t ty = panel.y +
            (panel.header_h - tab_h > title_h
                 ? (panel.header_h - tab_h - title_h) / 2
                 : 0);
        char title_id[10] = {};
        const bool per_game_profile =
            menu.tabs_enabled &&
            menu.tab == RenderMenuTab::per_game &&
            !menu.per_game_list_open && !menu.title_editor_open &&
            title_id_from_title_key(menu.title_key, title_id,
                                    sizeof(title_id));
        menu_text_h(s, ox, oy, panel.x + pad, ty, title_h,
                    menu.themes_open ? "Themes"
                    : menu.title_editor_open ? "New game"
                    : menu.per_game_list_open ? "Per-game"
                    : per_game_profile ? title_id
                                       : "DLSZIKA",
                    pal.text);
        if (menu.tabs_enabled && tab_h > 0) {
            const std::uint32_t tab_y =
                panel.y + panel.header_h - tab_h;
            const char* const kTabLabels[2] = {"Default",
                                               "Per-game"};
            // Tab labels smaller than row text but tall
            // enough for regular-weight strokes to survive
            // (18px at 1080p inside the 22px tab bar).
            const std::uint32_t tab_text_h = text_h * 2 / 3;
            std::uint32_t tab_x = panel.x + pad;
            for (std::uint32_t t = 0; t < 2; ++t) {
                const bool active =
                    static_cast<std::uint32_t>(menu.tab) == t;
                const std::uint32_t tw =
                    menu_text_width_h(kTabLabels[t], tab_text_h);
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
                menu_text_h(s, ox, oy, tab_x + 12 * unit,
                            tab_y + (tab_h > tab_text_h
                                         ? (tab_h - tab_text_h) / 2
                                         : 0),
                            tab_text_h, kTabLabels[t],
                            active ? pal.text : pal.muted);
                tab_x += pill_w + 12 * unit;
            }
        }
        char value[24];
        if (render_menu_row_value_text(menu.pending,
                                       RenderMenuRow::themes,
                                       value, sizeof(value))) {
            const std::uint32_t tw =
                menu_text_width(value, text_h);
            if (tw + pad * 2 < panel.w)
                menu_text(s, ox, oy, panel.x + panel.w - pad - tw,
                          ty + (title_h > text_h
                                    ? title_h - text_h : 0),
                          text_h, value, pal.accent);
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
                ? "Up/Down char  Left/Right slot  X create  O back"
            : menu.per_game_list_open
                ? "Up/Down move  X open  L1/R1 tab  O default"
            : menu.tabs_enabled
                ? "L1/R1 tab  Left/Right adjust  X save  O back"
                : "Up/Down move  Left/Right adjust  X save  O back";
        const std::uint32_t hint_h = text_h * 2 / 3;
        const std::uint32_t tw = menu_text_width_h(hint, hint_h);
        const std::uint32_t ty = panel.y + panel.h -
                                 panel.footer_h +
                                 (panel.footer_h > hint_h
                                      ? (panel.footer_h - hint_h) / 2
                                      : 0);
        if (tw + pad * 2 <= panel.w)
            menu_text_h(s, ox, oy, panel.x + (panel.w - tw) / 2,
                        ty, hint_h, hint, pal.muted);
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
        menu_text(s, ox, oy, x0, rows_top + 16 * unit, text_h,
                  "Title ID", pal.muted);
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
            const std::uint32_t tw = menu_text_width(glyph, text_h);
            menu_text(s, ox, oy, sx + (slot_w - tw) / 2,
                      y0 + (slot_h - text_h) / 2, text_h, glyph,
                      cursor ? pal.text : pal.muted);
        }
        menu_text(s, ox, oy, x0, y0 + slot_h + 24 * unit, text_h,
                  "From Default profile", pal.muted);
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
                      rows_top + panel.row_h / 4, text_h,
                      "No game profiles yet", pal.muted);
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
                    for (const char* pre = "Key "; *pre; ++pre)
                        label[o++] = *pre;
                    while (n) label[o++] = digits[--n];
                    label[o] = '\0';
                }
            } else {
                const char* add = "+ New game";
                std::uint32_t o = 0;
                while (add[o]) { label[o] = add[o]; ++o; }
                label[o] = '\0';
            }
            const std::uint32_t ty =
                row_y + (panel.row_h > text_h
                             ? (panel.row_h - text_h) / 2
                             : 0);
            menu_text(s, ox, oy, panel.x + pad, ty, text_h, label,
                      cursor ? pal.text
                      : item < menu.per_game_count ? pal.muted
                                                   : pal.accent);
            if (item < menu.per_game_count) {
                const std::uint32_t tw =
                    menu_text_width("Custom", text_h);
                menu_text(s, ox, oy,
                          panel.x + panel.w - pad - tw, ty, text_h,
                          "Custom", pal.accent);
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
                menu_text(s, ox, oy, sw_x + sw + 16 * unit, ty, text_h,
                          name, cursor ? pal.text : pal.muted);
            if (row_theme == menu.saved.menu_theme) {
                const std::uint32_t tw =
                    menu_text_width("Active", text_h);
                menu_text(s, ox, oy, panel.x + panel.w - pad - tw, ty,
                          text_h, "Active", pal.accent);
            }
        }
        return written;
    }
    const std::uint32_t rows =
        static_cast<std::uint32_t>(RenderMenuRow::count);
    // Bar starts past the longest bar label ("Tile
    // Budget"); 52% of panel width clears it at every
    // scale with the proportional font.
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
        menu_text(s, ox, oy, panel.x + pad, ty, text_h, kLabels[r],
                  selected ? pal.text : pal.muted);
        if (row_has_bar(row)) {
            const std::uint32_t pct =
                row_value_percent_clamped(menu.pending, row);
            // Slider style 03 (Deniz choice 2026-12-13):
            // white rounded fill over a light-gray rounded
            // track, never black, in every theme.
            const std::uint32_t track_h = 10 * unit;
            const std::uint32_t track_y =
                row_y + (panel.row_h - track_h) / 2;
            std::uint32_t fill_w = bar_w * pct / 100;
            if (pct > 0 && fill_w == 0) fill_w = 1;
            const std::int32_t rad =
                static_cast<std::int32_t>(track_h / 2);
            for (std::uint32_t y = track_y;
                 y < track_y + track_h; ++y)
                for (std::uint32_t x = bar_x; x < bar_x + bar_w;
                     ++x) {
                    const std::int32_t lx =
                        static_cast<std::int32_t>(x - bar_x);
                    const std::int32_t ly =
                        static_cast<std::int32_t>(y - track_y);
                    const std::int32_t cx =
                        lx < rad ? rad - 1 - lx
                        : (lx >= static_cast<std::int32_t>(bar_w) - rad
                               ? lx - (static_cast<std::int32_t>(bar_w) -
                                       rad)
                               : 0);
                    const std::int32_t cy =
                        ly < rad ? rad - 1 - ly
                        : (ly >= static_cast<std::int32_t>(track_h) - rad
                               ? ly - (static_cast<std::int32_t>(track_h) -
                                       rad)
                               : 0);
                    const std::int32_t rr = rad - 1;
                    if (cx * cx + cy * cy > rr * rr) continue;
                    // Track must read as empty against the
                    // row it sits on, in both light and
                    // dark themes (style 03: white fill
                    // over gray, never black). The old
                    // light track (205,212,220) matched
                    // the Minimal White selected row
                    // (214,221,231) to within 9 levels, so
                    // the empty part vanished on exactly
                    // the row being adjusted; mid gray
                    // keeps contrast with the white fill,
                    // the light panel and the selected row.
                    const bool dark_panel =
                        (pal.panel.r + pal.panel.g +
                         pal.panel.b) < 384;
                    const Rgba px =
                        x < bar_x + fill_w
                            ? Rgba{255, 255, 255, 255}
                            : (dark_panel
                                   ? Rgba{74, 84, 100, 255}
                                   : Rgba{148, 163, 184, 255});
                    put_at(x, y, px);
                }
        }
        char value[24];
        if (render_menu_row_value_text(menu.pending, row, value,
                                       sizeof(value))) {
            const std::uint32_t tw =
                menu_text_width(value, text_h);
            if (tw + pad < panel.w)
                menu_text(s, ox, oy, panel.x + panel.w - pad - tw, ty,
                          text_h, value,
                          selected ? pal.accent : pal.text);
        }
    }
    return written;
}
}  // namespace

std::uint32_t render_menu_rasterize(const RenderMenuState& menu,
                                    Rgba8Staging* s) noexcept {
    if (!menu.open || !staging_valid(s)) return 0;
    return render_menu_rasterize_at(menu, s, s->width, s->height,
                                    0, 0);
}

std::uint32_t render_app_menu_rasterize(
    const RenderMenuState& menu, Rgba8Staging* s) noexcept {
    if (!menu.open || !staging_valid(s)) return 0;
    // Opaque vertical-gradient backdrop (app-owned screen;
    // the in-game overlay never paints a backdrop).
    for (std::uint32_t y = 0; y < s->height; ++y) {
        const std::uint32_t lift = y * 10 / s->height;
        std::uint8_t* row = s->pixels +
            static_cast<std::size_t>(y) * s->stride_bytes;
        for (std::uint32_t x = 0; x < s->width; ++x) {
            row[x * 4] = static_cast<std::uint8_t>(8 + lift);
            row[x * 4 + 1] = static_cast<std::uint8_t>(10 + lift);
            row[x * 4 + 2] = static_cast<std::uint8_t>(14 + lift);
            row[x * 4 + 3] = 255;
        }
    }
    return render_menu_rasterize(menu, s);
}

// Panel-sized staging variant for the in-game overlay: the
// staging buffer is exactly the panel (geometry computed
// from the display frame size), so the plugin never needs a
// full-frame staging allocation to draw the menu.
std::uint32_t render_menu_rasterize_panel(
    const RenderMenuState& menu, Rgba8Staging* s,
    std::uint32_t frame_w, std::uint32_t frame_h) noexcept {
    if (!menu.open || !staging_valid(s)) return 0;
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
