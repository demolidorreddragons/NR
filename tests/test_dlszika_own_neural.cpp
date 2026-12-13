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
