#pragma once
#include <cstdint>
#include "render_config_menu.h"

namespace pne::gcn8 {

// Host rasterizer for the FPS bubble ("bolinha"): draws the
// round top-left badge + FPS digits into a CPU staging buffer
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

}  // namespace pne::gcn8
