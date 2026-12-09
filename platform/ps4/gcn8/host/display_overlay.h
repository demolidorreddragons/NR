#pragma once
#include <cstdint>
#include "fps_bubble_raster.h"
namespace pne::gcn8 {
// First visible effect: CPU-write the FPS bubble staging into a
// captured display buffer. Evidence: GoldHEN overlay plugin
// (git.lbxmb.fr/Nxczz/zz b2b1c3d) captures
// sceVideoOutRegisterBuffers, packs A2R10G10B10 (0x88000000) /
// A8R8G8B8 (0x80000000), and for tilingMode 0 (tile) writes
// through OpenGNM gpuaddr DISPLAY_2D_THIN offsets, detecting
// base vs Neo layout; tilingMode 1 is linear. Device evidence
// 2026-12-08: 3 buffers 3840x2160 pitch 3840 tiling=0
// fmt=0x88000000. Fail-closed: any other format/tiling/geometry
// draws nothing. Offset math below is the 32bpp
// DISPLAY_2D_THIN specialization of OpenGNM gpuaddr
// (surface.c macro-tiled + display micro-tile), verified
// against sceGpaComputeSurfaceCoord host-side.
enum class DisplayGpuMode : std::uint8_t { base, neo };
struct DisplaySurface {
  std::int32_t pixel_format = 0, tiling_mode = 0;
  std::uint32_t width = 0, height = 0, pitch = 0;
};
bool display_surface_qualified(const DisplaySurface& s) noexcept;
std::uint32_t display_pack_pixel(std::int32_t format,
                                 std::uint32_t rgba) noexcept;
// Byte offset, or UINT64_MAX when unqualified/out of range.
std::uint64_t display_pixel_offset(const DisplaySurface& s,
                                   DisplayGpuMode gpu,
                                   std::uint32_t x,
                                   std::uint32_t y) noexcept;
// Smoothness score of a layout candidate over sampled pixels
// (lower = smoother); UINT64_MAX when unqualified. Used to
// detect base vs Neo like the overlay plugin: only a clear,
// repeated winner may be drawn through.
std::uint64_t display_layout_score(const DisplaySurface& s,
                                   DisplayGpuMode gpu,
                                   const std::uint8_t* buffer,
                                   std::uint64_t buffer_bytes) noexcept;
// Alpha-composite staging (RGBA8) at top-left into buffer.
// Returns pixels written; 0 when unqualified.
std::uint32_t display_overlay_draw(const DisplaySurface& s,
                                   DisplayGpuMode gpu,
                                   std::uint8_t* buffer,
                                   std::uint64_t buffer_bytes,
                                   const Rgba8Staging& staging) noexcept;
}  // namespace pne::gcn8
