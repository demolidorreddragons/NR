#include "pixels_probe.h"
#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// Host test for the v15 device pixels probe (pure logic in
// pixels_probe.h, shared with main.c). No device, no PS4:
// synthetic buffers stand in for registered display buffers.
// Proves: coherent consecutive pair, tile bounds, generation
// and layout coherence, fail-closed blockers, once-per-gen.
namespace {
constexpr uint32_t kW = 128, kH = 128, kPitch = 128;
constexpr uint64_t kGen = 7;

uint64_t fnv_tile(const uint8_t* buf) {
  uint64_t h = 1469598103934665603ull;
  for (uint32_t y = 0; y < 64; ++y)
    for (uint32_t i = 0; i < 64 * 4; ++i) {
      h ^= buf[((uint64_t)y * kPitch) * 4 + i];
      h *= 1099511628211ull;
    }
  return h;
}

struct Fixture {
  std::vector<uint8_t> b0, b1, b2;
  Fixture()
      : b0(kPitch * kH * 4, 0x11), b1(kPitch * kH * 4, 0x11),
        b2(kPitch * kH * 4, 0x11) {
    b1[0] = 0x22;  // frame 1 differs from frame 0 in the tile
    b2[4] = 0x33;  // frame 2 differs from frame 1 in the tile
  }
};

PnePixelsProbeInput input(uint64_t gen, int32_t rel, int32_t abs,
                          uint64_t us, const uint8_t* buf) {
  PnePixelsProbeInput in{};
  in.generation = gen;
  in.registration_stored = 1;
  in.layout_qualified = 1;
  in.scanout_proven = 1;
  in.start = 0;
  in.num = 3;
  in.rel = rel;
  in.current_abs = abs;
  in.event_us = us;
  in.current_buffer = buf;
  in.pixel_format = 0x88000000u;
  in.tiling_mode = 0;
  in.width = kW;
  in.height = kH;
  in.pitch = kPitch;
  return in;
}

// Feed by value: input() returns a temporary, and taking its
// address (&input(...)) is invalid C++. The helper binds the
// value to a named local first, keeping every call site's
// arguments and assertions unchanged.
int feed(PnePixelsProbe* s, PnePixelsProbeInput in) {
  return pne_pixels_probe_feed(s, &in);
}

void feed_pair_ok(PnePixelsProbe* s, const Fixture& f, uint64_t gen) {
  assert(!feed(s, input(gen, 0, 0, 1000000, f.b0.data())));
  assert(std::string(pne_pixels_probe_blocker(s)) ==
         "awaiting_consecutive_frame");
  assert(feed(s, input(gen, 1, 1, 1016667, f.b1.data())));
}
}  // namespace

// Host proof tests feed the probe state machine inside
// assert(); under NDEBUG those feeds compile out and the
// test passes vacuously -- found 2026-12-11 in the GPU
// self-test, which printed `mismatches=4096` in Release
// yet "ok". Refuse that build instead of pretending to
// prove anything. CI builds with no build type, so
// asserts stay live there.
#ifdef NDEBUG
#error "Build host proof tests with asserts enabled (no NDEBUG)"
#endif

int main() {
  Fixture f;
  // 1. Coherent consecutive pair: rel 0->1, dt 16667 us,
  // same generation/layout/scanout. Checksums are the exact
  // FNV-1a of the 64x64 tile bytes, taken per frame.
  {
    PnePixelsProbe s{};
    pne_pixels_probe_reset(&s);
    feed_pair_ok(&s, f, kGen);
    assert(s.coherent && s.cur_ok && s.prev_ok);
    assert(s.probe_generation == kGen);
    assert(s.cur_sum == fnv_tile(f.b1.data()));
    assert(s.prev_sum == fnv_tile(f.b0.data()));
    assert(s.cur_sum != s.prev_sum);
    assert(s.prev_rel == 0 && s.cur_rel == 1 && s.dt_us == 16667);
    assert(std::string(pne_pixels_probe_blocker(&s)) == "none");
    // Once per generation: a third consecutive event stays
    // coherent without needing a new pair.
    assert(feed(&s, input(kGen, 2, 2, 1033334, f.b2.data())));
    assert(s.coherent && s.probe_generation == kGen);
  }
  // 2. Static screen: identical consecutive frames are still
  // coherent (equal checksums, not a failure). The second
  // frame needs its own buffer: the probe rejects a pair
  // whose two rel values share one address (same pointer
  // cannot be two ring slots in one generation), so the
  // static screen is modelled with identical bytes in a
  // distinct buffer, as on device.
  {
    PnePixelsProbe s{};
    pne_pixels_probe_reset(&s);
    std::vector<uint8_t> same = f.b0;
    assert(!feed(&s, input(kGen, 0, 0, 1000000, f.b0.data())));
    assert(feed(&s, input(kGen, 1, 1, 1016667, same.data())));
    assert(s.coherent && s.cur_sum == s.prev_sum);
  }
  // 3. Tile is bounded to 64x64: a byte outside the tile
  // (row 70) changes no checksum; a byte inside does.
  {
    PnePixelsProbe s{};
    pne_pixels_probe_reset(&s);
    std::vector<uint8_t> outside = f.b0;
    outside[((uint64_t)70 * kPitch) * 4] ^= 0xff;
    assert(!feed(&s, input(kGen, 0, 0, 1000000, f.b0.data())));
    assert(feed(&s, input(kGen, 1, 1, 1016667, outside.data())));
    assert(s.coherent && s.cur_sum == s.prev_sum);
    assert(s.cur_sum == fnv_tile(f.b0.data()));
  }
  // 4. Skipped frame (rel 0->2) is not consecutive; the next
  // consecutive event (2->0 mod 3) then pairs coherently.
  {
    PnePixelsProbe s{};
    pne_pixels_probe_reset(&s);
    assert(!feed(&s, input(kGen, 0, 0, 1000000, f.b0.data())));
    assert(!feed(&s, input(kGen, 2, 2, 1016667, f.b2.data())));
    assert(std::string(pne_pixels_probe_blocker(&s)) ==
           "frames_not_consecutive");
    assert(feed(&s, input(kGen, 0, 0, 1033334, f.b0.data())));
    assert(s.coherent && s.prev_rel == 2 && s.cur_rel == 0);
  }
  // 5. dt == 0 and dt > 100000 us are not consecutive.
  {
    PnePixelsProbe s{};
    pne_pixels_probe_reset(&s);
    assert(!feed(&s, input(kGen, 0, 0, 1000000, f.b0.data())));
    assert(!feed(&s, input(kGen, 1, 1, 1000000, f.b1.data())));
    assert(std::string(pne_pixels_probe_blocker(&s)) ==
           "frames_not_consecutive");
    assert(!feed(&s, input(kGen, 2, 2, 1200001, f.b2.data())));
    assert(std::string(pne_pixels_probe_blocker(&s)) ==
           "frames_not_consecutive");
  }
  // 6. Generation change between the two frames voids the
  // pair; a fresh pair in the new generation proves again.
  {
    PnePixelsProbe s{};
    pne_pixels_probe_reset(&s);
    assert(!feed(&s, input(kGen, 0, 0, 1000000, f.b0.data())));
    assert(!feed(&s, input(kGen + 1, 1, 1, 1016667, f.b1.data())));
    assert(std::string(pne_pixels_probe_blocker(&s)) ==
           "pixels_generation_changed");
    assert(feed(&s, input(kGen + 1, 2, 2, 1033334, f.b2.data())));
    assert(s.coherent && s.probe_generation == kGen + 1);
  }
  // 7. Layout change (pitch) between frames voids the pair.
  {
    PnePixelsProbe s{};
    pne_pixels_probe_reset(&s);
    assert(!feed(&s, input(kGen, 0, 0, 1000000, f.b0.data())));
    auto in2 = input(kGen, 1, 1, 1016667, f.b1.data());
    in2.pitch = 256;
    assert(!pne_pixels_probe_feed(&s, &in2));
    assert(std::string(pne_pixels_probe_blocker(&s)) ==
           "pixels_layout_changed");
  }
  // 8. Scanout/layout/registration preconditions fail closed
  // and accumulate nothing: after they clear, pairing needs
  // a fresh first frame.
  {
    PnePixelsProbe s{};
    pne_pixels_probe_reset(&s);
    auto in = input(kGen, 0, 0, 1000000, f.b0.data());
    in.scanout_proven = 0;
    assert(!pne_pixels_probe_feed(&s, &in));
    assert(std::string(pne_pixels_probe_blocker(&s)) ==
           "scanout_timing_unproven");
    in.scanout_proven = 1;
    in.layout_qualified = 0;
    assert(!pne_pixels_probe_feed(&s, &in));
    assert(std::string(pne_pixels_probe_blocker(&s)) ==
           "layout_unqualified");
    in.layout_qualified = 1;
    in.registration_stored = 0;
    assert(!pne_pixels_probe_feed(&s, &in));
    assert(std::string(pne_pixels_probe_blocker(&s)) ==
           "registration_missing");
    // No prev was cached while blocked: this first good event
    // only arms the pair, it does not complete it.
    in.registration_stored = 1;
    assert(!pne_pixels_probe_feed(&s, &in));
    assert(std::string(pne_pixels_probe_blocker(&s)) ==
           "awaiting_consecutive_frame");
    assert(feed(&s, input(kGen, 1, 1, 1016667, f.b1.data())));
    assert(s.coherent);
  }
  // 9. Geometry/pointer failures fail closed.
  {
    PnePixelsProbe s{};
    pne_pixels_probe_reset(&s);
    auto in = input(kGen, 0, 0, 1000000, f.b0.data());
    in.current_buffer = nullptr;
    assert(!pne_pixels_probe_feed(&s, &in));
    assert(std::string(pne_pixels_probe_blocker(&s)) ==
           "registration_or_surface_unqualified");
    in = input(kGen, 0, 0, 1000000, f.b0.data());
    in.width = 32;  // tile 64x64 does not fit: the geometry
    // guard fires first (registration_or_surface_unqualified),
    // before the checksum runs -- so pixels_tile_unreadable
    // is unreachable through feed (defense-in-depth only:
    // after the guard passes, the 64x64 tile always fits).
    assert(!pne_pixels_probe_feed(&s, &in));
    assert(std::string(pne_pixels_probe_blocker(&s)) ==
           "registration_or_surface_unqualified");
    // Same buffer pointer for both frames is not two frames.
    assert(!feed(&s, input(kGen, 0, 0, 1000000, f.b0.data())));
    assert(!feed(&s, input(kGen, 1, 1, 1016667, f.b0.data())));
    assert(std::string(pne_pixels_probe_blocker(&s)) ==
           "frames_not_consecutive");
    assert(!pne_pixels_probe_feed(nullptr, &in));
    assert(!pne_pixels_probe_feed(&s, nullptr));
    assert(std::string(pne_pixels_probe_blocker(nullptr)) ==
           "probe_state_missing");
  }
  // 10. A proven generation does not leak into the next one:
  // after a generation change the probe must pair again.
  {
    PnePixelsProbe s{};
    pne_pixels_probe_reset(&s);
    feed_pair_ok(&s, f, kGen);
    assert(s.coherent);
    assert(!feed(&s, input(kGen + 1, 0, 0, 2000000, f.b0.data())));
    assert(!s.coherent && s.probe_generation == 0);
    assert(feed(&s, input(kGen + 1, 1, 1, 2016667, f.b1.data())));
    assert(s.coherent && s.probe_generation == kGen + 1);
  }
  // 11. A proven pair does not latch past a currently-invalid
  // event: scanout lost, or an unreadable buffer, drops the
  // pair (fail-closed) instead of returning 1 for the rest
  // of the generation; a fresh pair then proves again.
  {
    PnePixelsProbe s{};
    pne_pixels_probe_reset(&s);
    feed_pair_ok(&s, f, kGen);
    assert(s.coherent);
    // Third valid event still coherent (documented latch).
    assert(feed(&s, input(kGen, 2, 2, 1033334, f.b2.data())));
    // Scanout lost on the next event drops the pair.
    auto bad = input(kGen, 0, 0, 1050000, f.b0.data());
    bad.scanout_proven = 0;
    assert(!feed(&s, bad));
    assert(!s.coherent && s.probe_generation == 0);
    assert(std::string(pne_pixels_probe_blocker(&s)) ==
           "scanout_timing_unproven");
    // A fresh pair in the same generation proves again.
    assert(!feed(&s, input(kGen, 1, 1, 1066667, f.b1.data())));
    assert(feed(&s, input(kGen, 2, 2, 1083334, f.b2.data())));
    assert(s.coherent && s.probe_generation == kGen);
    // An unreadable buffer drops the pair as well.
    auto bad2 = input(kGen, 0, 0, 1100000, f.b0.data());
    bad2.current_buffer = nullptr;
    assert(!feed(&s, bad2));
    assert(!s.coherent);
    assert(std::string(pne_pixels_probe_blocker(&s)) ==
           "registration_or_surface_unqualified");
  }
  // 12. Generation change clears the stale pair outputs: no
  // reader sees the old generation's cur_ok/cur_sum after
  // the pair is void; the new generation's first frame is
  // cached as prev with prev_ok set.
  {
    PnePixelsProbe s{};
    pne_pixels_probe_reset(&s);
    feed_pair_ok(&s, f, kGen);
    assert(s.coherent && s.cur_ok && s.prev_ok);
    assert(s.cur_sum != 0 && s.prev_sum != 0);
    assert(!feed(&s, input(kGen + 1, 0, 0, 2000000, f.b0.data())));
    assert(!s.coherent && s.probe_generation == 0);
    assert(s.cur_ok == 0 && s.cur_sum == 0);
    assert(s.prev_ok == 1 && s.prev_sum == fnv_tile(f.b0.data()));
    assert(feed(&s, input(kGen + 1, 1, 1, 2016667, f.b1.data())));
    assert(s.coherent && s.probe_generation == kGen + 1);
  }
  return 0;
}
