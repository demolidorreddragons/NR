// Host proof for the enhance DCB encode verification
// (gpu_enhance_encode.h, shared with plugin main.c).
//
// Device context 2026-12-12: `gpu_enhance ready=0
// blockers=111 groups=480x270 pixels=8294400`, arena
// low=1, and `gpu_enhance_encode disp=` all zero. The old
// code encoded into a never-initialised arena DCB and
// logged no encoder return codes, so a rejected encode
// was indistinguishable from stale bytes -- and a driver
// returning 0 while writing nothing would have armed a
// DCB of zeros. These tests pin the replacement contract:
// sentinel-filled slots, measured written extents, exact
// budgets or no arm, guard dwords intact, and the exact
// candidate sizes the on-device probe tries. Device
// 2026-12-13 closed the footprint: Set size=25 -> extent
// 15, Dispatch size=12 -> -1, size=9 -> extent 7; the size
// argument is the exact reserved slot, tails NOP-padded.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "gpu_enhance_encode.h"

#ifdef NDEBUG
#error "Build host proof tests with asserts enabled (no NDEBUG)"
#endif

namespace {

void fill(uint32_t* buf, uint32_t dwords, uint32_t value) {
    for (uint32_t i = 0; i < dwords; ++i) buf[i] = value;
}

}  // namespace

int main() {
    // Layout arithmetic the device DCB is built on.
    assert(PNE_GPU_ENHANCE_SET_RESERVED_DWORDS == 25u);
    assert(PNE_GPU_ENHANCE_SET_WRITTEN_DWORDS == 15u);
    assert(PNE_GPU_ENHANCE_USER_DATA_DWORDS == 10u);
    assert(PNE_GPU_ENHANCE_DISPATCH_RESERVED_DWORDS == 9u);
    assert(PNE_GPU_ENHANCE_DISPATCH_WRITTEN_DWORDS == 7u);
    assert(PNE_GPU_ENHANCE_FENCE_DWORDS == 6u);
    assert(PNE_GPU_ENHANCE_DISPATCH_OFFSET == 35u);
    assert(PNE_GPU_ENHANCE_FENCE_OFFSET == 44u);
    assert(PNE_GPU_ENHANCE_DCB_DWORDS == 50u);
    assert(PNE_GPU_ENHANCE_DCB_GUARD_DWORDS >
           PNE_GPU_ENHANCE_DCB_DWORDS);

    // Candidate probe sizes: 9/12/13 dwords and the same
    // three readings in bytes. No other guess is probed.
    assert(PNE_GPU_ENHANCE_DISPATCH_SIZE_CANDIDATES == 6u);
    const uint32_t want_candidates[] = {9u, 12u, 13u,
                                        36u, 48u, 52u};
    for (uint32_t i = 0; i < 6u; ++i)
        assert(kPneGpuEnhanceDispatchSizeCandidates[i] ==
               want_candidates[i]);
    // Scratch bounds every candidate footprint.
    assert(PNE_GPU_ENHANCE_PROBE_SCRATCH_DWORDS > 13u);
    // SetCsShader candidates: device extent 15 of the
    // 25-dword reserved slot, both readings in bytes.
    assert(PNE_GPU_ENHANCE_SET_SIZE_CANDIDATES == 4u);
    const uint32_t want_set[] = {15u, 25u, 60u, 100u};
    for (uint32_t i = 0; i < 4u; ++i)
        assert(kPneGpuEnhanceSetSizeCandidates[i] == want_set[i]);
    assert(PNE_GPU_ENHANCE_SET_PROBE_SCRATCH_DWORDS >= 25u);
    // Device row arms only with the dispatch extent 7 and
    // NOP-padded reserved tails (pad_ok below).
    assert(pne_gpu_enhance_encode_ok(0, 15u, 0, 7u, 1, 1, 1) ==
           1);
    assert(pne_gpu_enhance_encode_ok(0, 15u, 0, 7u, 0, 1, 1) ==
           0);  // unpadded reserved tail: never arm

    // Extent: nothing written (the device disp= zero case,
    // now sentinel) measures 0, not a plausible packet.
    uint32_t buf[PNE_GPU_ENHANCE_DCB_GUARD_DWORDS];
    pne_gpu_enhance_encode_fill_sentinel(
        buf, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS);
    assert(pne_gpu_enhance_encode_extent(
               buf, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS) == 0u);
    assert(pne_gpu_enhance_encode_guard_intact(buf) == 1);

    // Device-written packets measure exact extents.
    fill(buf, PNE_GPU_ENHANCE_SET_WRITTEN_DWORDS, 0xC0007600u);
    assert(pne_gpu_enhance_encode_extent(
               buf, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS) == 15u);
    // NOP pad covers the reserved tail exactly: one type-3
    // NOP packet, header count = pad-2, body zeroed.
    assert(pne_gpu_enhance_encode_pad_nop(
               buf, 15u, PNE_GPU_ENHANCE_SET_RESERVED_DWORDS));
    assert(buf[15] == ((3u << 30) | (8u << 16) | (0x10u << 8)));
    for (uint32_t i = 16; i < 25; ++i) assert(buf[i] == 0u);
    assert(pne_gpu_enhance_encode_pad_nop(buf, 25u, 25u));
    assert(!pne_gpu_enhance_encode_pad_nop(buf, 26u, 25u));
    assert(!pne_gpu_enhance_encode_pad_nop(nullptr, 0u, 2u));
    uint32_t one[1] = {0xA5A5A5A5u};
    assert(pne_gpu_enhance_encode_pad_nop(one, 0u, 1u));
    assert(one[0] == 0x80000000u);  // type-2 filler
    uint32_t* disp = buf + PNE_GPU_ENHANCE_DISPATCH_OFFSET;
    pne_gpu_enhance_encode_fill_sentinel(
        disp, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS -
                  PNE_GPU_ENHANCE_DISPATCH_OFFSET);
    fill(disp, PNE_GPU_ENHANCE_DISPATCH_WRITTEN_DWORDS,
         0xC0021500u);
    assert(pne_gpu_enhance_encode_extent(
               disp, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS -
                         PNE_GPU_ENHANCE_DISPATCH_OFFSET) ==
           7u);
    assert(pne_gpu_enhance_encode_pad_nop(
        disp, 7u, PNE_GPU_ENHANCE_DISPATCH_RESERVED_DWORDS));
    assert(disp[7] == ((3u << 30) | (0x10u << 8)));
    assert(disp[8] == 0u);

    // Short packet: extent 9 is not the device extent 7,
    // verdict refuses to arm.
    pne_gpu_enhance_encode_fill_sentinel(
        disp, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS -
                  PNE_GPU_ENHANCE_DISPATCH_OFFSET);
    fill(disp, 9u, 0xC0021500u);
    const uint32_t short_extent = pne_gpu_enhance_encode_extent(
        disp, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS -
                  PNE_GPU_ENHANCE_DISPATCH_OFFSET);
    assert(short_extent == 9u);
    assert(pne_gpu_enhance_encode_ok(0, 15u, 0, short_extent,
                                     1, 1, 1) == 0);

    // Long packet (13 dwords) overruns into the
    // fence slot: extent 13, verdict refuses.
    pne_gpu_enhance_encode_fill_sentinel(
        disp, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS -
                  PNE_GPU_ENHANCE_DISPATCH_OFFSET);
    fill(disp, 13u, 0xC0021500u);
    assert(pne_gpu_enhance_encode_extent(
               disp, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS -
                         PNE_GPU_ENHANCE_DISPATCH_OFFSET) ==
           13u);
    assert(pne_gpu_enhance_encode_ok(0, 15u, 0, 13u, 1, 1, 1) ==
           0);

    // Guard violation past the whole DCB is caught even
    // when both packets look exact.
    pne_gpu_enhance_encode_fill_sentinel(
        buf, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS);
    buf[PNE_GPU_ENHANCE_DCB_DWORDS] = 0u;
    assert(pne_gpu_enhance_encode_guard_intact(buf) == 0);
    assert(pne_gpu_enhance_encode_ok(0, 15u, 0, 7u, 1, 1, 0) ==
           0);

    // Verdict matrix: only the all-exact row arms. The
    // device row (dispatch wrote nothing) is extent 0.
    assert(pne_gpu_enhance_encode_ok(0, 15u, 0, 7u, 1, 1, 1) ==
           1);
    assert(pne_gpu_enhance_encode_ok(0, 15u, 0, 0u, 1, 1, 1) ==
           0);  // disp zerado, result 0: never arm zeros
    assert(pne_gpu_enhance_encode_ok(0, 15u, -1, 0u, 1, 1, 1) ==
           0);  // rejected size
    assert(pne_gpu_enhance_encode_ok(-1, 0u, 0, 7u, 1, 1, 1) ==
           0);
    assert(pne_gpu_enhance_encode_ok(0, 14u, 0, 7u, 1, 1, 1) ==
           0);  // short SetCsShader leaves a gap dword
    assert(pne_gpu_enhance_encode_ok(0, 16u, 0, 7u, 1, 1, 1) ==
           0);  // long SetCsShader eats user-data
    assert(pne_gpu_enhance_encode_ok(0, 15u, 0, 7u, 1, 0, 1) ==
           0);  // fence build failed

    // Null buffers fail closed.
    assert(pne_gpu_enhance_encode_extent(nullptr, 12u) == 0u);
    assert(pne_gpu_enhance_encode_guard_intact(nullptr) == 0);
    pne_gpu_enhance_encode_fill_sentinel(nullptr, 12u);

    // Arena bound: the whole 16-byte descriptor table at
    // +8192 ends below 4 GiB. The device hint arena
    // (0x40000000, arena_hi=0 low=1) passes; the old probe
    // arena (hi=8) and a table straddling 4 GiB fail. The
    // old check (base+8192 <= 0xFFFFFFFF) accepted a base
    // whose table crossed the bound.
    assert(pne_gpu_enhance_arena_low_enough(0x40000000ull) ==
           1);
    assert(pne_gpu_enhance_arena_low_enough(0x800000000ull) ==
           0);
    assert(pne_gpu_enhance_arena_low_enough(0ull) == 0);
    constexpr uint64_t kTableEndExact =
        0x100000000ull - PNE_GPU_ENHANCE_TABLE_OFFSET -
        PNE_GPU_ENHANCE_TABLE_BYTES;
    assert(pne_gpu_enhance_arena_low_enough(kTableEndExact) ==
           1);
    assert(pne_gpu_enhance_arena_low_enough(kTableEndExact +
                                            4ull) == 0);

    // Exact first-failure naming for klog, DCB order.
    assert(std::strcmp(pne_gpu_enhance_encode_blocker(
               0, 15u, 0, 7u, 1, 1, 1), "none") == 0);
    assert(std::strcmp(pne_gpu_enhance_encode_blocker(
               -1, 0u, 0, 7u, 1, 1, 1),
               "gpu_enhance_encode_set_failed") == 0);
    assert(std::strcmp(pne_gpu_enhance_encode_blocker(
               0, 25u, 0, 7u, 1, 1, 1),
               "gpu_enhance_encode_set_extent_mismatch") == 0);
    assert(std::strcmp(pne_gpu_enhance_encode_blocker(
               0, 15u, -1, 0u, 1, 1, 1),
               "gpu_enhance_encode_dispatch_failed") == 0);
    assert(std::strcmp(pne_gpu_enhance_encode_blocker(
               0, 15u, 0, 9u, 1, 1, 1),
               "gpu_enhance_encode_dispatch_extent_mismatch") == 0);
    assert(std::strcmp(pne_gpu_enhance_encode_blocker(
               0, 15u, 0, 7u, 0, 1, 1),
               "gpu_enhance_encode_pad_failed") == 0);
    assert(std::strcmp(pne_gpu_enhance_encode_blocker(
               0, 15u, 0, 7u, 1, 0, 1),
               "gpu_enhance_encode_fence_build_failed") == 0);
    assert(std::strcmp(pne_gpu_enhance_encode_blocker(
               0, 15u, 0, 7u, 1, 1, 0),
               "gpu_enhance_encode_guard_overwritten") == 0);
    // Blocker "none" is exactly the arm verdict.
    assert((std::strcmp(pne_gpu_enhance_encode_blocker(
                0, 15u, 0, 7u, 1, 1, 1), "none") == 0) ==
           (pne_gpu_enhance_encode_ok(0, 15u, 0, 7u, 1, 1, 1) != 0));

    std::printf("gpu_enhance_encode ok\n");
    return 0;
}
