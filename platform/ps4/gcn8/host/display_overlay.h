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
// fail-closed: any other format/tiling/geometry
// draws nothing. Offset math below is the 32bpp
// DISPLAY_2D_THIN specialization of OpenGNM gpuaddr
// (surface.c macro-tiled + display micro-tile), verified
// against sceGpaComputeSurfaceCoord host-side, plus the
// console-proven Neo 3840-wide x permutations the plain
// address library misses (see display_pixel_offset).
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
// Real image alteration on the captured buffer: the menu's
// image-enhance pass (veil/vibrance/clarity/deep blacks/color
// temperature, each 0..100, temperature -50..50) applied
// pointwise on the CPU through the same evidenced buffer.
// Pointwise math is invariant to the tiling permutation, so
// the pass scans the surface sequentially in raw order (no
// per-pixel offset math, cache-friendly) and does not need
// base/Neo layout detection; format/tiling/geometry must
// still qualify (display_surface_qualified).
// Clarity here is midtone contrast (S-curve), not a spatial
// unsharp mask; atmosphere is preserved (light veil lift).
struct DisplayEnhanceParams {
  std::uint8_t veil_reduction = 0, vibrance = 0, clarity = 0,
               deep_blacks = 0;
  std::int8_t color_temperature = 0;
  // DLSZIKA own-neural relevance multiplier (1..10). The
  // MLP runs even when the menu enhance fields are zero:
  // 1x is strong neural, not an identity/off state.
  std::uint8_t multiplier = 1;
};
bool display_enhance_enabled(const DisplayEnhanceParams& p) noexcept;
// Enhance one packed pixel in its native depth (10-bit for
// A2R10G10B10, 8-bit for A8R8G8B8); alpha bits preserved.
// Unknown format returns the pixel unchanged.
std::uint32_t display_enhance_packed_pixel(
    std::int32_t format, std::uint32_t packed,
    const DisplayEnhanceParams& p) noexcept;
// Bytes spanned by the surface (pitch x padded height x 4).
std::uint64_t display_surface_bytes(const DisplaySurface& s) noexcept;
// Enhance up to max_pixels raw surface pixels starting at
// start_pixel (budget cap; 0 max = nothing). Returns pixels
// processed; 0 when unqualified/disabled/out of range.
std::uint32_t display_enhance_buffer(const DisplaySurface& s,
                                     std::uint8_t* buffer,
                                     std::uint64_t buffer_bytes,
                                     const DisplayEnhanceParams& p,
                                     std::uint64_t start_pixel,
                                     std::uint64_t max_pixels) noexcept;
// Monotonic microsecond clock supplied by the caller (device
// layer on PS4, fake in host tests); no clock ABI assumed here.
using DisplayClockUsFn = std::uint64_t (*)(void* ctx) noexcept;
// Enhance with a hard per-call time cap: the clock is checked
// every 512 pixels and the pass stops as soon as cap_us is
// reached, so a flip hook can never block on a full scan.
// cap_us > 0 without a clock fails closed (0 processed).
// elapsed_us_out (optional) receives the measured pass time,
// LUT build included, for budget adaptation by measured cost.
std::uint32_t display_enhance_buffer_timed(
    const DisplaySurface& s, std::uint8_t* buffer,
    std::uint64_t buffer_bytes, const DisplayEnhanceParams& p,
    std::uint64_t start_pixel, std::uint64_t max_pixels,
    std::uint32_t cap_us, DisplayClockUsFn now_us, void* clock_ctx,
    std::uint32_t* elapsed_us_out) noexcept;
// Read a tile (<=256x256) as RGBA8 through the qualified
// layout: the CPU read path a future neural tile pass feeds
// from. Returns pixels read; 0 when unqualified/out of range.
std::uint32_t display_read_tile_rgba8(const DisplaySurface& s,
                                      DisplayGpuMode gpu,
                                      const std::uint8_t* buffer,
                                      std::uint64_t buffer_bytes,
                                      std::uint32_t x, std::uint32_t y,
                                      std::uint32_t width,
                                      std::uint32_t height,
                                      std::uint8_t* out_rgba8,
                                      std::uint32_t out_stride) noexcept;
// Alpha-composite staging (RGBA8) at top-left into buffer.
// Returns pixels written; 0 when unqualified.
std::uint32_t display_overlay_draw(const DisplaySurface& s,
                                   DisplayGpuMode gpu,
                                   std::uint8_t* buffer,
                                   std::uint64_t buffer_bytes,
                                   const Rgba8Staging& staging) noexcept;
// Full-frame de-tile / re-tile through the proven layout
// offsets: logical row-major A2R10 pixels (pitch = surface
// pitch) <-> raw display storage. This is the FG synthesis
// seam for tilingMode 0: block matching must sample logical
// neighbours, never scrambled tiled storage. Fail-closed:
// unqualified surface, short buffers or any out-of-range
// offset writes nothing and returns false (offsets are
// validated in a first pass before any store). Linear
// surfaces are an exact row copy. buffer_bytes must cover
// display_surface_bytes(s); logical_bytes pitch*height*4.
bool display_detile_frame(const DisplaySurface& s,
                          DisplayGpuMode gpu,
                          const std::uint8_t* buffer,
                          std::uint64_t buffer_bytes,
                          std::uint32_t* logical,
                          std::uint64_t logical_bytes) noexcept;
bool display_retile_frame(const DisplaySurface& s,
                          DisplayGpuMode gpu,
                          const std::uint32_t* logical,
                          std::uint64_t logical_bytes,
                          std::uint8_t* buffer,
                          std::uint64_t buffer_bytes) noexcept;
// Precomputed display offsets for a rectangular region of
// the surface (x0,y0,w,h), row-major, one u32 per pixel.
// True when every offset was filled; false (fail-closed)
// when the surface is unqualified or any pixel is out of
// range. The bubble blit caches these once per locked
// layout: display_overlay_draw recomputes display_pixel_offset
// per pixel (~7 integer divisions each), so a 19k-pixel
// bubble costs ~1ms even on fast host hardware and several
// ms on the PS4 CPU -- scanout reaches the bubble's top row
// ~260us after the flip event and its bottom row ~1.5ms
// after, so the write loses the race mid-circle and the
// bubble shows torn/sheared ("toda deformada") on device.
// Offsets depend only on surface+layout, not on the frame
// content, so caching them is exact, not an approximation.
bool display_overlay_build_offsets(const DisplaySurface& s,
                                   DisplayGpuMode gpu,
                                   std::uint32_t x0, std::uint32_t y0,
                                   std::uint32_t w, std::uint32_t h,
                                   std::uint32_t* out_offsets) noexcept;
// Alpha-composite staging through precomputed offsets:
// staging pixel (x,y) in [x0,x0+w) x [y0,y0+h) uses
// offsets[(y-y0)*w+(x-x0)]. Same blend/pack semantics as
// display_overlay_draw, but no per-pixel offset math, so
// the per-flip blit finishes inside vblank. Returns pixels
// written; 0 when unqualified or offsets null. An
// out-of-range offset stops the blit (fail-closed, keeps
// what was already written).
std::uint32_t display_overlay_draw_offsets(
    const DisplaySurface& s, std::uint8_t* buffer,
    std::uint64_t buffer_bytes, const Rgba8Staging& staging,
    std::uint32_t x0, std::uint32_t y0, std::uint32_t w,
    std::uint32_t h, const std::uint32_t* offsets) noexcept;
// Prepacked opaque write for the fast bubble blit. Device
// 2026-12-12: the row-major cached-offset blit still took
// 197644 us for 4513 pixels because consecutive staging
// pixels jump between display macro-tiles; every volatile
// 4-byte store became an isolated display-memory
// transaction. Sorting the exact (offset, packed) pairs by
// offset once per raster/layout makes the hot path a
// strictly ascending store stream the write-combining
// buffer can coalesce, with no staging read, alpha branch,
// destination read or pack per flip.
struct DisplayOverlayWrite {
  std::uint32_t offset = 0;
  std::uint32_t packed = 0;
};
// Build sorted opaque writes for a staging rectangle.
// Transparent pixels are skipped; any partially transparent
// pixel fails closed (it would need a destination read to
// blend, which this path deliberately never does). False
// also on unqualified geometry, insufficient capacity, an
// unpackable pixel or a duplicate offset.
bool display_overlay_build_sorted_writes(
    const DisplaySurface& s, DisplayGpuMode gpu,
    const Rgba8Staging& staging, std::uint32_t x0,
    std::uint32_t y0, std::uint32_t w, std::uint32_t h,
    std::uint32_t display_x0, std::uint32_t display_y0,
    DisplayOverlayWrite* out_writes, std::uint32_t capacity,
    std::uint32_t* out_count) noexcept;
// Execute prebuilt sorted writes. Every offset is range-
// checked before the first store, so an invalid list
// writes nothing. Returns the write count, or 0 when the
// surface/list is invalid.
std::uint32_t display_overlay_draw_sorted_writes(
    const DisplaySurface& s, std::uint8_t* buffer,
    std::uint64_t buffer_bytes,
    const DisplayOverlayWrite* writes,
    std::uint32_t count) noexcept;
// Run-length form of the sorted writes for large opaque
// panels (in-game menu): contiguous same-color display
// offsets merge into one span, so the cache is spans, not
// one entry per pixel. Same fail-closed rules: transparent
// skipped, partial alpha rejects, offsets strictly
// ascending and non-overlapping after the build.
struct DisplayOverlaySpan {
  std::uint32_t offset = 0;
  std::uint32_t count = 0;  // pixels
  std::uint32_t packed = 0;
  // Panel transparency (Deniz proposal): alpha<255 blends
  // over the game frame at draw; format selects unpacking.
  std::uint8_t alpha = 255;
  std::int32_t format = 0;
};
bool display_overlay_build_sorted_spans(
    const DisplaySurface& s, DisplayGpuMode gpu,
    const Rgba8Staging& staging, std::uint32_t x0,
    std::uint32_t y0, std::uint32_t w, std::uint32_t h,
    std::uint32_t display_x0, std::uint32_t display_y0,
    DisplayOverlaySpan* out_spans, std::uint32_t capacity,
    std::uint32_t* out_count,
    std::uint32_t* out_pixels) noexcept;
// Banded variant for large rects (menu panel): builds
// each horizontal band into caller temp storage and
// appends the merged spans to out_spans. The single-shot
// builder's capacity must hold the pre-merge run count
// (~panel_px/4 in tiled layout, 354k at 960x1440) even
// though the merged result is ~39k spans; banding bounds
// temp to one band's runs. Output spans are disjoint and
// sorted within each band, bands in display order (not
// globally ascending in tiled layout), which the
// unchecked draw accepts; the checked draw requires
// ascending order and must not be used with this list.
bool display_overlay_build_spans_banded(
    const DisplaySurface& s, DisplayGpuMode gpu,
    const Rgba8Staging& staging, std::uint32_t x0,
    std::uint32_t y0, std::uint32_t w, std::uint32_t h,
    std::uint32_t display_x0, std::uint32_t display_y0,
    std::uint32_t band_rows, DisplayOverlaySpan* temp_spans,
    std::uint32_t temp_capacity, DisplayOverlaySpan* out_spans,
    std::uint32_t out_capacity, std::uint32_t* out_count,
    std::uint32_t* out_pixels) noexcept;
std::uint32_t display_overlay_draw_sorted_spans(
    const DisplaySurface& s, std::uint8_t* buffer,
    std::uint64_t buffer_bytes,
    const DisplayOverlaySpan* spans,
    std::uint32_t count) noexcept;
// Same store stream without the per-draw validation walk,
// for a span list validated at build time whose max end
// the caller checked against the buffer size. Paired
// 64-bit pattern stores where alignment allows.
std::uint32_t display_overlay_draw_sorted_spans_unchecked(
    std::uint8_t* buffer, const DisplayOverlaySpan* spans,
    std::uint32_t count, bool force_opaque = false) noexcept;
}  // namespace pne::gcn8
