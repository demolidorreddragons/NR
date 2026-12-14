#pragma once
// DLSZIKA own neural executor: a fixed-weight residual MLP
// (3 -> 3 leaky-ReLU -> 3) designed for this project. It does not
// read, dispatch, or depend on the ceded graph/weights; the
// ceded semantics blockers therefore cannot gate this path.
// Integer fixed-point only, so the CPU reference, the FG
// generated-frame pass, the host simulator, and the GCN
// shader mirror produce identical packed pixels.
//
// Multiplier is neural relevance (Deniz): neural output is
// blended against base as (base + m*neural)/(1+m), so 1x is
// already strong (500 permille neural), 2x doubles the
// relevance weight (667 permille), and 10x is 909 permille.
#include <cstddef>
#include <cstdint>

namespace pne::gcn8 {

inline constexpr std::uint32_t kDlszikaOwnHidden = 3;
inline constexpr std::uint32_t kDlszikaOwnWeightCount = 18;

struct DlszikaOwnStats {
  std::uint64_t pixels = 0;
  std::uint64_t changed = 0;
  std::uint64_t checksum = 1469598103934665603ull;
};

std::uint32_t dlszika_own_multiplier_clamp(
    std::uint32_t multiplier) noexcept;
std::uint32_t dlszika_own_relevance_permille(
    std::uint32_t multiplier) noexcept;
std::uint64_t dlszika_own_weights_fnv1a64() noexcept;

// One RGB triple in native channel depth (mx 255 or 1023;
// any other mx leaves the outputs untouched). Features are
// depth-normalized, so the same normalized color gets the
// same relevance effect at either depth. base is the
// already menu-enhanced pixel; the MLP residual is computed
// from base and relevance-blended against base. Multiplier
// clamps to 1..10, vibrance to 0..100.
void dlszika_own_neural_rgb(std::int32_t r, std::int32_t g,
                            std::int32_t b, std::int32_t mx,
                            std::uint32_t multiplier,
                            std::uint32_t vibrance,
                            std::int32_t* out_r,
                            std::int32_t* out_g,
                            std::int32_t* out_b) noexcept;

// Packed A2R10G10B10 (0x88000000) / A8R8G8B8 (0x80000000).
// Unknown format returns the pixel unchanged.
std::uint32_t dlszika_own_neural_packed_pixel(
    std::int32_t format, std::uint32_t packed,
    std::uint32_t multiplier) noexcept;

// In-place logical/raw packed frame pass (pointwise, hence
// tiling-permutation invariant). Returns pixels processed;
// 0 on null/unknown format/zero size. Stats optional.
std::uint64_t dlszika_own_neural_frame(
    std::int32_t format, std::uint32_t* pixels,
    std::uint64_t pixel_count, std::uint32_t multiplier,
    DlszikaOwnStats* stats) noexcept;

}  // namespace pne::gcn8
