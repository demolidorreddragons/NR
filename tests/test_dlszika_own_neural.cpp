#include "dlszika_own_neural.h"

#include <cassert>
#include <cstdint>

using namespace pne::gcn8;

int main() {
  assert(dlszika_own_relevance_permille(1) == 500);
  assert(dlszika_own_relevance_permille(2) == 667);
  assert(dlszika_own_relevance_permille(10) == 909);
  assert(dlszika_own_weights_fnv1a64() != 0);

  // Visible, monotonic relevance: stronger multiplier moves
  // a saturated midtone farther from base, never backwards.
  const std::uint32_t base = (3u << 30) | (760u << 20) |
                             (360u << 10) | 180u;
  const std::uint32_t x1 =
      dlszika_own_neural_packed_pixel(
          static_cast<std::int32_t>(0x88000000u), base, 1);
  const std::uint32_t x2 =
      dlszika_own_neural_packed_pixel(
          static_cast<std::int32_t>(0x88000000u), base, 2);
  const std::uint32_t x10 =
      dlszika_own_neural_packed_pixel(
          static_cast<std::int32_t>(0x88000000u), base, 10);
  assert(x1 != base && x2 != x1 && x10 != x2);
  assert(((x10 >> 20) & 0x3ffu) >
         ((x2 >> 20) & 0x3ffu));
  assert(((x2 >> 20) & 0x3ffu) >
         ((x1 >> 20) & 0x3ffu));
  assert((x10 & 0xc0000000u) == (3u << 30));

  // Depth normalization: the same normalized color in
  // A8R8G8B8 (190,90,45) must get ~the same relevance
  // effect as A2R10G10B10 (760,360,180), within a few
  // 10-bit LSBs. Before depth_shift the A8 red channel
  // moved 190->194 at 10x vs 760->871 (x4: 776 vs 871).
  const std::uint32_t base8 = (255u << 24) | (190u << 16) |
                              (90u << 8) | 45u;
  const std::uint32_t x10_8 =
      dlszika_own_neural_packed_pixel(
          static_cast<std::int32_t>(0x80000000u), base8, 10);
  assert((x10_8 & 0xff000000u) == (255u << 24));
  for (int shift10 = 0; shift10 < 30; shift10 += 10) {
    const int c10 =
        static_cast<int>((x10 >> shift10) & 0x3ffu);
    const int c8 =
        static_cast<int>(
            (x10_8 >> (shift10 / 10 * 8)) & 0xffu) * 4;
    assert(c8 > c10 - 8 && c8 < c10 + 8);
  }
  // Multiplier clamps: 0 behaves as 1x, 99 as 10x.
  assert(dlszika_own_neural_packed_pixel(
             static_cast<std::int32_t>(0x88000000u), base, 0) ==
         x1);
  assert(dlszika_own_neural_packed_pixel(
             static_cast<std::int32_t>(0x88000000u), base, 99) ==
         x10);
  // Unqualified mx leaves outputs untouched; vibrance
  // clamps to 100 instead of overflowing the cast.
  std::int32_t orr = 7, og = 8, ob = 9;
  dlszika_own_neural_rgb(10, 20, 30, 100, 1, 0, &orr, &og,
                         &ob);
  assert(orr == 7 && og == 8 && ob == 9);
  std::int32_t vr = 0, vg = 0, vb = 0, wr = 0, wg = 0, wb = 0;
  dlszika_own_neural_rgb(760, 360, 180, 1023, 2, 100, &vr,
                         &vg, &vb);
  dlszika_own_neural_rgb(760, 360, 180, 1023, 2, 0xffffffffu,
                         &wr, &wg, &wb);
  assert(vr == wr && vg == wg && vb == wb);

  // Black/white stay bounded; unknown format is identity.
  assert(dlszika_own_neural_packed_pixel(
             static_cast<std::int32_t>(0x88000000u), 0, 10) ==
         0);
  assert(dlszika_own_neural_packed_pixel(123, base, 10) ==
         base);

  std::uint32_t frame[64];
  for (std::uint32_t i = 0; i < 64; ++i)
    frame[i] = (3u << 30) | (((i * 37u) & 1023u) << 20) |
               (((i * 91u) & 1023u) << 10) |
               ((i * 53u) & 1023u);
  DlszikaOwnStats stats{};
  assert(dlszika_own_neural_frame(
             static_cast<std::int32_t>(0x88000000u), frame,
             64, 4, &stats) == 64);
  assert(stats.pixels == 64 && stats.changed > 32);
  assert(stats.checksum != 1469598103934665603ull);
  return 0;
}
