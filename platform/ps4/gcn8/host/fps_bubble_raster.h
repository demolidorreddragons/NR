#pragma once
#include <cstdint>
#include "render_config_menu.h"

namespace pne::gcn8 {

// Host rasterizer for the FPS bubble ("bolinha"): draws the
// round top-left badge + FPS/temperature in the title's
// BubbleStyle (deep lens default, inclined font, 8 free
// styles) into a CPU staging buffer
// (RGBA8, row-major). This is the evidenced draw logic; the
// device blit into the title framebuffer still depends on the
// qualified per-title adapter (docs/NR_PLAN_STAGES_2_9.md,
// stage 6/8). No GPU address or overlay ABI is assumed here.
struct Rgba8Staging {
    std::uint8_t* pixels = nullptr;  // RGBA8
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t stride_bytes = 0;  // >= width*4
};

// Returns pixels written; 0 when hidden or buffer invalid.
std::uint32_t fps_bubble_rasterize(const FpsOverlay& overlay,
                                   Rgba8Staging* staging) noexcept;

// The values the raster actually draws, quantized exactly
// as fps_bubble_rasterize draws them: FPS as the shown
// integer (fps_x10/10, clamped to 999), temperature as the
// shown whole degrees (temperature_c_x10/10, clamped to
// -99..999; 0 when unknown -- the raster draws "--" then).
// The raster is a pure function of these values plus the
// geometry/style/visibility flags, so two overlays with
// equal displayed values rasterize byte-identically: a
// cache keyed on raw tenths (fps_x10, temperature_c_x10)
// misses on every flip, because the EMA tenths jitter
// while the shown digits do not move. Key the raster cache
// on these values, never on the raw tenths.
struct BubbleDisplayedValues {
    bool visible = false;
    std::uint32_t margin_permille = 0;
    std::uint32_t diameter_permille = 0;
    std::uint32_t fps = 0;  // shown FPS integer, 0..999
    bool temperature_display = false;
    bool temperature_known = false;
    bool temperature_alert = false;
    std::int32_t temperature_c = 0;  // shown whole degrees
    std::uint8_t bubble_style = 0;
    bool operator==(const BubbleDisplayedValues& o) const {
        return visible == o.visible &&
               margin_permille == o.margin_permille &&
               diameter_permille == o.diameter_permille &&
               fps == o.fps &&
               temperature_display == o.temperature_display &&
               temperature_known == o.temperature_known &&
               temperature_alert == o.temperature_alert &&
               temperature_c == o.temperature_c &&
               bubble_style == o.bubble_style;
    }
};
BubbleDisplayedValues fps_bubble_displayed_values(
    const FpsOverlay& overlay) noexcept;

// Menu panel rasterizer: same staging buffer as the bubble.
// Draws one labelled row per RenderMenuRow (bitmap-font label
// + pending-value bar 0..100), selected row highlighted.
// Closed menu or invalid buffer draws nothing (returns 0).

// 3x5 bitmap font (A-Z, 0-9, space, - / . : % + x), drawn
// into RGBA8 staging with clipping; lowercase folds to upper,
// unknown glyphs draw as space. No device font path assumed:
// this is the label source for menu rows and the bubble.
std::uint32_t overlay_text_width(const char* text,
                                 std::uint32_t scale) noexcept;
std::uint32_t overlay_text_rasterize(Rgba8Staging* staging,
                                     std::uint32_t x,
                                     std::uint32_t y,
                                     std::uint32_t scale,
                                     const char* text,
                                     std::uint8_t r, std::uint8_t g,
                                     std::uint8_t b) noexcept;
std::uint32_t render_menu_rasterize(const RenderMenuState& menu,
                                    Rgba8Staging* staging) noexcept;

}  // namespace pne::gcn8
