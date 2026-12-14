// Host proof for the FG queued-pair coherence proof
// (fg_pair_coherence.h, shared with plugin main.c).
//
// pixels_coherent used to cross into the synthesis gate as
// a hardcoded 0: no evidence path could ever set it, so
// stage-2 synthesis was unreachable on device however
// complete the other proofs were. These tests pin the
// replacement: coherent only for a submit-history pair
// that is still queued behind scanout (pending>=2) with
// the GPU flip queue drained (gpu_pending==0), the
// presented-pair probe coherent in the same generation,
// three distinct surfaces, readable tile checksums, and
// checksums stable across the synthesis window. Every
// missing piece blocks by name; nothing here authorizes
// presenting by itself.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "fg_pair_coherence.h"

#ifdef NDEBUG
#error "Build host proof tests with asserts enabled (no NDEBUG)"
#endif

namespace {

PneFgPairCoherenceInput good() {
    PneFgPairCoherenceInput in{};
    in.pair_identity_ok = 1;
    in.presented_probe_coherent = 1;
    in.game_start = 0;
    in.game_num = 3;
    in.previous_index = 1;   // N-2, queued
    in.current_index = 2;    // N-1, queued
    in.presenting_index = 0; // scanout
    in.flip_pending = 2;
    in.gpu_flip_pending = 0;
    in.checksums_readable = 1;
    return in;
}

void expect(const PneFgPairCoherenceInput& in,
            const char* blocker) {
    assert(std::strcmp(pne_fg_pair_coherence_blocker(&in),
                       blocker) == 0);
    assert(pne_fg_pair_coherent(&in) ==
           (std::strcmp(blocker, "none") == 0));
}

}  // namespace

int main() {
    // The 30 fps shape: pair queued for vsync, GPU done.
    expect(good(), "none");
    // Deeper queue still proves the pair (last two submits).
    { auto in = good(); in.flip_pending = 3;
      in.game_num = 4; expect(in, "none"); }
    // Non-zero registration start.
    { auto in = good(); in.game_start = 5;
      in.previous_index = 6; in.current_index = 7;
      in.presenting_index = 5; expect(in, "none"); }

    assert(std::strcmp(pne_fg_pair_coherence_blocker(nullptr),
                       "fg_pair_coherence_input_missing") == 0);
    assert(!pne_fg_pair_coherent(nullptr));
    { auto in = good(); in.pair_identity_ok = 0;
      expect(in, "fg_pair_coherence_identity_unproven"); }
    { auto in = good(); in.presented_probe_coherent = 0;
      expect(in,
             "fg_pair_coherence_presented_probe_unproven"); }
    // GPU still working on submitted flips: pixels not final.
    { auto in = good(); in.gpu_flip_pending = 1;
      expect(in, "fg_pair_coherence_gpu_pending"); }
    { auto in = good(); in.gpu_flip_pending = -1;
      expect(in, "fg_pair_coherence_gpu_pending"); }
    // Pair no longer fully queued: previous may present or
    // be recycled as the next render target.
    { auto in = good(); in.flip_pending = 1;
      expect(in, "fg_pair_coherence_pair_not_queued"); }
    { auto in = good(); in.flip_pending = 0;
      expect(in, "fg_pair_coherence_pair_not_queued"); }
    { auto in = good(); in.flip_pending = 4;  // > game_num
      expect(in, "fg_pair_coherence_pair_not_queued"); }
    { auto in = good(); in.checksums_readable = 0;
      expect(in, "fg_pair_coherence_checksums_unreadable"); }
    // Index discipline: distinct, in range, >=3 buffers.
    { auto in = good(); in.game_num = 2;
      expect(in, "fg_pair_coherence_index_invalid"); }
    { auto in = good(); in.current_index = 1;
      expect(in, "fg_pair_coherence_index_invalid"); }
    { auto in = good(); in.presenting_index = 2;
      expect(in, "fg_pair_coherence_index_invalid"); }
    { auto in = good(); in.presenting_index = 1;
      expect(in, "fg_pair_coherence_index_invalid"); }
    { auto in = good(); in.previous_index = 3;
      expect(in, "fg_pair_coherence_index_invalid"); }
    { auto in = good(); in.presenting_index = -1;
      expect(in, "fg_pair_coherence_index_invalid"); }
    { auto in = good(); in.game_start = -1;
      expect(in, "fg_pair_coherence_index_invalid"); }

    // Tile origins: corners + centre, clamped in-surface.
    uint32_t x = 0, y = 0;
    assert(pne_fg_pair_tile_origin(3840, 2160, 0, &x, &y) &&
           x == 0 && y == 0);
    assert(pne_fg_pair_tile_origin(3840, 2160, 1, &x, &y) &&
           x == 3840 - 64 && y == 0);
    assert(pne_fg_pair_tile_origin(3840, 2160, 2, &x, &y) &&
           x == 0 && y == 2160 - 64);
    assert(pne_fg_pair_tile_origin(3840, 2160, 3, &x, &y) &&
           x == 3840 - 64 && y == 2160 - 64);
    assert(pne_fg_pair_tile_origin(3840, 2160, 4, &x, &y) &&
           x == (3840 - 64) / 2 && y == (2160 - 64) / 2);
    assert(!pne_fg_pair_tile_origin(63, 2160, 0, &x, &y));
    assert(!pne_fg_pair_tile_origin(3840, 63, 0, &x, &y));
    assert(!pne_fg_pair_tile_origin(3840, 2160, 5, &x, &y));
    assert(!pne_fg_pair_tile_origin(3840, 2160, 0, nullptr, &y));

    // Stability across the synthesis window: identical
    // samples pass, any single-tile change discards.
    uint64_t before[PNE_FG_PAIR_TILES_PER_BUFFER * 2u];
    uint64_t after[PNE_FG_PAIR_TILES_PER_BUFFER * 2u];
    for (uint32_t i = 0; i < PNE_FG_PAIR_TILES_PER_BUFFER * 2u;
         ++i)
        before[i] = after[i] = 0x1000u + i;
    assert(pne_fg_pair_checksums_stable(before, after));
    after[PNE_FG_PAIR_TILES_PER_BUFFER * 2u - 1u] ^= 1u;
    assert(!pne_fg_pair_checksums_stable(before, after));
    assert(!pne_fg_pair_checksums_stable(nullptr, after));
    assert(!pne_fg_pair_checksums_stable(before, nullptr));
    // Zero-filled (never sampled) arrays are missing samples,
    // not stability: they compared equal and passed.
    uint64_t zeros[PNE_FG_PAIR_TILES_PER_BUFFER * 2u] = {0};
    assert(!pne_fg_pair_checksums_stable(zeros, zeros));
    after[0] = 0;
    assert(!pne_fg_pair_checksums_stable(before, after));

    std::printf("fg_pair_coherence ok\n");
    return 0;
}
