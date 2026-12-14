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
// Centered card (header, one labelled row per RenderMenuRow
// with label/value on one baseline, bar only on numeric
// rows, footer controls hint), selected row highlighted.
// Every written pixel is opaque. Closed menu or invalid
// buffer draws nothing (returns 0); returns panel pixels.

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
// APP menu screen (tray app, own VideoOut surface): opaque
// backdrop + card, a different surface from the in-game
// overlay panel below. They share font/palette/model only;
// loops, pacing and compositing are separate
// (docs/APP_MENU_VS_INGAME_MENU.md). The app calls this
// only when state changed (dirty), never per idle frame.
std::uint32_t render_app_menu_rasterize(
    const RenderMenuState& menu, Rgba8Staging* staging) noexcept;
// Incremental APP redraw: staging already holds `prev`
// rendered by render_app_menu_rasterize at the same size;
// repaint only the row bands whose selection/value moved
// (a navigation press touches 2 rows, a value adjust 1),
// byte-identical to a full redraw of `menu`. Structural
// changes (tab, submenu, theme, list/editor, many rows)
// fall back to the full redraw. This is what makes a
// press instant: the full raster repaints the 1920x1080
// backdrop plus the whole panel into write-combining
// direct memory on every movement.
std::uint32_t render_app_menu_rasterize_dirty(
    const RenderMenuState& prev, const RenderMenuState& menu,
    Rgba8Staging* staging) noexcept;

// Slider bar colors (style 03, Deniz 2026-12-13/14):
// white fill over a gray track, NEVER blue-tinted, in
// every theme. r==g==b for all three is a hard gate
// (test_fps_bubble_raster scans the drawn bar in all 10
// themes); the old slate tracks (148,163,184)/(74,84,100)
// read as blue bars on the Minimal White card.
struct MenuBarColor {
    std::uint8_t r, g, b;
};
inline constexpr MenuBarColor kMenuBarFill{255, 255, 255};
inline constexpr MenuBarColor kMenuBarTrackLight{160, 160, 160};
inline constexpr MenuBarColor kMenuBarTrackDark{96, 96, 96};

// Menu card geometry for a staging/frame size, shared by
// the menu app and the in-game overlay blit so both draw
// the identical panel. Left-anchored and proportional to
// the frame (39.6% x 94%, as presented at 1920x1080:
// 760x1015), capped at 960x1440 so the 3840x2160 CPU
// blit stays frame-affordable; font scale follows row
// height (2 at 1080p, 3 at 2160p).
struct RenderMenuPanel {
    std::uint32_t x = 0, y = 0, w = 0, h = 0;
    std::uint32_t header_h = 0, footer_h = 0, row_h = 0;
    std::uint32_t unit = 1;
};
bool render_menu_panel_geometry(std::uint32_t width,
                                std::uint32_t height,
                                RenderMenuPanel* out) noexcept;
// Panel-sized staging variant (in-game overlay): staging is
// exactly panel.w x panel.h for the given frame size.
std::uint32_t render_menu_rasterize_panel(
    const RenderMenuState& menu, Rgba8Staging* staging,
    std::uint32_t frame_width,
    std::uint32_t frame_height) noexcept;

}  // namespace pne::gcn8
