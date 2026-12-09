#include <cassert>
#include <cstdio>
#include <cstring>
#include "display_overlay.h"
using namespace pne::gcn8;
int main() {
  // Device evidence 2026-12-08: God of War Ragnarok buffers.
  DisplaySurface s{(std::int32_t)0x88000000u, 0, 3840, 2160, 3840};
  assert(display_surface_qualified(s));
  // Offsets verified against OpenGNM sceGpaComputeSurfaceCoord
  // (DISPLAY_2D_THIN, 32bpp, 3840x2160) for base and Neo.
  struct P { std::uint32_t x, y; std::uint64_t base, neo; };
  const P pts[] = {{0,0,0,0},{8,0,256,512},{16,0,768,256},
    {128,0,36864,69632},{0,8,16640,33024},{0,64,989184,13312},
    {100,100,983200,4256},{3839,2159,33395708,33407740}};
  for (const P& p : pts) {
    assert(display_pixel_offset(s, DisplayGpuMode::base, p.x, p.y) == p.base);
    assert(display_pixel_offset(s, DisplayGpuMode::neo, p.x, p.y) == p.neo);
  }
  // Pack A2R10G10B10 / A8R8G8B8 (overlay plugin formulas).
  assert(display_pack_pixel(s.pixel_format, 0xff0000ffu) ==
         (3u << 30 | 1023u << 20));
  assert(display_pack_pixel((std::int32_t)0x80000000u, 0xff332211u) ==
         0xff112233u);
  // Fail-closed: unknown format/tiling/geometry.
  DisplaySurface bad = s; bad.pixel_format = 0;
  assert(!display_surface_qualified(bad));
  bad = s; bad.tiling_mode = 2; assert(!display_surface_qualified(bad));
  bad = s; bad.pitch = 100; assert(!display_surface_qualified(bad));
  assert(display_pixel_offset(s, DisplayGpuMode::neo, 3840, 0) == ~0ull);
  // Linear tiling offset.
  DisplaySurface lin = s; lin.tiling_mode = 1;
  assert(display_pixel_offset(lin, DisplayGpuMode::base, 3, 2) ==
         (2ull * 3840 + 3) * 4);
  // Draw staging into a fake tiled buffer; transparent skipped.
  static std::uint8_t buf[34 * 1024 * 1024];
  std::uint8_t staging_px[8 * 8 * 4] = {};
  for (int i = 0; i < 64; ++i) {
    staging_px[i*4] = 255; staging_px[i*4+3] = 255;
  }
  staging_px[3] = 0;  // (0,0) transparent
  Rgba8Staging staging{staging_px, 8, 8, 32};
  std::memset(buf, 0, sizeof(buf));
  assert(display_overlay_draw(s, DisplayGpuMode::neo, buf,
                              sizeof(buf), staging) == 63);
  std::uint32_t v; std::memcpy(&v, buf, 4); assert(v == 0);
  std::memcpy(&v, buf + 4, 4);
  assert(v == (3u << 30 | 1023u << 20));
  // Layout detection: smooth image written via Neo offsets must
  // score far better under Neo than base.
  std::memset(buf, 0, sizeof(buf));
  for (std::uint32_t y = 0; y < 2160; y += 1)
    for (std::uint32_t x = 0; x < 3840; x += 1) {
      std::uint32_t rgba = (x >> 4) | (y >> 4) << 8 | 128u << 16 |
                           255u << 24;
      std::uint32_t packed = display_pack_pixel(s.pixel_format, rgba);
      std::memcpy(buf + display_pixel_offset(s, DisplayGpuMode::neo, x, y),
                  &packed, 4);
    }
  std::uint64_t neo = display_layout_score(s, DisplayGpuMode::neo, buf, sizeof(buf));
  std::uint64_t base = display_layout_score(s, DisplayGpuMode::base, buf, sizeof(buf));
  assert(neo != ~0ull && base != ~0ull && neo * 4 < base);
  std::printf("display_overlay ok neo=%llu base=%llu\n",
              (unsigned long long)neo, (unsigned long long)base);
  return 0;
}
