#include "dlszika_own_neural.h"

namespace pne::gcn8 {
namespace {

constexpr std::int32_t kFmtA2R10G10B10 =
    static_cast<std::int32_t>(0x88000000u);
constexpr std::int32_t kFmtA8R8G8B8 =
    static_cast<std::int32_t>(0x80000000u);

// Fixed own-network weights. Hidden layer (permille):
//   h0 highlight, h1 shadow, h2 R>G, h3 G>B, h4 B>R,
//   h5 saturation. Output rows are residual permille of mx.
// The shader and simulator mirror these exact integers.
constexpr std::int32_t kWeights[kDlszikaOwnWeightCount] = {
    // Input feature scales/biases are encoded in the
    // feature formulas below; output weights follow.
    18, -10, 22, 0, -14, 10,   // R residual
    16, -9, -12, 20, 0, 8,     // G residual
    14, -8, 0, -12, 20, 8,     // B residual
    // Feature audit constants (luma + chroma + saturation).
    212, 715, 72, 2, 2, 2, 2, 500, 1000};

std::int32_t clamp_chan(std::int32_t v,
                        std::int32_t mx) noexcept {
  return v < 0 ? 0 : (v > mx ? mx : v);
}

// Integer SiLU approximation in permille. Exact mirror in
// image_enhance.comp and gpu_enhance_simulator.cpp.
std::int32_t silu_permille(std::int32_t x) noexcept {
  if (x <= -1000) return 0;
  if (x >= 1000) return x;
  return x * (x + 1000) / 2000;
}

std::int32_t blend_channel(std::int32_t base,
                           std::int32_t neural,
                           std::uint32_t multiplier,
                           std::int32_t mx) noexcept {
  const std::int32_t m =
      static_cast<std::int32_t>(multiplier);
  return clamp_chan((base + m * neural) / (1 + m), mx);
}

}  // namespace

std::uint32_t dlszika_own_multiplier_clamp(
    std::uint32_t multiplier) noexcept {
  if (multiplier < 1) return 1;
  if (multiplier > 10) return 10;
  return multiplier;
}

std::uint32_t dlszika_own_relevance_permille(
    std::uint32_t multiplier) noexcept {
  const std::uint32_t m =
      dlszika_own_multiplier_clamp(multiplier);
  return (m * 1000 + (1 + m) / 2) / (1 + m);
}

std::uint64_t dlszika_own_weights_fnv1a64() noexcept {
  std::uint64_t hash = 1469598103934665603ull;
  for (std::int32_t w : kWeights) {
    hash ^= static_cast<std::uint64_t>(
        static_cast<std::uint32_t>(w));
    hash *= 1099511628211ull;
  }
  return hash;
}

void dlszika_own_neural_rgb(std::int32_t r, std::int32_t g,
                            std::int32_t b, std::int32_t mx,
                            std::uint32_t multiplier,
                            std::int32_t* out_r,
                            std::int32_t* out_g,
                            std::int32_t* out_b) noexcept {
  if (!out_r || !out_g || !out_b || mx <= 0) return;
  r = clamp_chan(r, mx);
  g = clamp_chan(g, mx);
  b = clamp_chan(b, mx);
  const std::int32_t luma =
      (212 * r + 715 * g + 72 * b) / mx;
  const std::int32_t hi = r > g ? (r > b ? r : b)
                                : (g > b ? g : b);
  const std::int32_t lo = r < g ? (r < b ? r : b)
                                : (g < b ? g : b);
  const std::int32_t sat = (hi - lo) * 1000 / mx;
  const std::int32_t h[kDlszikaOwnHidden] = {
      silu_permille(2 * luma - 1000),
      silu_permille(1000 - 2 * luma),
      silu_permille(2 * (r - g) * 1000 / mx),
      silu_permille(2 * (g - b) * 1000 / mx),
      silu_permille(2 * (b - r) * 1000 / mx),
      silu_permille(2 * sat - 500)};
  std::int32_t neural[3];
  const std::int32_t base[3] = {r, g, b};
  for (int c = 0; c < 3; ++c) {
    std::int32_t residual_permille = 0;
    for (std::uint32_t i = 0; i < kDlszikaOwnHidden; ++i)
      residual_permille +=
          kWeights[c * kDlszikaOwnHidden + i] * h[i];
    neural[c] = clamp_chan(
        base[c] + (residual_permille / 1000) * mx / 1000,
        mx);
  }
  const std::uint32_t m =
      dlszika_own_multiplier_clamp(multiplier);
  *out_r = blend_channel(r, neural[0], m, mx);
  *out_g = blend_channel(g, neural[1], m, mx);
  *out_b = blend_channel(b, neural[2], m, mx);
}

std::uint32_t dlszika_own_neural_packed_pixel(
    std::int32_t format, std::uint32_t packed,
    std::uint32_t multiplier) noexcept {
  std::int32_t r = 0, g = 0, b = 0, mx = 0;
  std::uint32_t alpha = 0;
  if (format == kFmtA2R10G10B10) {
    alpha = packed & 0xc0000000u;
    r = static_cast<std::int32_t>((packed >> 20) & 0x3ffu);
    g = static_cast<std::int32_t>((packed >> 10) & 0x3ffu);
    b = static_cast<std::int32_t>(packed & 0x3ffu);
    mx = 1023;
  } else if (format == kFmtA8R8G8B8) {
    alpha = packed & 0xff000000u;
    r = static_cast<std::int32_t>((packed >> 16) & 0xffu);
    g = static_cast<std::int32_t>((packed >> 8) & 0xffu);
    b = static_cast<std::int32_t>(packed & 0xffu);
    mx = 255;
  } else {
    return packed;
  }
  std::int32_t nr = r, ng = g, nb = b;
  dlszika_own_neural_rgb(r, g, b, mx, multiplier, &nr, &ng,
                         &nb);
  if (mx == 1023)
    return alpha | (static_cast<std::uint32_t>(nr) << 20) |
           (static_cast<std::uint32_t>(ng) << 10) |
           static_cast<std::uint32_t>(nb);
  return alpha | (static_cast<std::uint32_t>(nr) << 16) |
         (static_cast<std::uint32_t>(ng) << 8) |
         static_cast<std::uint32_t>(nb);
}

std::uint64_t dlszika_own_neural_frame(
    std::int32_t format, std::uint32_t* pixels,
    std::uint64_t pixel_count, std::uint32_t multiplier,
    DlszikaOwnStats* stats) noexcept {
  if (!pixels || pixel_count == 0 ||
      (format != kFmtA2R10G10B10 &&
       format != kFmtA8R8G8B8))
    return 0;
  DlszikaOwnStats local{};
  for (std::uint64_t i = 0; i < pixel_count; ++i) {
    const std::uint32_t before = pixels[i];
    const std::uint32_t after =
        dlszika_own_neural_packed_pixel(format, before,
                                        multiplier);
    pixels[i] = after;
    ++local.pixels;
    if (after != before) ++local.changed;
    local.checksum ^= after;
    local.checksum *= 1099511628211ull;
  }
  if (stats) *stats = local;
  return local.pixels;
}

}  // namespace pne::gcn8
