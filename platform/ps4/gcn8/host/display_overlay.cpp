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
  for (std::uint32_t y = 64; y + 64 < s.height; y += 97)
    for (std::uint32_t x = 64; x + 64 < s.width; x += 131) {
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
