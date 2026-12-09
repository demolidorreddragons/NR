#include "display_overlay.h"
namespace pne::gcn8 {
namespace {
constexpr std::int32_t kFmtA2R10G10B10 = (std::int32_t)0x88000000u;
constexpr std::int32_t kFmtA8R8G8B8 = (std::int32_t)0x80000000u;
std::uint32_t bit(std::uint32_t v, int i) { return (v >> i) & 1u; }
}  // namespace
bool display_surface_qualified(const DisplaySurface& s) noexcept {
  if (s.pixel_format != kFmtA2R10G10B10 &&
      s.pixel_format != kFmtA8R8G8B8) return false;
  if (s.tiling_mode != 0 && s.tiling_mode != 1) return false;
  if (s.width < 64 || s.height < 64 || s.width > 7680 ||
      s.height > 4320 || s.pitch < s.width || s.pitch > 8192)
    return false;
  if (s.tiling_mode == 0 && (s.pitch % 128 != 0)) return false;
  return true;
}
std::uint32_t display_pack_pixel(std::int32_t format,
                                 std::uint32_t rgba) noexcept {
  const std::uint32_t r = rgba & 0xff, g = (rgba >> 8) & 0xff,
                      b = (rgba >> 16) & 0xff;
  if (format == kFmtA2R10G10B10)
    return 3u << 30 | ((r << 2 | r >> 6) << 20) |
           ((g << 2 | g >> 6) << 10) | (b << 2 | b >> 6);
  if (format == kFmtA8R8G8B8)
    return 0xff000000u | r << 16 | g << 8 | b;
  return 0;
}
std::uint64_t display_pixel_offset(const DisplaySurface& s,
                                   DisplayGpuMode gpu,
                                   std::uint32_t x,
                                   std::uint32_t y) noexcept {
  if (!display_surface_qualified(s) || x >= s.width || y >= s.height)
    return ~0ull;
  if (s.tiling_mode == 1)
    return ((std::uint64_t)y * s.pitch + x) * 4;
  // DISPLAY_2D_THIN, 32bpp. Base: 8 pipes, 16 banks, bank
  // height 1, macro aspect 2. Neo: 16 pipes, 8 banks, bank
  // height 2, macro aspect 1. (OpenGNM sceGpaGetTileInfo.)
  const bool neo = gpu == DisplayGpuMode::neo;
  const std::uint32_t pipes = neo ? 16 : 8;
  const std::uint32_t banks = neo ? 8 : 16;
  const std::uint32_t bank_h = neo ? 2 : 1;
  const std::uint32_t aspect = neo ? 1 : 2;
  const std::uint32_t macro_pitch = 8 * pipes * aspect;   // 128
  const std::uint32_t macro_height = 8 * bank_h * banks / aspect;
  const std::uint32_t padded_h =
      (s.height + macro_height - 1) / macro_height * macro_height;
  (void)padded_h;
  const std::uint64_t macro_bytes =
      256ull * (macro_pitch / 8) * (macro_height / 8) / (pipes * banks);
  const std::uint64_t macro_off =
      ((std::uint64_t)(y / macro_height) * (s.pitch / macro_pitch) +
       x / macro_pitch) * macro_bytes;
  // Display micro-tile pixel index (32bpp).
  const std::uint32_t idx = bit(x,0) | bit(x,1) << 1 | bit(y,0) << 2 |
                            bit(x,2) << 3 | bit(y,1) << 4 | bit(y,2) << 5;
  const std::uint32_t tile_row = (y / 8) % bank_h;
  const std::uint64_t total = macro_off + idx * 4 + tile_row * 256;
  // Pipe from coord.
  const std::uint32_t tx = x / 8, ty = y / 8;
  std::uint32_t pipe;
  if (neo)
    pipe = (bit(tx,1) ^ bit(ty,0)) | (bit(tx,0) ^ bit(ty,1)) << 1 |
           (bit(tx,2) ^ bit(ty,3)) << 2 | (bit(tx,3) ^ bit(ty,2)) << 3;
  else
    pipe = (bit(tx,0) ^ bit(ty,0) ^ bit(tx,1)) |
           (bit(tx,1) ^ bit(ty,1)) << 1 | (bit(tx,2) ^ bit(ty,2)) << 2;
  // Bank from coord.
  const std::uint32_t bx = tx / pipes, by = ty / bank_h;
  std::uint32_t bank;
  if (banks == 16)
    bank = (bit(bx,0) ^ bit(by,3)) | (bit(bx,1) ^ bit(by,2) ^ bit(by,3)) << 1 |
           (bit(bx,2) ^ bit(by,1)) << 2 | (bit(bx,3) ^ bit(by,0)) << 3;
  else
    bank = (bit(bx,0) ^ bit(by,2)) | (bit(bx,1) ^ bit(by,1) ^ bit(by,2)) << 1 |
           (bit(bx,2) ^ bit(by,0)) << 2;
  const std::uint32_t pipe_bits = neo ? 4 : 3;
  const std::uint32_t bank_bits = neo ? 3 : 4;
  return (total & 255) | (std::uint64_t)pipe << 8 |
         (std::uint64_t)bank << (8 + pipe_bits) |
         (total >> 8) << (8 + pipe_bits + bank_bits);
}
std::uint64_t display_layout_score(const DisplaySurface& s,
                                   DisplayGpuMode gpu,
                                   const std::uint8_t* buffer,
                                   std::uint64_t buffer_bytes) noexcept {
  if (!buffer || !display_surface_qualified(s)) return ~0ull;
  std::uint64_t score = 0;
  std::uint32_t samples = 0;
  // Dense sampling: with only ~650 samples the estimate noise
  // swamps the few-percent true-layout advantage on detailed
  // frames and the wrong layout can win; ~37k samples at 4K
  // is still trivial next to the enhance pass.
  for (std::uint32_t y = 64; y + 64 < s.height; y += 13)
    for (std::uint32_t x = 64; x + 64 < s.width; x += 17) {
      const std::uint64_t o = display_pixel_offset(s, gpu, x, y);
      const std::uint64_t ox = display_pixel_offset(s, gpu, x + 1, y);
      const std::uint64_t oy = display_pixel_offset(s, gpu, x, y + 1);
      if (o + 4 > buffer_bytes || ox + 4 > buffer_bytes ||
          oy + 4 > buffer_bytes) return ~0ull;
      auto px = [&](std::uint64_t off) {
        return (std::uint32_t)buffer[off] | buffer[off+1] << 8 |
               buffer[off+2] << 16 | (std::uint32_t)buffer[off+3] << 24;
      };
      const std::uint32_t a = px(o), b = px(ox), c = px(oy);
      for (int sh = 0; sh < 30; sh += 10) {
        int d1 = (int)((a >> sh) & 0x3ff) - (int)((b >> sh) & 0x3ff);
        int d2 = (int)((a >> sh) & 0x3ff) - (int)((c >> sh) & 0x3ff);
        score += (std::uint64_t)(d1 < 0 ? -d1 : d1) +
                 (std::uint64_t)(d2 < 0 ? -d2 : d2);
      }
      ++samples;
    }
  return samples ? score / samples : ~0ull;
}
bool display_enhance_enabled(const DisplayEnhanceParams& p) noexcept {
  return p.veil_reduction || p.vibrance || p.clarity ||
         p.deep_blacks || p.color_temperature;
}
namespace {
std::int32_t clamp_chan(std::int32_t v, std::int32_t mx) {
  return v < 0 ? 0 : (v > mx ? mx : v);
}
}  // namespace
std::uint32_t display_enhance_packed_pixel(
    std::int32_t format, std::uint32_t packed,
    const DisplayEnhanceParams& p) noexcept {
  std::int32_t r, g, b, mx;
  std::uint32_t alpha;
  if (format == kFmtA2R10G10B10) {
    mx = 1023; alpha = packed & 0xc0000000u;
    r = (packed >> 20) & 0x3ff; g = (packed >> 10) & 0x3ff;
    b = packed & 0x3ff;
  } else if (format == kFmtA8R8G8B8) {
    mx = 255; alpha = packed & 0xff000000u;
    r = (packed >> 16) & 0xff; g = (packed >> 8) & 0xff;
    b = packed & 0xff;
  } else return packed;
  if (!display_enhance_enabled(p)) return packed;
  // Color temperature: warm raises red, lowers blue.
  const std::int32_t temp = p.color_temperature * mx / 500;
  r += temp; b -= temp;
  // Veil + clarity: contrast around mid, light black lift-off
  // for veil only (keeps atmosphere, no fog removal).
  const std::int32_t factor =
      1000 + p.veil_reduction * 4 + p.clarity * 3;
  const std::int32_t veil_cut = p.veil_reduction * mx / 1000;
  const std::int32_t mid = mx / 2;
  std::int32_t ch[3] = {r, g, b};
  for (int i = 0; i < 3; ++i) {
    std::int32_t c = ch[i] - veil_cut;
    c = mid + (c - mid) * factor / 1000;
    // Deep blacks: proportional shadow darkening.
    if (c > 0 && c < mx)
      c -= c * (mx - c) / mx * p.deep_blacks / 200;
    ch[i] = clamp_chan(c, mx);
  }
  r = ch[0]; g = ch[1]; b = ch[2];
  // Vibrance: saturation gain damped on already-saturated and
  // skin-like pixels (menu skin/HUD protection intent).
  if (p.vibrance) {
    const std::int32_t avg = (r + g + b) / 3;
    const std::int32_t hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
    const std::int32_t lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
    std::int32_t excess = 6 * p.vibrance;  // permille over 1000
    if (hi - lo > mx / 2) excess /= 2;
    if (r > g && g > b && r - b > mx / 16 && r - b < mx / 2)
      excess = excess * 7 / 10;
    const std::int32_t gain = 1000 + excess;
    r = clamp_chan(avg + (r - avg) * gain / 1000, mx);
    g = clamp_chan(avg + (g - avg) * gain / 1000, mx);
    b = clamp_chan(avg + (b - avg) * gain / 1000, mx);
  }
  if (format == kFmtA2R10G10B10)
    return alpha | (std::uint32_t)r << 20 | (std::uint32_t)g << 10 |
           (std::uint32_t)b;
  return alpha | (std::uint32_t)r << 16 | (std::uint32_t)g << 8 |
         (std::uint32_t)b;
}
std::uint64_t display_surface_bytes(const DisplaySurface& s) noexcept {
  if (!display_surface_qualified(s)) return 0;
  const std::uint32_t padded_h =
      s.tiling_mode == 1 ? s.height : (s.height + 127) / 128 * 128;
  return (std::uint64_t)s.pitch * padded_h * 4;
}
std::uint32_t display_enhance_buffer(const DisplaySurface& s,
                                     std::uint8_t* buffer,
                                     std::uint64_t buffer_bytes,
                                     const DisplayEnhanceParams& p,
                                     std::uint64_t start_pixel,
                                     std::uint64_t max_pixels) noexcept {
  return display_enhance_buffer_timed(s, buffer, buffer_bytes, p,
                                      start_pixel, max_pixels, 0,
                                      nullptr, nullptr, nullptr);
}
std::uint32_t display_enhance_buffer_timed(
    const DisplaySurface& s, std::uint8_t* buffer,
    std::uint64_t buffer_bytes, const DisplayEnhanceParams& p,
    std::uint64_t start_pixel, std::uint64_t max_pixels,
    std::uint32_t cap_us, DisplayClockUsFn now_us, void* clock_ctx,
    std::uint32_t* elapsed_us_out) noexcept {
  if (elapsed_us_out) *elapsed_us_out = 0;
  if (!buffer || !display_enhance_enabled(p) ||
      !display_surface_qualified(s) || max_pixels == 0)
    return 0;
  if (cap_us && !now_us) return 0;  // capped pass needs a clock
  const std::uint64_t t0 = now_us ? now_us(clock_ctx) : 0;
  std::uint64_t total = display_surface_bytes(s) / 4;
  if (total > buffer_bytes / 4) total = buffer_bytes / 4;
  if (start_pixel >= total) return 0;
  std::uint64_t count = total - start_pixel;
  if (count > max_pixels) count = max_pixels;
  // Per-channel curve (temperature/veil/clarity/blacks) as
  // LUTs; only vibrance runs per pixel. Sequential raw scan,
  // no volatile: same CPU buffer the overlay already writes.
  const bool ten_bit = s.pixel_format == kFmtA2R10G10B10;
  const std::int32_t mx = ten_bit ? 1023 : 255;
  std::uint16_t lut[3][1024];
  for (int ch = 0; ch < 3; ++ch)
    for (std::int32_t v = 0; v <= mx; ++v) {
      std::int32_t c = v;
      if (ch == 0) c += p.color_temperature * mx / 500;
      if (ch == 2) c -= p.color_temperature * mx / 500;
      const std::int32_t factor =
          1000 + p.veil_reduction * 4 + p.clarity * 3;
      c -= p.veil_reduction * mx / 1000;
      c = mx / 2 + (c - mx / 2) * factor / 1000;
      if (c > 0 && c < mx)
        c -= c * (mx - c) / mx * p.deep_blacks / 200;
      lut[ch][v] = (std::uint16_t)clamp_chan(c, mx);
    }
  std::uint32_t* px = (std::uint32_t*)buffer + start_pixel;
  const std::int32_t vib = 6 * p.vibrance;
  // Vibrance gains (x1024) for sat/skin damping variants.
  std::int32_t gains[4];
  for (int i = 0; i < 4; ++i) {
    std::int32_t excess = vib;
    if (i & 1) excess /= 2;
    if (i & 2) excess = excess * 7 / 10;
    gains[i] = 1024 + excess * 1024 / 1000;
  }
  std::uint64_t done = 0;
  for (std::uint64_t i = 0; i < count; ++i) {
    // Hard cap: checked every 512 px (clock call cost is
    // negligible next to 512 WC read+writes); overshoot is at
    // most one 512-px chunk past cap_us.
    if (cap_us && i && (i & 511) == 0 &&
        now_us(clock_ctx) - t0 >= cap_us)
      break;
    const std::uint32_t v = px[i];
    std::int32_t r, g, b;
    std::uint32_t alpha;
    if (ten_bit) {
      alpha = v & 0xc0000000u;
      r = lut[0][(v >> 20) & 0x3ff]; g = lut[1][(v >> 10) & 0x3ff];
      b = lut[2][v & 0x3ff];
    } else {
      alpha = v & 0xff000000u;
      r = lut[0][(v >> 16) & 0xff]; g = lut[1][(v >> 8) & 0xff];
      b = lut[2][v & 0xff];
    }
    if (vib) {
      const std::int32_t avg = (r + g + b) / 3;
      const std::int32_t hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
      const std::int32_t lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
      int variant = 0;
      if (hi - lo > mx / 2) variant |= 1;
      if (r > g && g > b && r - b > mx / 16 && r - b < mx / 2)
        variant |= 2;
      const std::int32_t gain = gains[variant];
      r = clamp_chan(avg + ((r - avg) * gain >> 10), mx);
      g = clamp_chan(avg + ((g - avg) * gain >> 10), mx);
      b = clamp_chan(avg + ((b - avg) * gain >> 10), mx);
    }
    px[i] = ten_bit ? alpha | (std::uint32_t)r << 20 |
                          (std::uint32_t)g << 10 | (std::uint32_t)b
                    : alpha | (std::uint32_t)r << 16 |
                          (std::uint32_t)g << 8 | (std::uint32_t)b;
    done = i + 1;
  }
  if (elapsed_us_out && now_us) {
    const std::uint64_t dt = now_us(clock_ctx) - t0;
    *elapsed_us_out = dt > 0xffffffffull ? 0xffffffffu
                                         : (std::uint32_t)dt;
  }
  return (std::uint32_t)done;
}
std::uint32_t display_read_tile_rgba8(const DisplaySurface& s,
                                      DisplayGpuMode gpu,
                                      const std::uint8_t* buffer,
                                      std::uint64_t buffer_bytes,
                                      std::uint32_t x, std::uint32_t y,
                                      std::uint32_t width,
                                      std::uint32_t height,
                                      std::uint8_t* out_rgba8,
                                      std::uint32_t out_stride) noexcept {
  if (!buffer || !out_rgba8 || width == 0 || height == 0 ||
      width > 256 || height > 256 || out_stride < width * 4 ||
      x + width > s.width || y + height > s.height ||
      !display_surface_qualified(s))
    return 0;
  for (std::uint32_t row = 0; row < height; ++row)
    for (std::uint32_t col = 0; col < width; ++col) {
      const std::uint64_t off =
          display_pixel_offset(s, gpu, x + col, y + row);
      if (off == ~0ull || off + 4 > buffer_bytes) return 0;
      const std::uint32_t v = (std::uint32_t)buffer[off] |
          buffer[off+1] << 8 | buffer[off+2] << 16 |
          (std::uint32_t)buffer[off+3] << 24;
      std::uint8_t* dst = out_rgba8 + row * out_stride + col * 4;
      if (s.pixel_format == kFmtA2R10G10B10) {
        dst[0] = (std::uint8_t)(((v >> 20) & 0x3ff) >> 2);
        dst[1] = (std::uint8_t)(((v >> 10) & 0x3ff) >> 2);
        dst[2] = (std::uint8_t)((v & 0x3ff) >> 2);
      } else {
        dst[0] = (std::uint8_t)(v >> 16);
        dst[1] = (std::uint8_t)(v >> 8);
        dst[2] = (std::uint8_t)v;
      }
      dst[3] = 255;
    }
  return width * height;
}
std::uint32_t display_overlay_draw(const DisplaySurface& s,
                                   DisplayGpuMode gpu,
                                   std::uint8_t* buffer,
                                   std::uint64_t buffer_bytes,
                                   const Rgba8Staging& staging) noexcept {
  if (!buffer || !staging.pixels || !display_surface_qualified(s))
    return 0;
  std::uint32_t written = 0;
  const std::uint32_t w = staging.width < s.width ? staging.width : s.width;
  const std::uint32_t h = staging.height < s.height ? staging.height : s.height;
  for (std::uint32_t y = 0; y < h; ++y)
    for (std::uint32_t x = 0; x < w; ++x) {
      const std::uint8_t* p = staging.pixels + y * staging.stride_bytes + x * 4;
      if (p[3] == 0) continue;
      const std::uint64_t off = display_pixel_offset(s, gpu, x, y);
      if (off == ~0ull || off + 4 > buffer_bytes) return written;
      const std::uint32_t rgba = p[0] | p[1] << 8 | p[2] << 16 |
                                 (std::uint32_t)p[3] << 24;
      volatile std::uint32_t* dst =
          (volatile std::uint32_t*)(buffer + off);
      std::uint32_t out_rgba = rgba;
      if (p[3] != 255) {  // alpha-blend over displayed pixel
        const std::uint32_t cur = *dst;
        std::uint32_t cr, cg, cb;
        if (s.pixel_format == kFmtA2R10G10B10) {
          cr = ((cur >> 20) & 0x3ff) >> 2;
          cg = ((cur >> 10) & 0x3ff) >> 2;
          cb = (cur & 0x3ff) >> 2;
        } else {
          cr = (cur >> 16) & 0xff; cg = (cur >> 8) & 0xff;
          cb = cur & 0xff;
        }
        const std::uint32_t a = p[3];
        out_rgba = (p[0] * a + cr * (255 - a)) / 255 |
                   ((p[1] * a + cg * (255 - a)) / 255) << 8 |
                   ((p[2] * a + cb * (255 - a)) / 255) << 16 |
                   255u << 24;
      }
      const std::uint32_t packed =
          display_pack_pixel(s.pixel_format, out_rgba);
      if (!packed) return written;
      *dst = packed;
      ++written;
    }
  return written;
}
}  // namespace pne::gcn8
