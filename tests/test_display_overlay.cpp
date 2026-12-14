#include <cassert>
#include <cstdio>
#include <chrono>
#include <cstring>
#include <vector>
#include "display_overlay.h"
using namespace pne::gcn8;
int main() {
  // Device evidence 2026-12-08: God of War Ragnarok buffers.
  DisplaySurface s{(std::int32_t)0x88000000u, 0, 3840, 2160, 3840};
  assert(display_surface_qualified(s));
  // Offsets verified against OpenGNM sceGpaComputeSurfaceCoord
  // (DISPLAY_2D_THIN, 32bpp, 3840x2160) for base; Neo at
  // 3840 wide additionally carries the console-proven x
  // permutations (micro-tile order 0,2,3,1 and 32px block
  // pair swap in row bands 1/2 mod 4), so its expected
  // values are the OpenGNM offset of the permuted x.
  struct P { std::uint32_t x, y; std::uint64_t base, neo; };
  const P pts[] = {{0,0,0,0},{8,0,256,256},{16,0,768,768},
    {128,0,36864,69632},{0,8,16640,33024},{0,64,989184,12288},
    {100,100,983200,4256},{3839,2159,33395708,33407996}};
  for (const P& p : pts) {
    assert(display_pixel_offset(s, DisplayGpuMode::base, p.x, p.y) == p.base);
    assert(display_pixel_offset(s, DisplayGpuMode::neo, p.x, p.y) == p.neo);
  }
  // The Neo x permutations are 3840-wide only: a 1920-wide
  // Neo surface keeps the plain OpenGNM offsets.
  DisplaySurface hd = s; hd.width = 1920; hd.height = 1080;
  hd.pitch = 1920;
  assert(display_pixel_offset(hd, DisplayGpuMode::neo, 8, 0) == 512);
  assert(display_pixel_offset(hd, DisplayGpuMode::neo, 40, 40) ==
         44800);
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
  // Zero menu fields still run own neural at 1x.
  assert(display_enhance_packed_pixel(s.pixel_format, muted, off) !=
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
                                1000) == 1000);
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
  // Cached-offset blit (bubble deformation fix): offsets
  // equal display_pixel_offset for every bbox pixel, the
  // cached blit is byte-identical to the direct draw, and
  // out-of-range/unqualified input fails closed.
  {
    const std::uint32_t bx0 = 34, by0 = 34, bw = 155, bh = 155;
    static std::uint32_t offs[155 * 155];
    assert(display_overlay_build_offsets(
        s, DisplayGpuMode::neo, bx0, by0, bw, bh, offs));
    for (std::uint32_t r = 0; r < bh; ++r)
      for (std::uint32_t c = 0; c < bw; ++c)
        assert(offs[r * bw + c] ==
               display_pixel_offset(s, DisplayGpuMode::neo,
                                    bx0 + c, by0 + r));
    assert(display_overlay_build_offsets(
        s, DisplayGpuMode::base, bx0, by0, bw, bh, offs));
    for (std::uint32_t r = 0; r < bh; ++r)
      for (std::uint32_t c = 0; c < bw; ++c)
        assert(offs[r * bw + c] ==
               display_pixel_offset(s, DisplayGpuMode::base,
                                    bx0 + c, by0 + r));
    // Byte-identical blit, mixed alpha staging.
    static std::uint8_t mix[512 * 2160 * 4];
    for (std::uint32_t i = 0; i < 512u * 2160u; ++i) {
      mix[i * 4 + 0] = (std::uint8_t)(i * 7);
      mix[i * 4 + 1] = (std::uint8_t)(i * 13);
      mix[i * 4 + 2] = (std::uint8_t)(i * 29);
      mix[i * 4 + 3] = (std::uint8_t)((i % 3 == 0) ? 0
                                     : (i % 3 == 1) ? 128 : 255);
    }
    Rgba8Staging mstaging{mix, 512, 2160, 512 * 4};
    static std::uint8_t buf_direct[34 * 1024 * 1024];
    static std::uint8_t buf_cached[34 * 1024 * 1024];
    std::memset(buf_direct, 0x5a, sizeof(buf_direct));
    std::memcpy(buf_cached, buf_direct, sizeof(buf_direct));
    Rgba8Staging view{mix, 512, 192, 512 * 4};
    assert(display_overlay_build_offsets(
        s, DisplayGpuMode::neo, bx0, by0, bw, bh, offs));
    const std::uint32_t nd = display_overlay_draw(
        s, DisplayGpuMode::neo, buf_direct, sizeof(buf_direct),
        view);
    const std::uint32_t nc = display_overlay_draw_offsets(
        s, buf_cached, sizeof(buf_cached), mstaging, bx0, by0,
        bw, bh, offs);
    // Direct draw covers the whole 512-wide view; the cached
    // blit only the bubble bbox: same pixels inside the bbox.
    assert(nc > 0 && nc <= nd);
    for (std::uint32_t r = 0; r < bh; ++r)
      for (std::uint32_t c = 0; c < bw; ++c) {
        const std::uint64_t o = display_pixel_offset(
            s, DisplayGpuMode::neo, bx0 + c, by0 + r);
        std::uint32_t vd, vc;
        std::memcpy(&vd, buf_direct + o, 4);
        std::memcpy(&vc, buf_cached + o, 4);
        assert(vd == vc);
      }
    // Fail-closed: bbox past the surface, bad surface, null.
    assert(!display_overlay_build_offsets(s, DisplayGpuMode::neo,
                                          3800, 0, 155, 155, offs));
    assert(!display_overlay_build_offsets(bad, DisplayGpuMode::neo,
                                          bx0, by0, bw, bh, offs));
    assert(display_overlay_draw_offsets(
               s, buf_cached, sizeof(buf_cached), mstaging, bx0,
               by0, bw, bh, nullptr) == 0);
    assert(display_overlay_draw_offsets(
               s, buf_cached, sizeof(buf_cached), mstaging, 3800,
               0, bw, bh, offs) == 0);
  }
  // Sorted opaque writes (device 197644 us row-major blit):
  // strictly ascending offsets, byte-identical result to
  // the row-major blit for opaque staging, partial alpha
  // rejected, invalid list writes nothing, and the hot
  // store stream is far below 1 ms on host.
  {
    static std::uint8_t opaque[512 * 2160 * 4];
    for (std::uint32_t i = 0; i < 512u * 2160u; ++i) {
      opaque[i * 4 + 0] = (std::uint8_t)(i * 7);
      opaque[i * 4 + 1] = (std::uint8_t)(i * 13);
      opaque[i * 4 + 2] = (std::uint8_t)(i * 29);
      opaque[i * 4 + 3] = (i % 5 == 0) ? 0 : 255;
    }
    Rgba8Staging ostaging{opaque, 512, 2160, 512 * 4};
    static DisplayOverlayWrite writes[77 * 77];
    std::uint32_t count = 0;
    assert(display_overlay_build_sorted_writes(
        s, DisplayGpuMode::neo, ostaging, 17, 17, 77, 77, 17, 17,
        writes, 77 * 77, &count));
    assert(count > 4000 && count <= 77u * 77u);
    for (std::uint32_t i = 1; i < count; ++i)
      assert(writes[i].offset > writes[i - 1].offset);
    static std::uint8_t buf_row[34 * 1024 * 1024];
    static std::uint8_t buf_sorted[34 * 1024 * 1024];
    std::memset(buf_row, 0x5a, sizeof(buf_row));
    std::memcpy(buf_sorted, buf_row, sizeof(buf_row));
    static std::uint32_t offs77[77 * 77];
    assert(display_overlay_build_offsets(
        s, DisplayGpuMode::neo, 17, 17, 77, 77, offs77));
    assert(display_overlay_draw_offsets(
               s, buf_row, sizeof(buf_row), ostaging, 17, 17,
               77, 77, offs77) == count);
    const auto bt0 = std::chrono::steady_clock::now();
    assert(display_overlay_draw_sorted_writes(
               s, buf_sorted, sizeof(buf_sorted), writes,
               count) == count);
    const auto bt1 = std::chrono::steady_clock::now();
    const double blit_ms =
        std::chrono::duration<double, std::milli>(bt1 - bt0)
            .count();
    std::printf("sorted bubble blit %u writes host %.3f ms\n",
                count, blit_ms);
    assert(blit_ms < 1.0);
    assert(std::memcmp(buf_row, buf_sorted, sizeof(buf_row)) ==
           0);
    opaque[(17 * 512 + 17) * 4 + 3] = 128;
    assert(!display_overlay_build_sorted_writes(
        s, DisplayGpuMode::neo, ostaging, 17, 17, 77, 77, 17, 17,
        writes, 77 * 77, &count));
    opaque[(17 * 512 + 17) * 4 + 3] = 255;
    assert(display_overlay_build_sorted_writes(
        s, DisplayGpuMode::neo, ostaging, 17, 17, 77, 77, 17, 17,
        writes, 77 * 77, &count));
    // Sorted spans (in-game menu panel): same pixels as the
    // sorted writes, byte-identical result, fewer entries,
    // display origin honored (left panel / right bubble).
    {
      static DisplayOverlaySpan spans[77 * 77];
      std::uint32_t span_count = 0, span_pixels = 0;
      assert(display_overlay_build_sorted_spans(
          s, DisplayGpuMode::neo, ostaging, 17, 17, 77, 77,
          17, 17, spans, 77 * 77, &span_count, &span_pixels));
      assert(span_pixels == count);
      assert(span_count > 0 && span_count <= count);
      for (std::uint32_t i = 1; i < span_count; ++i)
        assert(spans[i].offset >=
               spans[i - 1].offset + spans[i - 1].count * 4);
      static std::uint8_t buf_spans[34 * 1024 * 1024];
      std::memset(buf_spans, 0x5a, sizeof(buf_spans));
      assert(display_overlay_draw_sorted_spans(
                 s, buf_spans, sizeof(buf_spans), spans,
                 span_count) == span_pixels);
      assert(std::memcmp(buf_spans, buf_sorted,
                         sizeof(buf_spans)) == 0);
      // Partial alpha builds a blended span (panel glass);
      // tiny capacity still rejects.
      opaque[(17 * 512 + 17) * 4 + 3] = 128;
      assert(display_overlay_build_sorted_spans(
          s, DisplayGpuMode::neo, ostaging, 17, 17, 77, 77,
          17, 17, spans, 77 * 77, &span_count, &span_pixels));
      bool blended = false;
      for (std::uint32_t i = 0; i < span_count; ++i)
        blended = blended || spans[i].alpha == 128;
      assert(blended);
      opaque[(17 * 512 + 17) * 4 + 3] = 255;
      assert(!display_overlay_build_sorted_spans(
          s, DisplayGpuMode::neo, ostaging, 17, 17, 77, 77,
          17, 17, spans, 4, &span_count, &span_pixels));
    }
    writes[count - 1].offset =
        (std::uint32_t)sizeof(buf_sorted);
    std::memset(buf_sorted, 0x5a, sizeof(buf_sorted));
    assert(display_overlay_draw_sorted_writes(
               s, buf_sorted, sizeof(buf_sorted), writes,
               count) == 0);
    assert(buf_sorted[0] == 0x5a &&
           buf_sorted[sizeof(buf_sorted) - 1] == 0x5a);
  }
  // Menu panel span capacity (bridge BSS cache, device
  // 2026-12-14 klog35: the old panel_px/2-span malloc
  // died pre-raster in the game process, attempts=867
  // drawn=0 reason=6 raster=0): the real panel raster
  // must fit the static 65536-span capacity (banded
  // build, 128-row temp) for every
  // theme/submenu, base and Neo, at 3840x2160 (960x1440
  // panel) -- measured max 39106 spans.
  {
    RenderMenuPanel panel{};
    assert(render_menu_panel_geometry(3840, 2160, &panel));
    assert(panel.w <= 960 && panel.h <= 1440);
    static std::uint8_t staging_px[960 * 1440 * 4];
    static DisplayOverlaySpan spans[65536];
    static DisplayOverlaySpan spans_temp[65536];
    for (int theme = 0; theme < 10; ++theme) {
      for (int sub = 0; sub < 3; ++sub) {
        RenderMenuState menu;
        menu.open = true;
        menu.pending = universal_default_render_config(1);
        menu.saved = menu.pending;
        menu.pending.menu_theme =
            static_cast<MenuTheme>(theme);
        if (sub == 1) { menu.themes_open = true;
                        menu.theme_cursor = 3; }
        if (sub == 2) menu.per_game_list_open = true;
        std::memset(staging_px, 0, panel.w * panel.h * 4);
        Rgba8Staging staging{staging_px, panel.w, panel.h,
                             panel.w * 4};
        const std::uint32_t written =
            render_menu_rasterize_panel(menu, &staging,
                                        3840, 2160);
        assert(written > 0);
        for (int gpu = 0; gpu < 2; ++gpu) {
          std::uint32_t span_count = 0, span_pixels = 0;
          assert(display_overlay_build_spans_banded(
              s, gpu ? DisplayGpuMode::neo
                     : DisplayGpuMode::base,
              staging, 0, 0, panel.w, panel.h, panel.x,
              panel.y, 128, spans_temp, 65536, spans, 65536,
              &span_count, &span_pixels));
          assert(span_pixels == written);
          assert(span_count <= 65536);
        }
      }
    }
  }
  // Bubble raster geometry is round: the non-transparent
  // set has a square bounding box, empty bbox corners (a
  // square fill would set them), and the four cardinal
  // extremes set. An ellipse/stretch would break the square
  // bbox; a square would fill the corners.
  {
    static std::uint8_t bpx[512 * 2160 * 4];
    FpsOverlay bo; bo.visible = true; bo.fps_x10 = 600;
    Rgba8Staging bs{bpx, 512, 2160, 512 * 4};
    assert(fps_bubble_rasterize(bo, &bs) > 0);
    std::uint32_t minx = 512, miny = 2160, maxx = 0, maxy = 0;
    auto alpha_at = [&](std::uint32_t x, std::uint32_t y) {
      return bpx[y * 512 * 4 + x * 4 + 3];
    };
    for (std::uint32_t y = 0; y < 2160; ++y)
      for (std::uint32_t x = 0; x < 512; ++x) {
        if (alpha_at(x, y) == 0) continue;
        if (x < minx) minx = x;
        if (x > maxx) maxx = x;
        if (y < miny) miny = y;
        if (y > maxy) maxy = y;
      }
    const std::uint32_t bw = maxx - minx + 1;
    const std::uint32_t bh = maxy - miny + 1;
    assert(bw == bh);  // square bbox: no stretch
    assert(alpha_at(minx, miny) == 0 &&
           alpha_at(maxx, miny) == 0 &&
           alpha_at(minx, maxy) == 0 &&
           alpha_at(maxx, maxy) == 0);  // corners empty: circle
    const std::uint32_t cx = (minx + maxx) / 2;
    const std::uint32_t cy = (miny + maxy) / 2;
    assert(alpha_at(cx, miny) != 0 && alpha_at(cx, maxy) != 0 &&
           alpha_at(minx, cy) != 0 && alpha_at(maxx, cy) != 0);
    assert(alpha_at(cx, cy) != 0);
  }
  // De-tile/re-tile roundtrip (FG synthesis seam): logical
  // pattern -> tiled storage -> logical is exact for both
  // layouts; short buffers fail closed writing nothing.
  {
    for (auto gpu : {DisplayGpuMode::base, DisplayGpuMode::neo}) {
      const DisplaySurface s{
          static_cast<std::int32_t>(0x88000000u), 0, 256, 128,
          256};
      std::vector<std::uint32_t> logical(256 * 128);
      for (std::uint32_t i = 0; i < logical.size(); ++i)
        logical[i] = 0xc0000000u | (i & 0x3fffffffu);
      std::vector<std::uint8_t> raw(display_surface_bytes(s),
                                    0xee);
      assert(display_retile_frame(s, gpu, logical.data(),
                                  logical.size() * 4u,
                                  raw.data(), raw.size()));
      std::vector<std::uint32_t> back(logical.size(), 0);
      assert(display_detile_frame(s, gpu, raw.data(),
                                  raw.size(), back.data(),
                                  back.size() * 4u));
      assert(back == logical);
      std::vector<std::uint32_t> untouched(logical.size(),
                                           0xdeadbeefu);
      assert(!display_detile_frame(s, gpu, raw.data(),
                                   raw.size() - 4,
                                   untouched.data(),
                                   untouched.size() * 4u));
      assert(untouched[0] == 0xdeadbeefu);
    }
  }
  std::printf("display_overlay ok neo=%llu base=%llu\n",
              (unsigned long long)neo, (unsigned long long)base);
  return 0;
}
