#include "dlszika_own_neural.h"

namespace pne::gcn8 {
namespace {

constexpr std::int32_t kFmtA2R10G10B10 =
    static_cast<std::int32_t>(0x88000000u);
constexpr std::int32_t kFmtA8R8G8B8 =
    static_cast<std::int32_t>(0x80000000u);

// Fixed own-network weights. Hidden layer (permille):
//   h0 highlight/shadow (signed), h1 saturation, h2 warm-cool.
//   Output rows are residual permille of mx.
// The shader and simulator mirror these exact integers.
constexpr std::int32_t kWeights[kDlszikaOwnWeightCount] = {
    // Input feature scales/biases are encoded in the
    // feature formulas below; output weights follow.
    112, 40, 88,   // R residual
    100, 32, 0,    // G residual
    88, 32, -88,   // B residual
    // Feature audit constants (luma + scales + biases).
    54, 182, 18, 2, 2, 500, 1000, 8, 256};

std::int32_t clamp_chan(std::int32_t v,
                        std::int32_t mx) noexcept {
  return v < 0 ? 0 : (v > mx ? mx : v);
}

// Integer leaky-ReLU approximation in permille. Exact mirror in
// image_enhance.comp and gpu_enhance_simulator.cpp.
std::int32_t leaky_relu_permille(std::int32_t x) noexcept {
  return x > 0 ? x : x / 8;
}

std::int32_t blend_channel(std::int32_t base,
                           std::int32_t neural,
                           std::uint32_t multiplier,
                           std::int32_t mx) noexcept {
  const std::int32_t m =
      static_cast<std::int32_t>(multiplier);
  return clamp_chan(
      base + ((neural - base) * m * (65536 / (1 + m)) >> 16),
      mx);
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
                            std::uint32_t vibrance,
                            std::int32_t* out_r,
                            std::int32_t* out_g,
                            std::int32_t* out_b) noexcept {
  // Only the two qualified depths: any other mx would make
  // the feature scales (and the residual*mx shift below)
  // meaningless and, for large mx, overflow int32. Outputs
  // are left untouched on rejection.
  if (!out_r || !out_g || !out_b ||
      (mx != 255 && mx != 1023))
    return;
  r = clamp_chan(r, mx);
  g = clamp_chan(g, mx);
  b = clamp_chan(b, mx);
  const std::int32_t luma =
      (54 * r + 182 * g + 18 * b) >> (mx > 255 ? 8 : 6);
  const std::int32_t hi = r > g ? (r > b ? r : b)
                                : (g > b ? g : b);
  const std::int32_t lo = r < g ? (r < b ? r : b)
                                : (g < b ? g : b);
  const std::int32_t sat = hi - lo;
  // Depth-normalize h1/h2 to the 10-bit feature scale:
  // luma is already depth-normalized by its shift, but raw
  // sat/(r-b) in 8-bit are ~1/4 of their 10-bit values, so
  // an A8R8G8B8 pixel got a near-negligible (and, for sat,
  // sign-flipped past the -500 bias) MLP residual instead of
  // the same relevance effect. <<2 maps 255 -> 1020 ~ 1023.
  const std::int32_t depth_shift = mx > 255 ? 0 : 2;
  const std::int32_t h[kDlszikaOwnHidden] = {
      leaky_relu_permille(2 * luma - 1000),
      leaky_relu_permille(2 * (sat * (1 << depth_shift)) - 500),
      leaky_relu_permille(2 * ((r - b) * (1 << depth_shift)))};
  std::int32_t neural[3];
  const std::int32_t base[3] = {r, g, b};
  const std::int32_t dev[3] = {2 * r - g - b, 2 * g - r - b,
                               2 * b - r - g};
  // Menu/dispatch range is 0..100; clamp instead of casting
  // an arbitrary uint32 into int32 (overflow in dev*vib).
  std::int32_t vib = static_cast<std::int32_t>(
      vibrance > 100 ? 100 : vibrance);
  if (hi - lo > mx / 2) vib /= 2;
  for (int c = 0; c < 3; ++c) {
    std::int32_t residual_permille = 0;
    for (std::uint32_t i = 0; i < kDlszikaOwnHidden; ++i)
      residual_permille +=
          kWeights[c * kDlszikaOwnHidden + i] * h[i];
    neural[c] = clamp_chan(
        base[c] + ((residual_permille * mx) >> 20) +
            (dev[c] * vib >> 9),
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
  dlszika_own_neural_rgb(r, g, b, mx, multiplier, 0, &nr, &ng,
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
