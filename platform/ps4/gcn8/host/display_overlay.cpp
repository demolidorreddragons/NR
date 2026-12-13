#include "display_overlay.h"
namespace pne::gcn8 {
namespace {
constexpr std::int32_t kFmtA2R10G10B10 =
    static_cast<std::int32_t>(0x88000000u);
constexpr std::int32_t kFmtA8R8G8B8 =
    static_cast<std::int32_t>(0x80000000u);
constexpr std::uint64_t kInvalidOffset = ~std::uint64_t{0};
constexpr std::uint32_t kMinSurfaceSide = 64;
constexpr std::uint32_t kMaxSurfaceWidth = 7680;
constexpr std::uint32_t kMaxSurfaceHeight = 4320;
constexpr std::uint32_t kMaxSurfacePitch = 8192;
constexpr std::uint32_t kTiledPitchAlignment = 128;
constexpr std::uint32_t kTiledHeightAlignment = 128;
constexpr std::uint32_t kBytesPerPixel = 4;
constexpr std::uint32_t kAlphaMask10 = 0xc0000000u;
constexpr std::uint32_t kAlphaMask8 = 0xff000000u;
constexpr std::uint32_t kOpaqueAlpha10 = 3u << 30;
// Layout-score sampling grid (see display_layout_score).
constexpr std::uint32_t kScoreMargin = 64;
constexpr std::uint32_t kScoreStepX = 17;
constexpr std::uint32_t kScoreStepY = 13;
constexpr std::uint32_t kMaxTileSide = 256;
// Enhance hard-cap clock check interval, in pixels.
constexpr std::uint64_t kEnhanceClockCheckPx = 512;

std::uint32_t bit(std::uint32_t v, int i) { return (v >> i) & 1u; }

std::uint32_t load_u32(const std::uint8_t* buffer,
                       std::uint64_t off) {
  return static_cast<std::uint32_t>(buffer[off]) |
         buffer[off + 1] << 8 | buffer[off + 2] << 16 |
         static_cast<std::uint32_t>(buffer[off + 3]) << 24;
}

// Native-depth channel unpack/pack for the two qualified
// formats; false/0 for anything else (fail-closed).
bool unpack_channels(std::int32_t format, std::uint32_t packed,
                     std::uint32_t* alpha, std::int32_t* r,
                     std::int32_t* g, std::int32_t* b,
                     std::int32_t* max_value) {
  if (format == kFmtA2R10G10B10) {
    *max_value = 1023;
    *alpha = packed & kAlphaMask10;
    *r = static_cast<std::int32_t>((packed >> 20) & 0x3ff);
    *g = static_cast<std::int32_t>((packed >> 10) & 0x3ff);
    *b = static_cast<std::int32_t>(packed & 0x3ff);
    return true;
  }
  if (format == kFmtA8R8G8B8) {
    *max_value = 255;
    *alpha = packed & kAlphaMask8;
    *r = static_cast<std::int32_t>((packed >> 16) & 0xff);
    *g = static_cast<std::int32_t>((packed >> 8) & 0xff);
    *b = static_cast<std::int32_t>(packed & 0xff);
    return true;
  }
  return false;
}
std::uint32_t pack_channels(std::int32_t format,
                            std::uint32_t alpha, std::int32_t r,
                            std::int32_t g, std::int32_t b) {
  if (format == kFmtA2R10G10B10)
    return alpha | static_cast<std::uint32_t>(r) << 20 |
           static_cast<std::uint32_t>(g) << 10 |
           static_cast<std::uint32_t>(b);
  return alpha | static_cast<std::uint32_t>(r) << 16 |
         static_cast<std::uint32_t>(g) << 8 |
         static_cast<std::uint32_t>(b);
}
// 8-bit view of a packed pixel (10-bit channels truncated).
void unpack_rgb8(std::int32_t format, std::uint32_t packed,
                 std::uint32_t* r, std::uint32_t* g,
                 std::uint32_t* b) {
  if (format == kFmtA2R10G10B10) {
    *r = ((packed >> 20) & 0x3ff) >> 2;
    *g = ((packed >> 10) & 0x3ff) >> 2;
    *b = (packed & 0x3ff) >> 2;
  } else {
    *r = (packed >> 16) & 0xff;
    *g = (packed >> 8) & 0xff;
    *b = packed & 0xff;
  }
}

std::int32_t clamp_chan(std::int32_t v, std::int32_t mx) {
  return v < 0 ? 0 : (v > mx ? mx : v);
}

// Single source of the enhance formula. Per-channel curve:
// color temperature (warm raises red, lowers blue), veil +
// clarity contrast around mid with a light veil cut (keeps
// atmosphere, no fog removal), deep-blacks shadow darkening.
// The timed buffer pass builds its LUTs from this function;
// the packed-pixel reference applies it directly.
std::int32_t enhance_channel(std::int32_t v, int channel,
                             std::int32_t mx,
                             const DisplayEnhanceParams& p) {
  std::int32_t c = v;
  if (channel == 0) c += p.color_temperature * mx / 500;
  if (channel == 2) c -= p.color_temperature * mx / 500;
  const std::int32_t factor =
      1000 + p.veil_reduction * 4 + p.clarity * 3;
  c -= p.veil_reduction * mx / 1000;
  const std::int32_t mid = mx / 2;
  c = mid + (c - mid) * factor / 1000;
  if (c > 0 && c < mx)
    c -= c * (mx - c) / mx * p.deep_blacks / 200;
  return clamp_chan(c, mx);
}
// Vibrance damping variant: bit0 already saturated, bit1
// skin-like (menu skin/HUD protection intent).
int vibrance_variant(std::int32_t r, std::int32_t g,
                     std::int32_t b, std::int32_t mx) {
  const std::int32_t hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
  const std::int32_t lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
  int variant = 0;
  if (hi - lo > mx / 2) variant |= 1;
  if (r > g && g > b && r - b > mx / 16 && r - b < mx / 2)
    variant |= 2;
  return variant;
}
// Saturation excess (permille over 1000) for a variant.
std::int32_t vibrance_excess(std::uint8_t vibrance, int variant) {
  std::int32_t excess = 6 * vibrance;
  if (variant & 1) excess /= 2;
  if (variant & 2) excess = excess * 7 / 10;
  return excess;
}
struct Rgb {
  std::int32_t r, g, b;
};
// Apply vibrance gain around the channel average. The packed
// reference divides by 1000; the timed hot loop uses the
// equivalent x1024 fixed-point gain with a shift. Both gains
// derive from vibrance_excess above; only the fixed-point
// representation differs.
Rgb apply_vibrance(Rgb in, std::int32_t mx, std::int32_t gain,
                   bool fixed_point_1024) {
  const std::int32_t avg = (in.r + in.g + in.b) / 3;
  auto scale = [&](std::int32_t c) {
    const std::int32_t delta = (c - avg) * gain;
    return clamp_chan(
        avg + (fixed_point_1024 ? delta >> 10 : delta / 1000), mx);
  };
  return Rgb{scale(in.r), scale(in.g), scale(in.b)};
}
}  // namespace
bool display_surface_qualified(const DisplaySurface& s) noexcept {
  if (s.pixel_format != kFmtA2R10G10B10 &&
      s.pixel_format != kFmtA8R8G8B8) return false;
  if (s.tiling_mode != 0 && s.tiling_mode != 1) return false;
  if (s.width < kMinSurfaceSide || s.height < kMinSurfaceSide ||
      s.width > kMaxSurfaceWidth || s.height > kMaxSurfaceHeight ||
      s.pitch < s.width || s.pitch > kMaxSurfacePitch)
    return false;
  if (s.tiling_mode == 0 && (s.pitch % kTiledPitchAlignment != 0))
    return false;
  return true;
}
std::uint32_t display_pack_pixel(std::int32_t format,
                                 std::uint32_t rgba) noexcept {
  const std::uint32_t r = rgba & 0xff, g = (rgba >> 8) & 0xff,
                      b = (rgba >> 16) & 0xff;
  if (format == kFmtA2R10G10B10)
    return kOpaqueAlpha10 | ((r << 2 | r >> 6) << 20) |
           ((g << 2 | g >> 6) << 10) | (b << 2 | b >> 6);
  if (format == kFmtA8R8G8B8)
    return kAlphaMask8 | r << 16 | g << 8 | b;
  return 0;
}
std::uint64_t display_pixel_offset(const DisplaySurface& s,
                                   DisplayGpuMode gpu,
                                   std::uint32_t x,
                                   std::uint32_t y) noexcept {
  if (!display_surface_qualified(s) || x >= s.width || y >= s.height)
    return kInvalidOffset;
  if (s.tiling_mode == 1)
    return (static_cast<std::uint64_t>(y) * s.pitch + x) *
           kBytesPerPixel;
  // PS4 Pro 3840-wide DISPLAY_2D_THIN in Neo mode does not
  // follow the plain address-library layout: a raw display
  // dump solved on console (reference GoldHEN overlay,
  // 2026-10-27) shows two x permutations on top of it --
  // the 8x8 micro-tiles of each group of four tile columns
  // are ordered 0,2,3,1, and in 32-pixel row bands 1 and 2
  // (mod 4) the 32-pixel blocks swap in pairs. Without them
  // every 8x8 block of the bubble lands in the wrong column
  // group and the circle shows scrambled ("toda deformada",
  // device 2026-12-12/13: 3840x2160 tiling=0, Neo layout
  // locked, draw_delay ~77us, draw ~90us -- fast, yet
  // deformed). 1080p Neo is not assumed: there the plain
  // layout is only a detection candidate in the reference,
  // so the permutation applies to 3840-wide surfaces only.
  if (gpu == DisplayGpuMode::neo && s.width == 3840) {
    const std::uint32_t band = (y >> 5) & 3u;
    if (band == 1 || band == 2) x ^= 32u;
    static constexpr std::uint32_t kTileOrder[4] = {0, 2, 3, 1};
    const std::uint32_t tile = x >> 3;
    x = (((tile & ~3u) + kTileOrder[tile & 3u]) << 3) | (x & 7u);
  }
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
  const std::uint64_t macro_bytes =
      256ull * (macro_pitch / 8) * (macro_height / 8) / (pipes * banks);
  const std::uint64_t macro_off =
      (static_cast<std::uint64_t>(y / macro_height) *
           (s.pitch / macro_pitch) +
       x / macro_pitch) *
      macro_bytes;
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
  return (total & 255) | static_cast<std::uint64_t>(pipe) << 8 |
         static_cast<std::uint64_t>(bank) << (8 + pipe_bits) |
         (total >> 8) << (8 + pipe_bits + bank_bits);
}
std::uint64_t display_layout_score(const DisplaySurface& s,
                                   DisplayGpuMode gpu,
                                   const std::uint8_t* buffer,
                                   std::uint64_t buffer_bytes) noexcept {
  if (!buffer || !display_surface_qualified(s)) return kInvalidOffset;
  std::uint64_t score = 0;
  std::uint32_t samples = 0;
  // Dense sampling: with only ~650 samples the estimate noise
  // swamps the few-percent true-layout advantage on detailed
  // frames and the wrong layout can win; ~37k samples at 4K
  // is still trivial next to the enhance pass.
  for (std::uint32_t y = kScoreMargin;
       y + kScoreMargin < s.height; y += kScoreStepY)
    for (std::uint32_t x = kScoreMargin;
         x + kScoreMargin < s.width; x += kScoreStepX) {
      const std::uint64_t o = display_pixel_offset(s, gpu, x, y);
      const std::uint64_t ox = display_pixel_offset(s, gpu, x + 1, y);
      const std::uint64_t oy = display_pixel_offset(s, gpu, x, y + 1);
      if (o + kBytesPerPixel > buffer_bytes ||
          ox + kBytesPerPixel > buffer_bytes ||
          oy + kBytesPerPixel > buffer_bytes)
        return kInvalidOffset;
      const std::uint32_t a = load_u32(buffer, o);
      const std::uint32_t b = load_u32(buffer, ox);
      const std::uint32_t c = load_u32(buffer, oy);
      for (int sh = 0; sh < 30; sh += 10) {
        int d1 = (int)((a >> sh) & 0x3ff) - (int)((b >> sh) & 0x3ff);
        int d2 = (int)((a >> sh) & 0x3ff) - (int)((c >> sh) & 0x3ff);
        score += static_cast<std::uint64_t>(d1 < 0 ? -d1 : d1) +
                 static_cast<std::uint64_t>(d2 < 0 ? -d2 : d2);
      }
      ++samples;
    }
  return samples ? score / samples : kInvalidOffset;
}
bool display_enhance_enabled(const DisplayEnhanceParams& p) noexcept {
  return p.veil_reduction || p.vibrance || p.clarity ||
         p.deep_blacks || p.color_temperature;
}
std::uint32_t display_enhance_packed_pixel(
    std::int32_t format, std::uint32_t packed,
    const DisplayEnhanceParams& p) noexcept {
  std::uint32_t alpha = 0;
  std::int32_t r = 0, g = 0, b = 0, mx = 0;
  if (!unpack_channels(format, packed, &alpha, &r, &g, &b, &mx))
    return packed;
  if (!display_enhance_enabled(p)) return packed;
  Rgb rgb{enhance_channel(r, 0, mx, p), enhance_channel(g, 1, mx, p),
          enhance_channel(b, 2, mx, p)};
  if (p.vibrance) {
    const std::int32_t gain =
        1000 + vibrance_excess(p.vibrance,
                               vibrance_variant(rgb.r, rgb.g, rgb.b, mx));
    rgb = apply_vibrance(rgb, mx, gain, /*fixed_point_1024=*/false);
  }
  return pack_channels(format, alpha, rgb.r, rgb.g, rgb.b);
}
std::uint64_t display_surface_bytes(const DisplaySurface& s) noexcept {
  if (!display_surface_qualified(s)) return 0;
  const std::uint32_t padded_h =
      s.tiling_mode == 1
          ? s.height
          : (s.height + kTiledHeightAlignment - 1) /
                kTiledHeightAlignment * kTiledHeightAlignment;
  return static_cast<std::uint64_t>(s.pitch) * padded_h *
         kBytesPerPixel;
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
  std::uint64_t total = display_surface_bytes(s) / kBytesPerPixel;
  if (total > buffer_bytes / kBytesPerPixel)
    total = buffer_bytes / kBytesPerPixel;
  if (start_pixel >= total) return 0;
  std::uint64_t count = total - start_pixel;
  if (count > max_pixels) count = max_pixels;
  // Per-channel LUTs built from the single-source curve
  // (enhance_channel); only vibrance runs per pixel.
  // Sequential raw scan, no volatile: same CPU buffer the
  // overlay already writes.
  const bool ten_bit = s.pixel_format == kFmtA2R10G10B10;
  const std::int32_t mx = ten_bit ? 1023 : 255;
  // LUT/gains cached across flips (params are stable in a
  // session): rebuilding 3x1024 enhance_channel entries with
  // divisions every flip burned part of the measured cap
  // before any pixel was processed. Single hook thread;
  // keyed on every param + depth, rebuilt on any change.
  struct EnhanceLutCache {
    DisplayEnhanceParams params{};
    bool ten_bit = false;
    bool valid = false;
    std::uint16_t lut[3][1024];
    std::int32_t gains[4];
  };
  static EnhanceLutCache cache;
  const bool same_params =
      cache.valid && cache.ten_bit == ten_bit &&
      cache.params.veil_reduction == p.veil_reduction &&
      cache.params.vibrance == p.vibrance &&
      cache.params.clarity == p.clarity &&
      cache.params.deep_blacks == p.deep_blacks &&
      cache.params.color_temperature == p.color_temperature;
  if (!same_params) {
    for (int ch = 0; ch < 3; ++ch)
      for (std::int32_t v = 0; v <= mx; ++v)
        cache.lut[ch][v] =
            static_cast<std::uint16_t>(enhance_channel(v, ch, mx, p));
    // Vibrance x1024 fixed-point gains per damping variant,
    // derived from the same vibrance_excess as the reference.
    for (int variant = 0; variant < 4; ++variant)
      cache.gains[variant] =
          1024 + vibrance_excess(p.vibrance, variant) * 1024 / 1000;
    cache.params = p;
    cache.ten_bit = ten_bit;
    cache.valid = true;
  }
  const auto& lut = cache.lut;
  const std::int32_t* gains = cache.gains;
  std::uint32_t* px =
      reinterpret_cast<std::uint32_t*>(buffer) + start_pixel;
  const std::int32_t vib = 6 * p.vibrance;
  std::uint64_t done = 0;
  for (std::uint64_t i = 0; i < count; ++i) {
    // Hard cap: clock checked every kEnhanceClockCheckPx
    // pixels (call cost negligible next to that many WC
    // read+writes); overshoot is at most one chunk past cap.
    if (cap_us && i && (i & (kEnhanceClockCheckPx - 1)) == 0 &&
        now_us(clock_ctx) - t0 >= cap_us)
      break;
    const std::uint32_t v = px[i];
    Rgb rgb;
    std::uint32_t alpha;
    if (ten_bit) {
      alpha = v & kAlphaMask10;
      rgb = Rgb{lut[0][(v >> 20) & 0x3ff], lut[1][(v >> 10) & 0x3ff],
                lut[2][v & 0x3ff]};
    } else {
      alpha = v & kAlphaMask8;
      rgb = Rgb{lut[0][(v >> 16) & 0xff], lut[1][(v >> 8) & 0xff],
                lut[2][v & 0xff]};
    }
    if (vib)
      rgb = apply_vibrance(
          rgb, mx, gains[vibrance_variant(rgb.r, rgb.g, rgb.b, mx)],
          /*fixed_point_1024=*/true);
    px[i] = pack_channels(s.pixel_format, alpha, rgb.r, rgb.g, rgb.b);
    done = i + 1;
  }
  if (elapsed_us_out && now_us) {
    const std::uint64_t dt = now_us(clock_ctx) - t0;
    *elapsed_us_out = dt > 0xffffffffull
                          ? 0xffffffffu
                          : static_cast<std::uint32_t>(dt);
  }
  return static_cast<std::uint32_t>(done);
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
      width > kMaxTileSide || height > kMaxTileSide ||
      out_stride < width * kBytesPerPixel ||
      x + width > s.width || y + height > s.height ||
      !display_surface_qualified(s))
    return 0;
  for (std::uint32_t row = 0; row < height; ++row)
    for (std::uint32_t col = 0; col < width; ++col) {
      const std::uint64_t off =
          display_pixel_offset(s, gpu, x + col, y + row);
      if (off == kInvalidOffset || off + kBytesPerPixel > buffer_bytes)
        return 0;
      std::uint32_t r = 0, g = 0, b = 0;
      unpack_rgb8(s.pixel_format, load_u32(buffer, off), &r, &g, &b);
      std::uint8_t* dst = out_rgba8 + row * out_stride + col * 4;
      dst[0] = static_cast<std::uint8_t>(r);
      dst[1] = static_cast<std::uint8_t>(g);
      dst[2] = static_cast<std::uint8_t>(b);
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
      if (off == kInvalidOffset || off + kBytesPerPixel > buffer_bytes)
        return written;
      const std::uint32_t rgba = p[0] | p[1] << 8 | p[2] << 16 |
                                 (std::uint32_t)p[3] << 24;
      volatile std::uint32_t* dst =
          reinterpret_cast<volatile std::uint32_t*>(buffer + off);
      std::uint32_t out_rgba = rgba;
      if (p[3] != 255) {  // alpha-blend over displayed pixel
        std::uint32_t cr = 0, cg = 0, cb = 0;
        unpack_rgb8(s.pixel_format, *dst, &cr, &cg, &cb);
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
bool display_overlay_build_offsets(const DisplaySurface& s,
                                   DisplayGpuMode gpu,
                                   std::uint32_t x0, std::uint32_t y0,
                                   std::uint32_t w, std::uint32_t h,
                                   std::uint32_t* out_offsets) noexcept {
  if (!out_offsets || w == 0 || h == 0 ||
      !display_surface_qualified(s) || x0 + w > s.width ||
      y0 + h > s.height)
    return false;
  for (std::uint32_t row = 0; row < h; ++row)
    for (std::uint32_t col = 0; col < w; ++col) {
      const std::uint64_t off =
          display_pixel_offset(s, gpu, x0 + col, y0 + row);
      if (off == kInvalidOffset || off > 0xffffffffull)
        return false;
      out_offsets[row * w + col] = static_cast<std::uint32_t>(off);
    }
  return true;
}
std::uint32_t display_overlay_draw_offsets(
    const DisplaySurface& s, std::uint8_t* buffer,
    std::uint64_t buffer_bytes, const Rgba8Staging& staging,
    std::uint32_t x0, std::uint32_t y0, std::uint32_t w,
    std::uint32_t h, const std::uint32_t* offsets) noexcept {
  if (!buffer || !staging.pixels || !offsets ||
      !display_surface_qualified(s) || x0 + w > s.width ||
      y0 + h > s.height || x0 + w > staging.width ||
      y0 + h > staging.height)
    return 0;
  std::uint32_t written = 0;
  for (std::uint32_t row = 0; row < h; ++row)
    for (std::uint32_t col = 0; col < w; ++col) {
      const std::uint32_t x = x0 + col, y = y0 + row;
      const std::uint8_t* p =
          staging.pixels + y * staging.stride_bytes + x * 4;
      if (p[3] == 0) continue;
      const std::uint64_t off = offsets[row * w + col];
      if (off + kBytesPerPixel > buffer_bytes) return written;
      const std::uint32_t rgba = p[0] | p[1] << 8 | p[2] << 16 |
                                 (std::uint32_t)p[3] << 24;
      volatile std::uint32_t* dst =
          reinterpret_cast<volatile std::uint32_t*>(buffer + off);
      std::uint32_t out_rgba = rgba;
      if (p[3] != 255) {  // alpha-blend over displayed pixel
        std::uint32_t cr = 0, cg = 0, cb = 0;
        unpack_rgb8(s.pixel_format, *dst, &cr, &cg, &cb);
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
bool display_overlay_build_sorted_writes(
    const DisplaySurface& s, DisplayGpuMode gpu,
    const Rgba8Staging& staging, std::uint32_t x0,
    std::uint32_t y0, std::uint32_t w, std::uint32_t h,
    std::uint32_t display_x0, std::uint32_t display_y0,
    DisplayOverlayWrite* out_writes, std::uint32_t capacity,
    std::uint32_t* out_count) noexcept {
  if (out_count) *out_count = 0;
  if (!staging.pixels || !out_writes || !out_count || w == 0 ||
      h == 0 || !display_surface_qualified(s) ||
      display_x0 + w > s.width || display_y0 + h > s.height ||
      x0 + w > staging.width || y0 + h > staging.height)
    return false;
  std::uint32_t count = 0;
  for (std::uint32_t row = 0; row < h; ++row)
    for (std::uint32_t col = 0; col < w; ++col) {
      const std::uint32_t x = x0 + col, y = y0 + row;
      const std::uint8_t* p =
          staging.pixels + y * staging.stride_bytes + x * 4;
      if (p[3] == 0) continue;
      if (p[3] != 255 || count >= capacity) return false;
      const std::uint64_t off = display_pixel_offset(
          s, gpu, display_x0 + col, display_y0 + row);
      if (off == kInvalidOffset || off > 0xffffffffull)
        return false;
      const std::uint32_t rgba = p[0] | p[1] << 8 | p[2] << 16 |
                                 255u << 24;
      const std::uint32_t packed =
          display_pack_pixel(s.pixel_format, rgba);
      if (!packed) return false;
      out_writes[count++] = DisplayOverlayWrite{
          static_cast<std::uint32_t>(off), packed};
    }
  // Heap sort by offset: allocation-free and no STL sort
  // (the PRX cannot pull the threading-support headers).
  // This runs once per raster/layout, never per flip.
  for (std::uint32_t start = count / 2; start > 0; --start) {
    std::uint32_t root = start - 1;
    for (;;) {
      std::uint32_t child = root * 2 + 1;
      if (child >= count) break;
      if (child + 1 < count &&
          out_writes[child].offset < out_writes[child + 1].offset)
        ++child;
      if (!(out_writes[root].offset < out_writes[child].offset))
        break;
      const DisplayOverlayWrite tmp = out_writes[root];
      out_writes[root] = out_writes[child];
      out_writes[child] = tmp;
      root = child;
    }
  }
  for (std::uint32_t end = count; end > 1; --end) {
    const DisplayOverlayWrite tmp = out_writes[0];
    out_writes[0] = out_writes[end - 1];
    out_writes[end - 1] = tmp;
    std::uint32_t root = 0;
    const std::uint32_t heap = end - 1;
    for (;;) {
      std::uint32_t child = root * 2 + 1;
      if (child >= heap) break;
      if (child + 1 < heap &&
          out_writes[child].offset < out_writes[child + 1].offset)
        ++child;
      if (!(out_writes[root].offset < out_writes[child].offset))
        break;
      const DisplayOverlayWrite swap = out_writes[root];
      out_writes[root] = out_writes[child];
      out_writes[child] = swap;
      root = child;
    }
  }
  for (std::uint32_t i = 1; i < count; ++i)
    if (out_writes[i].offset <= out_writes[i - 1].offset)
      return false;
  *out_count = count;
  return count != 0;
}
std::uint32_t display_overlay_draw_sorted_writes(
    const DisplaySurface& s, std::uint8_t* buffer,
    std::uint64_t buffer_bytes,
    const DisplayOverlayWrite* writes,
    std::uint32_t count) noexcept {
  if (!buffer || !writes || count == 0 ||
      !display_surface_qualified(s))
    return 0;
  for (std::uint32_t i = 0; i < count; ++i) {
    if (static_cast<std::uint64_t>(writes[i].offset) +
            kBytesPerPixel >
        buffer_bytes)
      return 0;
    if (i && writes[i].offset <= writes[i - 1].offset) return 0;
  }
  volatile std::uint32_t* base =
      reinterpret_cast<volatile std::uint32_t*>(buffer);
  for (std::uint32_t i = 0; i < count; ++i)
    base[writes[i].offset / kBytesPerPixel] = writes[i].packed;
  return count;
}


bool display_overlay_build_sorted_spans(
    const DisplaySurface& s, DisplayGpuMode gpu,
    const Rgba8Staging& staging, std::uint32_t x0,
    std::uint32_t y0, std::uint32_t w, std::uint32_t h,
    std::uint32_t display_x0, std::uint32_t display_y0,
    DisplayOverlaySpan* out_spans, std::uint32_t capacity,
    std::uint32_t* out_count,
    std::uint32_t* out_pixels) noexcept {
  if (out_count) *out_count = 0;
  if (out_pixels) *out_pixels = 0;
  if (!staging.pixels || !out_spans || !out_count ||
      !out_pixels || w == 0 || h == 0 ||
      !display_surface_qualified(s) ||
      display_x0 + w > s.width || display_y0 + h > s.height ||
      x0 + w > staging.width || y0 + h > staging.height)
    return false;
  std::uint32_t count = 0;
  std::uint32_t pixels = 0;
  // Emit runs in staging order first (a run extends only
  // while the display offset stays contiguous and the packed
  // color is unchanged), then sort by offset and merge.
  for (std::uint32_t row = 0; row < h; ++row) {
    bool open = false;
    for (std::uint32_t col = 0; col < w; ++col) {
      const std::uint32_t x = x0 + col, y = y0 + row;
      const std::uint8_t* px =
          staging.pixels + y * staging.stride_bytes + x * 4;
      if (px[3] == 0) { open = false; continue; }
      if (px[3] != 255) return false;
      const std::uint64_t off = display_pixel_offset(
          s, gpu, display_x0 + col, display_y0 + row);
      if (off == kInvalidOffset || off > 0xffffffffull)
        return false;
      const std::uint32_t rgba = px[0] | px[1] << 8 |
                                 px[2] << 16 | 255u << 24;
      const std::uint32_t packed =
          display_pack_pixel(s.pixel_format, rgba);
      if (!packed) return false;
      ++pixels;
      if (open && count > 0) {
        DisplayOverlaySpan& last = out_spans[count - 1];
        if (last.packed == packed &&
            static_cast<std::uint64_t>(last.offset) +
                    static_cast<std::uint64_t>(last.count) *
                        kBytesPerPixel ==
                off) {
          ++last.count;
          continue;
        }
      }
      if (count >= capacity) return false;
      out_spans[count++] = DisplayOverlaySpan{
          static_cast<std::uint32_t>(off), 1, packed};
      open = true;
    }
  }
  if (count == 0) return false;
  // Heap sort by offset (allocation-free, as above).
  for (std::uint32_t start = count / 2; start > 0; --start) {
    std::uint32_t root = start - 1;
    for (;;) {
      std::uint32_t child = root * 2 + 1;
      if (child >= count) break;
      if (child + 1 < count &&
          out_spans[child].offset < out_spans[child + 1].offset)
        ++child;
      if (!(out_spans[root].offset < out_spans[child].offset))
        break;
      const DisplayOverlaySpan tmp = out_spans[root];
      out_spans[root] = out_spans[child];
      out_spans[child] = tmp;
      root = child;
    }
  }
  for (std::uint32_t end = count; end > 1; --end) {
    const DisplayOverlaySpan tmp = out_spans[0];
    out_spans[0] = out_spans[end - 1];
    out_spans[end - 1] = tmp;
    std::uint32_t root = 0;
    const std::uint32_t heap = end - 1;
    for (;;) {
      std::uint32_t child = root * 2 + 1;
      if (child >= heap) break;
      if (child + 1 < heap &&
          out_spans[child].offset < out_spans[child + 1].offset)
        ++child;
      if (!(out_spans[root].offset < out_spans[child].offset))
        break;
      const DisplayOverlaySpan swap = out_spans[root];
      out_spans[root] = out_spans[child];
      out_spans[child] = swap;
      root = child;
    }
  }
  // Merge adjacent same-color spans; reject overlap.
  std::uint32_t merged = 0;
  for (std::uint32_t i = 0; i < count; ++i) {
    if (merged > 0) {
      DisplayOverlaySpan& last = out_spans[merged - 1];
      const std::uint64_t last_end =
          static_cast<std::uint64_t>(last.offset) +
          static_cast<std::uint64_t>(last.count) *
              kBytesPerPixel;
      if (out_spans[i].offset < last_end) return false;
      if (out_spans[i].offset == last_end &&
          out_spans[i].packed == last.packed) {
        last.count += out_spans[i].count;
        continue;
      }
    }
    out_spans[merged++] = out_spans[i];
  }
  *out_count = merged;
  *out_pixels = pixels;
  return true;
}
std::uint32_t display_overlay_draw_sorted_spans(
    const DisplaySurface& s, std::uint8_t* buffer,
    std::uint64_t buffer_bytes,
    const DisplayOverlaySpan* spans,
    std::uint32_t count) noexcept {
  if (!buffer || !spans || count == 0 ||
      !display_surface_qualified(s))
    return 0;
  std::uint64_t prev_end = 0;
  std::uint32_t pixels = 0;
  for (std::uint32_t i = 0; i < count; ++i) {
    if (spans[i].count == 0) return 0;
    const std::uint64_t end =
        static_cast<std::uint64_t>(spans[i].offset) +
        static_cast<std::uint64_t>(spans[i].count) *
            kBytesPerPixel;
    if (end > buffer_bytes) return 0;
    if (i && spans[i].offset < prev_end) return 0;
    prev_end = end;
    pixels += spans[i].count;
  }
  volatile std::uint32_t* base =
      reinterpret_cast<volatile std::uint32_t*>(buffer);
  for (std::uint32_t i = 0; i < count; ++i) {
    volatile std::uint32_t* dst =
        base + spans[i].offset / kBytesPerPixel;
    for (std::uint32_t k = 0; k < spans[i].count; ++k)
      dst[k] = spans[i].packed;
  }
  return pixels;
}

namespace {
// Validate every logical pixel offset fits both buffers
// before detile/retile stores anything.
bool frame_offsets_valid(const DisplaySurface& s,
                         DisplayGpuMode gpu,
                         std::uint64_t buffer_bytes,
                         std::uint64_t logical_bytes) noexcept {
  if (!display_surface_qualified(s)) return false;
  if (buffer_bytes < display_surface_bytes(s)) return false;
  const std::uint64_t need =
      static_cast<std::uint64_t>(s.pitch) * s.height * 4u;
  if (logical_bytes < need) return false;
  if (s.tiling_mode == 1) return true;
  for (std::uint32_t y = 0; y < s.height; ++y)
    for (std::uint32_t x = 0; x < s.width; ++x) {
      const std::uint64_t off = display_pixel_offset(s, gpu, x, y);
      if (off == kInvalidOffset || off + 4 > buffer_bytes)
        return false;
    }
  return true;
}
}  // namespace
bool display_detile_frame(const DisplaySurface& s,
                          DisplayGpuMode gpu,
                          const std::uint8_t* buffer,
                          std::uint64_t buffer_bytes,
                          std::uint32_t* logical,
                          std::uint64_t logical_bytes) noexcept {
  if (!buffer || !logical ||
      !frame_offsets_valid(s, gpu, buffer_bytes, logical_bytes))
    return false;
  for (std::uint32_t y = 0; y < s.height; ++y)
    for (std::uint32_t x = 0; x < s.pitch; ++x) {
      std::uint32_t px = 0;
      if (x < s.width) {
        const std::uint64_t off =
            s.tiling_mode == 1
                ? (static_cast<std::uint64_t>(y) * s.pitch + x) * 4u
                : display_pixel_offset(s, gpu, x, y);
        px = load_u32(buffer, off);
      }
      logical[static_cast<std::uint64_t>(y) * s.pitch + x] = px;
    }
  return true;
}
bool display_retile_frame(const DisplaySurface& s,
                          DisplayGpuMode gpu,
                          const std::uint32_t* logical,
                          std::uint64_t logical_bytes,
                          std::uint8_t* buffer,
                          std::uint64_t buffer_bytes) noexcept {
  if (!buffer || !logical ||
      !frame_offsets_valid(s, gpu, buffer_bytes, logical_bytes))
    return false;
  for (std::uint32_t y = 0; y < s.height; ++y)
    for (std::uint32_t x = 0; x < s.width; ++x) {
      const std::uint64_t off =
          s.tiling_mode == 1
              ? (static_cast<std::uint64_t>(y) * s.pitch + x) * 4u
              : display_pixel_offset(s, gpu, x, y);
      const std::uint32_t px =
          logical[static_cast<std::uint64_t>(y) * s.pitch + x];
      buffer[off] = static_cast<std::uint8_t>(px);
      buffer[off + 1] = static_cast<std::uint8_t>(px >> 8);
      buffer[off + 2] = static_cast<std::uint8_t>(px >> 16);
      buffer[off + 3] = static_cast<std::uint8_t>(px >> 24);
    }
  return true;
}
}  // namespace pne::gcn8
