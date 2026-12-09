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
