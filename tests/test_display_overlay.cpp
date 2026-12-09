#include <cassert>
#include <cstdio>
#include <chrono>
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
  // Image enhance: preset changes a muted pixel, gray stays
  // near-gray, alpha preserved, disabled/unknown = identity.
  const DisplayEnhanceParams preset{25, 35, 40, 25, 0};
  const std::uint32_t muted =
      display_pack_pixel(s.pixel_format, 0xff6a5a4au);
  const std::uint32_t enhanced =
      display_enhance_packed_pixel(s.pixel_format, muted, preset);
  assert(enhanced != muted);
  assert((enhanced & 0xc0000000u) == (muted & 0xc0000000u));
  auto spread = [](std::uint32_t v) {
    int r=(v>>20)&0x3ff, g=(v>>10)&0x3ff, b=v&0x3ff;
    int hi=r>g?(r>b?r:b):(g>b?g:b), lo=r<g?(r<b?r:b):(g<b?g:b);
    return hi-lo;
  };
  assert(spread(enhanced) > spread(muted));  // vibrance
  const std::uint32_t gray =
      display_pack_pixel(s.pixel_format, 0xff808080u);
  assert(spread(display_enhance_packed_pixel(
             s.pixel_format, gray, preset)) <= 2);
  const DisplayEnhanceParams off{};
  assert(display_enhance_packed_pixel(s.pixel_format, muted, off) ==
         muted);
  assert(display_enhance_packed_pixel(0, muted, preset) == muted);
  // Deep blacks darken shadows; warm temperature shifts R/B.
  const std::uint32_t dark =
      display_pack_pixel(s.pixel_format, 0xff202020u);
  const DisplayEnhanceParams blacks{0,0,0,100,0};
  assert(((display_enhance_packed_pixel(s.pixel_format, dark,
              blacks) >> 20) & 0x3ff) < ((dark >> 20) & 0x3ff));
  const DisplayEnhanceParams warm{0,0,0,0,50};
  const std::uint32_t warmed =
      display_enhance_packed_pixel(s.pixel_format, gray, warm);
  assert(((warmed>>20)&0x3ff) > ((warmed)&0x3ff));
  // Buffer pass: budget cap, fail-closed, surface bytes.
  assert(display_surface_bytes(s) == 3840ull * 2176 * 4);
  std::memset(buf, 0x5a, sizeof(buf));
  assert(display_enhance_buffer(s, buf, sizeof(buf), preset, 0,
                                1000) == 1000);
  assert(display_enhance_buffer(s, buf, sizeof(buf), off, 0,
                                1000) == 0);
  assert(display_enhance_buffer(bad, buf, sizeof(buf), preset, 0,
                                1000) == 0);
  assert(display_enhance_buffer(s, buf, sizeof(buf), preset,
                                ~0ull - 1, 1000) == 0);
  // Timed pass: hard cap stops early, elapsed reported, and
  // a capped pass without a clock fails closed.
  struct FakeClock { std::uint64_t t = 0, step = 100; };
  FakeClock fc;
  auto fake_now = [](void* ctx) noexcept -> std::uint64_t {
    auto* c = (FakeClock*)ctx;
    return c->t += c->step;
  };
  std::uint32_t elapsed = 0;
  const std::uint32_t capped = display_enhance_buffer_timed(
      s, buf, sizeof(buf), preset, 0, 1000000, 1500, fake_now,
      &fc, &elapsed);
  assert(capped > 0 && capped < 100000 && elapsed >= 1500);
  assert(display_enhance_buffer_timed(s, buf, sizeof(buf),
             preset, 0, 1000, 1500, nullptr, nullptr,
             &elapsed) == 0);
  // Tile read through Neo layout (neural read path).
  std::memset(buf, 0, sizeof(buf));
  const std::uint32_t red =
      display_pack_pixel(s.pixel_format, 0xff0000ffu);
  std::memcpy(buf + display_pixel_offset(s, DisplayGpuMode::neo,
                                         100, 100), &red, 4);
  std::uint8_t tile[16 * 16 * 4] = {};
  assert(display_read_tile_rgba8(s, DisplayGpuMode::neo, buf,
             sizeof(buf), 96, 96, 16, 16, tile, 64) == 256);
  assert(tile[(4*16+4)*4] == 255 && tile[(4*16+4)*4+3] == 255);
  assert(display_read_tile_rgba8(s, DisplayGpuMode::neo, buf,
             sizeof(buf), 3830, 0, 16, 16, tile, 64) == 0);
  assert(display_read_tile_rgba8(s, DisplayGpuMode::neo, buf,
             sizeof(buf), 0, 0, 300, 16, tile, 64) == 0);
  // Host cost of a full 4K-surface pointwise pass (printed,
  // not asserted: PS4 Jaguar/WC memory will be far slower).
  std::memset(buf, 0x5a, sizeof(buf));
  const auto t0 = std::chrono::steady_clock::now();
  const std::uint32_t done = display_enhance_buffer(
      s, buf, sizeof(buf), preset, 0, ~0ull);
  const auto t1 = std::chrono::steady_clock::now();
  std::printf("enhance full surface %u px host %.2f ms\n", done,
      std::chrono::duration<double, std::milli>(t1 - t0).count());
  assert(done == 3840u * 2176u);
  std::printf("display_overlay ok neo=%llu base=%llu\n",
              (unsigned long long)neo, (unsigned long long)base);
  return 0;
}
