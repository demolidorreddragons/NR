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


    // DCB packet-stream verdict: extents prove length, not
    // PM4. Synthetic driver DCB in the device layout (Set
    // one contiguous SET_SH_REG NUM_THREAD_X..RSRC2 = 15,
    // user-data ours, EVENT_WRITE + DISPATCH_DIRECT = 7,
    // NOP pads, fence) must validate; every corruption that
    // keeps the extents exact must still refuse to arm.
    {
        auto pkt3 = [](uint32_t op, uint32_t body) {
            // Driver-real headers: compute shader-type bit1
            // on SET_SH_REG/DISPATCH_DIRECT (c0027602 /
            // c0031502 on device 2026-12-14).
            const uint32_t low =
                (op == 0x76u || op == 0x15u) ? 2u : 0u;
            return (3u << 30) | ((body - 1u) << 16) |
                   (op << 8) | low;
        };
        uint32_t ud[PNE_GPU_ENHANCE_USER_DATA_DWORDS];
        ud[0] = pkt3(0x76u, 9u); ud[1] = 0x242u;
        for (uint32_t i = 2; i < 10u; ++i) ud[i] = 0x1000u + i;
        uint32_t fence[PNE_GPU_ENHANCE_FENCE_DWORDS];
        fence[0] = pkt3(0x47u, 5u);
        for (uint32_t i = 1; i < 6u; ++i) fence[i] = 0x2000u + i;
        uint32_t dcb[PNE_GPU_ENHANCE_DCB_DWORDS] = {};
        uint32_t m = 0;
        dcb[m++] = pkt3(0x76u, 14u);
        dcb[m++] = 0x207u;  // NUM_THREAD_X..RSRC2
        dcb[m++] = 8u; dcb[m++] = 8u; dcb[m++] = 1u;
        dcb[m++] = 0u; dcb[m++] = 0u;
        dcb[m++] = 0x2000000u; dcb[m++] = 0u;  // PGM_LO/HI
        dcb[m++] = 0u; dcb[m++] = 0u; dcb[m++] = 0u; dcb[m++] = 0u;
        dcb[m++] = 0x1234u; dcb[m++] = 0x5678u;
        assert(m == 15u);
        assert(pne_gpu_enhance_encode_pad_nop(dcb, 15u, 25u));
        for (uint32_t i = 0; i < 10u; ++i) dcb[25u + i] = ud[i];
        m = 35u;
        dcb[m++] = pkt3(0x46u, 1u); dcb[m++] = 0x407u;
        dcb[m++] = pkt3(0x15u, 4u);
        dcb[m++] = 8u; dcb[m++] = 8u; dcb[m++] = 1u; dcb[m++] = 2u;
        assert(m == 42u);
        assert(pne_gpu_enhance_encode_pad_nop(dcb + 35u, 7u, 9u));
        for (uint32_t i = 0; i < 6u; ++i) dcb[44u + i] = fence[i];
        const uint32_t stage[7] = {0x2000000u, 0u, 0x1234u,
                                   0x5678u, 8u, 8u, 1u};
        auto verdict = [&]() {
            return pne_gpu_enhance_dcb_validate(
                dcb, ud, fence, 8u, 8u, stage);
        };
        PneGpuEnhanceDcbVerdict v = verdict();
        assert(v.valid && std::strcmp(v.blocker, "none") == 0);
        assert(v.packets == 7u);
        uint32_t good[PNE_GPU_ENHANCE_DCB_DWORDS];
        for (uint32_t i = 0; i < 50u; ++i) good[i] = dcb[i];
        auto restore = [&]() {
            for (uint32_t i = 0; i < 50u; ++i) dcb[i] = good[i];
        };
        // Zeroed dispatch packet, extent still 7: the
        // disp=zero shape must never arm.
        restore();
        for (uint32_t i = 35u; i < 42u; ++i) dcb[i] = 0u;
        v = verdict();
        assert(!v.valid && std::strcmp(
            v.blocker,
            "gpu_enhance_dcb_dispatch_stream_invalid") == 0);
        // Garbage Set header, extent still 15.
        restore(); dcb[0] = 0xDEADBEEFu;
        v = verdict();
        assert(!v.valid && std::strcmp(
            v.blocker, "gpu_enhance_dcb_set_stream_invalid") == 0);
        // Packet claiming past its segment into the pad.
        restore(); dcb[0] = pkt3(0x76u, 20u);
        assert(!verdict().valid);
        // Wrong PGM_LO: shader address not the staged code.
        restore(); dcb[7] ^= 1u;
        v = verdict();
        assert(!v.valid && std::strcmp(
            v.blocker, "gpu_enhance_dcb_pgm_mismatch") == 0);
        // Wrong dispatch grid.
        restore(); dcb[38] = 9u;
        v = verdict();
        assert(!v.valid && std::strcmp(
            v.blocker,
            "gpu_enhance_dcb_dispatch_groups_mismatch") == 0);
        // Dispatch missing (flush + NOP tiling instead).
        restore();
        dcb[37] = pkt3(0x10u, 6u);  // NOP lands at 44
        dcb[38] = dcb[39] = dcb[40] = dcb[41] = 0u;
        dcb[42] = dcb[43] = 0u;
        v = verdict();
        assert(!v.valid && std::strcmp(
            v.blocker, "gpu_enhance_dcb_dispatch_missing") == 0);
        // Second dispatch in the Set segment.
        restore();
        dcb[0] = pkt3(0x15u, 4u);
        assert(!verdict().valid);
        // Pad body nonzero / pad header wrong.
        restore(); dcb[20] = 1u;
        v = verdict();
        assert(!v.valid && std::strcmp(
            v.blocker, "gpu_enhance_dcb_pad_invalid") == 0);
        restore(); dcb[42] = 0u;
        assert(!verdict().valid);
        // User-data / fence altered after build.
        restore(); dcb[27] ^= 1u;
        v = verdict();
        assert(!v.valid && std::strcmp(
            v.blocker,
            "gpu_enhance_dcb_user_data_mismatch") == 0);
        restore(); dcb[49] ^= 1u;
        v = verdict();
        assert(!v.valid && std::strcmp(
            v.blocker, "gpu_enhance_dcb_fence_mismatch") == 0);
        // Graphics-typed Set packet (low byte 0, the old
        // hand-built shape): writes graphics SH registers,
        // proves no compute state, must refuse. This exact
        // shape was previously REQUIRED, rejecting every
        // real driver DCB (c0027602) on device.
        restore(); dcb[0] &= ~2u;
        v = verdict();
        assert(!v.valid && std::strcmp(
            v.blocker, "gpu_enhance_dcb_set_stream_invalid") == 0);
        // Predicated Set packet: writes may not execute, so
        // they prove nothing even with exact extents.
        restore(); dcb[0] |= 1u;
        v = verdict();
        assert(!v.valid && std::strcmp(
            v.blocker, "gpu_enhance_dcb_set_stream_invalid") == 0);
        // RSRC / NUM_THREAD final values wrong: PGM_LO alone
        // was checked before, so these armed.
        restore(); dcb[13] ^= 1u;  // RSRC1
        v = verdict();
        assert(!v.valid && std::strcmp(
            v.blocker,
            "gpu_enhance_dcb_register_mismatch") == 0);
        restore(); dcb[2] = 16u;  // NUM_THREAD_X
        v = verdict();
        assert(!v.valid && std::strcmp(
            v.blocker,
            "gpu_enhance_dcb_register_mismatch") == 0);
        restore(); dcb[8] = 1u;  // PGM_HI nonzero
        assert(!verdict().valid);
        // Dispatch segment overwriting USER_DATA_2 (table
        // pointer) after our packet: flush slot becomes a
        // SET_SH_REG, dispatch shrinks to fit the segment.
        restore();
        dcb[35] = pkt3(0x76u, 2u); dcb[36] = 0x242u;
        dcb[37] = 0xDEADu;
        dcb[38] = pkt3(0x15u, 3u);
        dcb[39] = 8u; dcb[40] = 8u; dcb[41] = 1u;
        v = verdict();
        assert(!v.valid);
        // A SET_SH_REG in the dispatch segment cannot fit
        // beside a complete dispatch in the 7-dword extent
        // (3 + 5 > 7), so tiling/groups already refuse it;
        // final-register equality is the second line if the
        // driver footprint ever changes.
        restore();
        dcb[35] = pkt3(0x76u, 2u); dcb[36] = 0x20cu;
        dcb[37] = pkt3(0x15u, 4u);
        dcb[38] = 8u; dcb[39] = 8u; dcb[40] = 1u; dcb[41] = 2u;
        assert(!verdict().valid);
        // SET_SH_REG range escaping the compute SH window.
        restore(); dcb[1] = 0x27fu;
        v = verdict();
        assert(!v.valid && std::strcmp(
            v.blocker, "gpu_enhance_dcb_set_stream_invalid") == 0);
        restore();
        // Null / zero inputs fail closed.
        v = pne_gpu_enhance_dcb_validate(nullptr, ud, fence, 8u,
                                         8u, stage);
        assert(!v.valid);
        restore();
        v = pne_gpu_enhance_dcb_validate(dcb, ud, fence, 0u, 8u,
                                         stage);
        assert(!v.valid);
    }

    // Real driver shape (device 2026-12-14, klog
    // 49315662666): Set packets 4+4+5 then a driver NOP
    // header at 13 landing exactly at 25 (extent 15: header
    // + first body dword, rest sentinel), Dispatch 5 then
    // NOP header at 40 landing exactly at 44 (extent 7).
    // complete_tail must zero the NOP bodies without
    // overwriting their headers, and the validator must
    // tile the full reserved slots and accept.
    {
        auto pkt3 = [](uint32_t op, uint32_t body) {
            const uint32_t low =
                (op == 0x76u || op == 0x15u) ? 2u : 0u;
            return (3u << 30) | ((body - 1u) << 16) |
                   (op << 8) | low;
        };
        uint32_t ud[PNE_GPU_ENHANCE_USER_DATA_DWORDS];
        ud[0] = pkt3(0x76u, 9u); ud[1] = 0x242u;
        for (uint32_t i = 2; i < 10u; ++i) ud[i] = 0x1000u + i;
        uint32_t fence[PNE_GPU_ENHANCE_FENCE_DWORDS];
        fence[0] = pkt3(0x47u, 5u);
        for (uint32_t i = 1; i < 6u; ++i) fence[i] = 0x2000u + i;
        const uint32_t stage[7] = {0x2000000u, 0u, 0x1234u,
                                   0x5678u, 8u, 8u, 1u};
        uint32_t dcb[PNE_GPU_ENHANCE_DCB_GUARD_DWORDS];
        auto build_driver = [&]() {
            pne_gpu_enhance_encode_fill_sentinel(
                dcb, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS);
            uint32_t m = 0;
            dcb[m++] = pkt3(0x76u, 3u); dcb[m++] = 0x20cu;
            dcb[m++] = stage[0]; dcb[m++] = stage[1];
            dcb[m++] = pkt3(0x76u, 3u); dcb[m++] = 0x212u;
            dcb[m++] = stage[2]; dcb[m++] = stage[3];
            dcb[m++] = pkt3(0x76u, 4u); dcb[m++] = 0x207u;
            dcb[m++] = stage[4]; dcb[m++] = stage[5];
            dcb[m++] = stage[6];
            assert(m == 13u);
            dcb[m++] = (3u << 30) | (10u << 16) | (0x10u << 8);
            dcb[m++] = 0u;  // first NOP body dword written
            assert(m == 15u);
            assert(pne_gpu_enhance_encode_extent(dcb, 25u) ==
                   15u);
            for (uint32_t i = 0; i < 10u; ++i)
                dcb[25u + i] = ud[i];
            m = 35u;
            dcb[m++] = pkt3(0x15u, 4u);
            dcb[m++] = 8u; dcb[m++] = 8u; dcb[m++] = 1u;
            dcb[m++] = 1u;  // driver initiator
            assert(m == 40u);
            dcb[m++] = (3u << 30) | (2u << 16) | (0x10u << 8);
            dcb[m++] = 0u;
            assert(m == 42u);
            assert(pne_gpu_enhance_encode_extent(dcb + 35u, 9u) ==
                   7u);
            for (uint32_t i = 0; i < 6u; ++i)
                dcb[44u + i] = fence[i];
        };
        build_driver();
        const uint32_t set_nop_header = dcb[13];
        const uint32_t disp_nop_header = dcb[40];
        assert(pne_gpu_enhance_encode_complete_tail(dcb, 15u,
                                                    25u));
        assert(pne_gpu_enhance_encode_complete_tail(dcb + 35u,
                                                    7u, 9u));
        assert(dcb[13] == set_nop_header);
        assert(dcb[40] == disp_nop_header);
        for (uint32_t i = 14; i < 25u; ++i) assert(dcb[i] == 0u);
        for (uint32_t i = 41; i < 44u; ++i) assert(dcb[i] == 0u);
        PneGpuEnhanceDcbVerdict v =
            pne_gpu_enhance_dcb_validate(dcb, ud, fence, 8u, 8u,
                                         stage);
        assert(v.valid && v.packets == 8u);
        // Refusals: NOP landing short of the reserved end.
        build_driver();
        dcb[13] = (3u << 30) | (9u << 16) | (0x10u << 8);
        assert(!pne_gpu_enhance_encode_complete_tail(dcb, 15u,
                                                     25u));
        // NOP with shader-type low byte set.
        build_driver();
        dcb[13] |= 2u;
        assert(!pne_gpu_enhance_encode_complete_tail(dcb, 15u,
                                                     25u));
        // NOP body nonzero (not sentinel/zero): never zero
        // over driver data, never validate.
        build_driver();
        dcb[20] = 0xDEADu;
        assert(!pne_gpu_enhance_encode_complete_tail(dcb, 15u,
                                                     25u));
        build_driver();
        assert(pne_gpu_enhance_encode_complete_tail(dcb, 15u,
                                                    25u));
        assert(pne_gpu_enhance_encode_complete_tail(dcb + 35u,
                                                    7u, 9u));
        dcb[20] = 1u;
        v = pne_gpu_enhance_dcb_validate(dcb, ud, fence, 8u, 8u,
                                         stage);
        assert(!v.valid && std::strcmp(
            v.blocker, "gpu_enhance_dcb_pad_invalid") == 0);
        // Crossing non-NOP packet past the written extent.
        build_driver();
        dcb[8] = pkt3(0x76u, 20u);
        assert(!pne_gpu_enhance_encode_complete_tail(dcb, 15u,
                                                     25u));
    }

    std::printf("gpu_enhance_encode ok\n");
    return 0;
}
