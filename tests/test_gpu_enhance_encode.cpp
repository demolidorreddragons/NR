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
// candidate sizes the on-device probe tries (the
// DispatchDirect footprint itself is not host-closable).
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
    assert(PNE_GPU_ENHANCE_SET_DWORDS == 25u);
    assert(PNE_GPU_ENHANCE_USER_DATA_DWORDS == 10u);
    assert(PNE_GPU_ENHANCE_DISPATCH_DWORDS == 12u);
    assert(PNE_GPU_ENHANCE_FENCE_DWORDS == 6u);
    assert(PNE_GPU_ENHANCE_DISPATCH_OFFSET == 35u);
    assert(PNE_GPU_ENHANCE_FENCE_OFFSET == 47u);
    assert(PNE_GPU_ENHANCE_DCB_DWORDS == 53u);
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
    // SetCsShader candidates: observed device extent 15,
    // budget 25, both in bytes. Arm verdict stays exact-25.
    assert(PNE_GPU_ENHANCE_SET_SIZE_CANDIDATES == 4u);
    const uint32_t want_set[] = {15u, 25u, 60u, 100u};
    for (uint32_t i = 0; i < 4u; ++i)
        assert(kPneGpuEnhanceSetSizeCandidates[i] == want_set[i]);
    assert(PNE_GPU_ENHANCE_SET_PROBE_SCRATCH_DWORDS >= 25u);
    assert(pne_gpu_enhance_encode_ok(0, 15u, 0, 12u, 1, 1) ==
           0);  // device extent: probe, never arm as-is

    // Extent: nothing written (the device disp= zero case,
    // now sentinel) measures 0, not a plausible packet.
    uint32_t buf[PNE_GPU_ENHANCE_DCB_GUARD_DWORDS];
    pne_gpu_enhance_encode_fill_sentinel(
        buf, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS);
    assert(pne_gpu_enhance_encode_extent(
               buf, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS) == 0u);
    assert(pne_gpu_enhance_encode_guard_intact(buf) == 1);

    // Exact-budget packets measure exact extents.
    fill(buf, PNE_GPU_ENHANCE_SET_DWORDS, 0xC0007600u);
    assert(pne_gpu_enhance_encode_extent(
               buf, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS) == 25u);
    uint32_t* disp = buf + PNE_GPU_ENHANCE_DISPATCH_OFFSET;
    pne_gpu_enhance_encode_fill_sentinel(
        disp, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS -
                  PNE_GPU_ENHANCE_DISPATCH_OFFSET);
    fill(disp, PNE_GPU_ENHANCE_DISPATCH_DWORDS, 0xC0021500u);
    assert(pne_gpu_enhance_encode_extent(
               disp, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS -
                         PNE_GPU_ENHANCE_DISPATCH_OFFSET) ==
           12u);

    // Short packet (9-dword footprint reading): extent 9,
    // verdict refuses to arm the 12-dword layout.
    pne_gpu_enhance_encode_fill_sentinel(
        disp, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS -
                  PNE_GPU_ENHANCE_DISPATCH_OFFSET);
    fill(disp, 9u, 0xC0021500u);
    const uint32_t short_extent = pne_gpu_enhance_encode_extent(
        disp, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS -
                  PNE_GPU_ENHANCE_DISPATCH_OFFSET);
    assert(short_extent == 9u);
    assert(pne_gpu_enhance_encode_ok(0, 25u, 0, short_extent,
                                     1, 1) == 0);

    // Long packet (13-dword reading) overruns into the
    // fence slot: extent 13, verdict refuses.
    pne_gpu_enhance_encode_fill_sentinel(
        disp, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS -
                  PNE_GPU_ENHANCE_DISPATCH_OFFSET);
    fill(disp, 13u, 0xC0021500u);
    assert(pne_gpu_enhance_encode_extent(
               disp, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS -
                         PNE_GPU_ENHANCE_DISPATCH_OFFSET) ==
           13u);
    assert(pne_gpu_enhance_encode_ok(0, 25u, 0, 13u, 1, 1) ==
           0);

    // Guard violation past the whole DCB is caught even
    // when both packets look exact.
    pne_gpu_enhance_encode_fill_sentinel(
        buf, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS);
    buf[PNE_GPU_ENHANCE_DCB_DWORDS] = 0u;
    assert(pne_gpu_enhance_encode_guard_intact(buf) == 0);
    assert(pne_gpu_enhance_encode_ok(0, 25u, 0, 12u, 1, 0) ==
           0);

    // Verdict matrix: only the all-exact row arms. The
    // device row (dispatch wrote nothing) is extent 0.
    assert(pne_gpu_enhance_encode_ok(0, 25u, 0, 12u, 1, 1) ==
           1);
    assert(pne_gpu_enhance_encode_ok(0, 25u, 0, 0u, 1, 1) ==
           0);  // disp zerado, result 0: never arm zeros
    assert(pne_gpu_enhance_encode_ok(0, 25u, -1, 0u, 1, 1) ==
           0);  // rejected size
    assert(pne_gpu_enhance_encode_ok(-1, 0u, 0, 12u, 1, 1) ==
           0);
    assert(pne_gpu_enhance_encode_ok(0, 24u, 0, 12u, 1, 1) ==
           0);  // short SetCsShader leaves a gap dword
    assert(pne_gpu_enhance_encode_ok(0, 26u, 0, 12u, 1, 1) ==
           0);  // long SetCsShader eats user-data
    assert(pne_gpu_enhance_encode_ok(0, 25u, 0, 12u, 0, 1) ==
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
               0, 25u, 0, 12u, 1, 1), "none") == 0);
    assert(std::strcmp(pne_gpu_enhance_encode_blocker(
               -1, 0u, 0, 12u, 1, 1),
               "gpu_enhance_encode_set_failed") == 0);
    assert(std::strcmp(pne_gpu_enhance_encode_blocker(
               0, 24u, 0, 12u, 1, 1),
               "gpu_enhance_encode_set_extent_mismatch") == 0);
    assert(std::strcmp(pne_gpu_enhance_encode_blocker(
               0, 25u, -1, 0u, 1, 1),
               "gpu_enhance_encode_dispatch_failed") == 0);
    assert(std::strcmp(pne_gpu_enhance_encode_blocker(
               0, 25u, 0, 9u, 1, 1),
               "gpu_enhance_encode_dispatch_extent_mismatch") == 0);
    assert(std::strcmp(pne_gpu_enhance_encode_blocker(
               0, 25u, 0, 12u, 0, 1),
               "gpu_enhance_encode_fence_build_failed") == 0);
    assert(std::strcmp(pne_gpu_enhance_encode_blocker(
               0, 25u, 0, 12u, 1, 0),
               "gpu_enhance_encode_guard_overwritten") == 0);
    // Blocker "none" is exactly the arm verdict.
    assert((std::strcmp(pne_gpu_enhance_encode_blocker(
                0, 25u, 0, 12u, 1, 1), "none") == 0) ==
           (pne_gpu_enhance_encode_ok(0, 25u, 0, 12u, 1, 1) != 0));

    std::printf("gpu_enhance_encode ok\n");
    return 0;
}
