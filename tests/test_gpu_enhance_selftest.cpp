// Host proof for the GPU image_enhance self-test (NR v15,
// frente 2 SHADER GPU).
//
// Device context: the v13 klog showed `gpu_enhance ready=0
// blockers=111` (0x6F: probe symbols/submits/arena/fence
// unproven + display descriptor + hook submit unproven;
// the enhance shader itself was present, bit 4 clear) and
// `arm_failed stage=enhance`, so the shader never ran on the
// console. What the host CAN prove -- and this test does --
// is that the self-test dispatch, as staged by the bridge,
// executes bit-exact against the CPU reference when the GPU
// runs it: 4096/4096 pixels, mismatches=0.
//
// Chain proved here, end to end through the real bridge:
//   1. A fully-proven fence probe (symbols/submits/arena/
//      fence) at a low garlic arena leaves only the
//      display-descriptor + hook-submit blockers (0x60):
//      evidence-fed, cleared by the exact self-test report
//      in section 8, never structural.
//   2. Self-test prepare fails closed at a high arena
//      (table >= 4 GiB) and succeeds once at the low arena,
//      with the exact stage registers / V# descriptor /
//      user-data DCB the device DCB consumes.
//   3. The .sb RSRC2 decode (gfx8 COMPUTE_PGM_RSRC2) pins
//      the ABI the DCB relies on: USER_SGPR 12, TGID X/Y,
//      no LDS, no scratch.
//   4. The fence DCB encodes the arena-tail label.
//   5. The simulator (a transliteration of
//      image_enhance.comp, NOT of the CPU reference) runs
//      the prepared dispatch over the pattern surface and
//      the bridge verify reports mismatches=0.
//   6. Negative controls prove the zero is not vacuous:
//      untouched / wrong-param / wrong-format runs mismatch.
//   7. A differential sweep (both formats, edge pixels,
//      param grid) shows the simulator and the CPU reference
//      agree bit-exact everywhere, so the .comp math itself
//      is the CPU math.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "display_overlay.h"
#include "gnm_cs_backend.h"
#include "gnm_enhance_dispatch.h"
#include "gnm_gpu_probe.h"
#include "gpu_enhance_simulator.h"
#include "nr_runtime_bridge.h"
#include "shader_binaries.h"

using namespace pne::gcn8;

namespace {
// Low garlic arena: 2 MiB aligned, table at +8192 below
// 4 GiB (the 32-bit user SGPR bound). The device maps its
// enhance arena with the 0x40000000 hint for this reason.
constexpr std::uint64_t kArena = 0x40000000ull;
constexpr std::uint64_t kHighArena = 0x800000000ull;  // hi=8

// gfx8 COMPUTE_PGM_RSRC2 (amdgfxregs.h / gfx8.json):
// bit 0 SCRATCH_EN, bits [1,5] USER_SGPR, bit 6
// TRAP_PRESENT, bits 7/8/9 TGID_X/Y/Z_EN, bit 10
// TG_SIZE_EN, bits [11,12] TIDIG_COMP_CNT, bits [13,14]
// EXCP_EN_MSB, bits [15,23] LDS_SIZE.
std::uint32_t rsrc2_user_sgpr(std::uint32_t rsrc2) {
    return (rsrc2 >> 1) & 0x1fu;
}

std::uint32_t make_pixel10(std::uint32_t a, std::uint32_t r,
                           std::uint32_t g, std::uint32_t b) {
    return (a << 30) | (r << 20) | (g << 10) | b;
}
std::uint32_t make_pixel8(std::uint32_t a, std::uint32_t r,
                          std::uint32_t g, std::uint32_t b) {
    return (a << 24) | (r << 16) | (g << 8) | b;
}
}  // namespace

// Host proof tests call state-changing functions inside
// assert() (probe report, self-test prepare, dispatch
// simulation, verify); under NDEBUG those calls compile
// out and the test passes vacuously -- found 2026-12-11,
// when a Release run printed `mismatches=4096` for the
// self-test yet still printed "ok". Refuse that build
// instead of pretending to prove anything. CI builds with
// no build type, so asserts stay live there.
#ifdef NDEBUG
#error "Build host proof tests with asserts enabled (no NDEBUG)"
#endif

int main() {
    pne_nr_runtime_reset();
    pne_nr_runtime_set_preflight(1, 1, 1, 1, 1, 20, 1, 1);
    (void)pne_nr_runtime_combo_sample(1, 1000000);
    assert(pne_nr_runtime_overlay_on() == 1);

    // ---- 0. Pre-probe plan: the device blockers=111 ----
    // Before any probe report, the plan is exactly the
    // 2026-12-12 klog line (ready=0 blockers=111
    // groups=480x270 pixels=8294400 at 3840x2160): bits
    // 0..3 probe-unproven + bit 5 display descriptor +
    // bit 6 hook submit. Bit 4 is clear (image_enhance
    // embedded), bits 7/8 clear (overlay on, surface
    // qualified). 111 is the toggle-ON snapshot, not a
    // shader/arena failure; section 1 proves the probe
    // clears bits 0..3, leaving 96 (0x60).
    {
        PneNrGpuEnhancePlan pre{};
        assert(pne_nr_runtime_gpu_enhance_plan(
                   (std::int32_t)0x88000000u, 0, 3840, 2160,
                   3840, &pre) == 0);
        assert(pre.ready == 0);
        assert(pre.blockers == 111u);
        assert(pre.blockers ==
               (PNE_NR_GPU_BLOCK_SYMBOLS |
                PNE_NR_GPU_BLOCK_SUBMITS |
                PNE_NR_GPU_BLOCK_ARENA |
                PNE_NR_GPU_BLOCK_FENCE |
                PNE_NR_GPU_BLOCK_DESCRIPTOR |
                PNE_NR_GPU_BLOCK_HOOK_SUBMIT));
        assert((pre.blockers &
                PNE_NR_GPU_BLOCK_SHADER_ABSENT) == 0);
        assert((pre.blockers &
                PNE_NR_GPU_BLOCK_OVERLAY_OFF) == 0);
        assert((pre.blockers & PNE_NR_GPU_BLOCK_SURFACE) == 0);
        // Raw coverage: pitch x padded height (2160->2176).
        assert(pre.groups_x == 480 && pre.groups_y == 272);
        assert(pre.pixel_count == 3840ull * 2176);
    }

    // Prepare before any fence proof: named exactly, and the
    // failure does not consume the one-shot (section 2 works).
    {
        PneNrGpuEnhanceSelfTest early{};
        const char* blocker = nullptr;
        assert(pne_nr_runtime_gpu_enhance_selftest_prepare_ex(
                   kArena, &early, &blocker) == 0);
        assert(blocker != nullptr &&
               std::strcmp(blocker,
                           "gpu_selftest_fence_unproven") == 0);
    }

    // ---- 1. Fully-proven fence probe at the low arena ----
    assert(pne_nr_runtime_gpu_probe_begin() == 1);
    PneNrGpuProbeResult probe{};
    probe.resolved_mask = 7;
    probe.submits_allowed = 1;
    probe.alloc_result = probe.map_result = 0;
    probe.cpu_rw_ok = 1;
    probe.submit_result = probe.submit_done_result = 0;
    probe.label_seen = 1;
    probe.arena_base = kArena;
    assert(pne_nr_runtime_gpu_probe_report(&probe) == 0x70u);
    assert(pne_nr_runtime_gpu_probe_blockers() == 0x70u);

    // Full-display enhance plan: shader bit clears (the .sb
    // is embedded), probe bits clear; descriptor + hook
    // submit stay set until the self-test evidence report
    // in section 8 -- missing evidence, not a dead gate.
    PneNrGpuEnhancePlan plan{};
    assert(pne_nr_runtime_gpu_enhance_plan(
               (std::int32_t)0x88000000u, 0, 3840, 2160, 3840,
               &plan) == 0);
    assert(plan.ready == 0);
    assert(plan.blockers ==
           (PNE_NR_GPU_BLOCK_DESCRIPTOR |
            PNE_NR_GPU_BLOCK_HOOK_SUBMIT));
    assert(plan.groups_x == 480 && plan.groups_y == 272);
    assert(plan.pixel_count == 3840ull * 2176);
    assert(plan.ten_bit == 1);

    // ---- 2. Prepare: high arena fails, low arena succeeds --
    PneNrGpuEnhanceSelfTest selftest{};
    assert(pne_nr_runtime_gpu_enhance_selftest_prepare(
               kHighArena, &selftest) == 0);
    // Failed prepare leaves *out untouched (staging fix):
    // a sentinel-filled struct survives both a failure at
    // the first build step (high arena: code address >=
    // 2^40) and a failure at the last build step (arena
    // 0xFFFFE000: table address > 4 GiB -- stage registers
    // and the V# build, the user-data DCB does not). The
    // old code returned 0 with *out half-filled (code
    // pointer/bytes, offsets, groups, pixel count set).
    // Neither failure consumes the one-shot: the low-arena
    // prepare below still succeeds.
    {
        PneNrGpuEnhanceSelfTest dirty{};
        std::memset(&dirty, 0xA5, sizeof(dirty));
        PneNrGpuEnhanceSelfTest before = dirty;
        assert(pne_nr_runtime_gpu_enhance_selftest_prepare(
                   kHighArena, &dirty) == 0);
        assert(std::memcmp(&dirty, &before, sizeof(dirty)) == 0);
        constexpr std::uint64_t kTableOverflowArena = 0xFFFFE000ull;
        assert(pne_nr_runtime_gpu_enhance_selftest_prepare(
                   kTableOverflowArena, &dirty) == 0);
        assert(std::memcmp(&dirty, &before, sizeof(dirty)) == 0);
    }
    assert(pne_nr_runtime_gpu_enhance_selftest_prepare(
               kArena, &selftest) == 1);
    assert(selftest.groups_x == kEnhanceSelfTestGroupsX);
    assert(selftest.groups_y == kEnhanceSelfTestGroupsY);
    assert(selftest.pixel_count == kEnhanceSelfTestPixels);
    assert(selftest.code_offset == kEnhanceSelfTestCodeOffset);
    assert(selftest.table_offset == kEnhanceSelfTestTableOffset);
    assert(selftest.surface_offset ==
           kEnhanceSelfTestSurfaceOffset);
    assert(selftest.code_data != nullptr &&
           selftest.code_bytes == 940);
    // One-shot: second prepare fails closed, named exactly.
    assert(pne_nr_runtime_gpu_enhance_selftest_prepare(
               kArena, &selftest) == 0);
    {
        const char* blocker = nullptr;
        assert(pne_nr_runtime_gpu_enhance_selftest_prepare_ex(
                   kArena, &selftest, &blocker) == 0);
        assert(blocker != nullptr &&
               std::strcmp(blocker,
                           "gpu_selftest_already_attempted") == 0);
        assert(pne_nr_runtime_gpu_enhance_selftest_prepare_ex(
                   kArena, nullptr, &blocker) == 0);
        assert(std::strcmp(blocker,
                           "gpu_selftest_output_missing") == 0);
    }

    // Stage registers for sceGnmSetCsShader: code address
    // 256-aligned and < 2^40 (hi dword 0), RSRC1/2 from the
    // .sb, threadgroup 8x8x1.
    assert(selftest.stage_registers[0] ==
           static_cast<std::uint32_t>((kArena + 4096) >> 8));
    assert(selftest.stage_registers[1] == 0);
    assert(selftest.stage_registers[4] == 8);
    assert(selftest.stage_registers[5] == 8);
    assert(selftest.stage_registers[6] == 1);

    // V# descriptor: base = arena + surface offset,
    // num_records = 4096*4 bytes, word3 DST_SEL XYZW /
    // NUM_FORMAT UINT / DATA_FORMAT 32.
    assert(selftest.descriptor[0] ==
           static_cast<std::uint32_t>(kArena +
                                      kEnhanceSelfTestSurfaceOffset));
    assert(selftest.descriptor[1] == 0);
    assert(selftest.descriptor[2] == 4096u * 4u);
    assert(selftest.descriptor[3] ==
           ((4u << 0) | (5u << 3) | (6u << 6) | (7u << 9) |
            (4u << 12) | (4u << 15)));

    // User-data DCB: SET_SH_REG COMPUTE_USER_DATA_2..9,
    // table address (32-bit) + 7 push constants in .comp
    // order, fixed self-test params.
    assert(selftest.user_data_dcb[0] ==
           ((3u << 30) | (8u << 16) | (0x76u << 8) | 2u));
    assert(selftest.user_data_dcb[1] == 0x242u);  // USER_DATA_2
    assert(selftest.user_data_dcb[2] ==
           static_cast<std::uint32_t>(kArena +
                                      kEnhanceSelfTestTableOffset));
    assert(selftest.user_data_dcb[3] ==
           (1u | (kEnhanceSelfTestMultiplier << 8)));
    assert(selftest.user_data_dcb[4] == kEnhanceSelfTestPixels);
    assert(selftest.user_data_dcb[5] == kEnhanceSelfTestVeil);
    assert(selftest.user_data_dcb[6] == kEnhanceSelfTestVibrance);
    assert(selftest.user_data_dcb[7] == kEnhanceSelfTestClarity);
    assert(selftest.user_data_dcb[8] ==
           kEnhanceSelfTestDeepBlacks);
    assert(selftest.user_data_dcb[9] ==
           static_cast<std::uint32_t>(kEnhanceSelfTestTemperature));

    // ---- 3. Embedded .sb ABI: RSRC2 + slot table ----
    const ShaderBinary* shader = find_shader_binary("image_enhance");
    assert(shader != nullptr && shader->data != nullptr);
    SbCsRegisters regs{};
    assert(parse_sb_cs_registers(shader->data, shader->size,
                                 &regs) == GnmCsError::none);
    assert(regs.num_thread_x == 8 && regs.num_thread_y == 8 &&
           regs.num_thread_z == 1);
    assert(regs.needs_indirect_table);
    assert(regs.table_start_register == 2);
    assert(regs.scratch_bytes == 0);
    assert(regs.code_bytes == 940);
    assert(regs.code_bytes <= 1016);  // .sb chunk ceiling
    assert(selftest.stage_registers[2] == regs.rsrc1);
    assert(selftest.stage_registers[3] == regs.rsrc2);
    // USER_SGPR 12 = 2 ring + 1 table (s2) + 7 inline push
    // (s3..s9) + 2 grid-size pointer (s10..s11, driver);
    // workgroup ids + scratch offset are ACO system SGPRs
    // after the user range and are not counted here.
    assert(rsrc2_user_sgpr(regs.rsrc2) == 12);
    assert(((regs.rsrc2 >> 0) & 1u) == 0);   // SCRATCH_EN
    assert(((regs.rsrc2 >> 7) & 1u) == 1);   // TGID_X_EN
    assert(((regs.rsrc2 >> 8) & 1u) == 1);   // TGID_Y_EN
    assert(((regs.rsrc2 >> 9) & 1u) == 0);   // TGID_Z_EN
    assert(((regs.rsrc2 >> 10) & 1u) == 0);  // TG_SIZE_EN
    assert(((regs.rsrc2 >> 11) & 3u) == 1);  // TIDIG_COMP_CNT
    assert(((regs.rsrc2 >> 15) & 0x1ffu) == 0);  // LDS_SIZE

    // ---- 4. Fence DCB for the arena-tail label ----
    std::uint32_t fence[6] = {};
    const std::uint64_t label_addr = kArena + kGpuProbeLabelOffset;
    assert(pne_nr_runtime_gpu_probe_build_dcb(label_addr, fence) ==
           1);
    assert(fence[0] == ((3u << 30) | (4u << 16) | (0x47u << 8)));
    assert(fence[1] == (0x14u | (5u << 8)));
    assert(fence[2] == static_cast<std::uint32_t>(label_addr));
    assert(fence[3] ==
           (static_cast<std::uint32_t>(label_addr >> 32) |
            (3u << 24) | (2u << 29)));
    assert(fence[4] ==
           static_cast<std::uint32_t>(kGpuProbeFenceValue));
    assert(fence[5] ==
           static_cast<std::uint32_t>(kGpuProbeFenceValue >> 32));
    assert(pne_nr_runtime_gpu_probe_build_dcb(0, fence) == 0);

    // ---- 5. Arena layout: DCB/code/table/surface/label ----
    // all inside the 2 MiB garlic arena, non-overlapping.
    assert(kEnhanceSelfTestCodeOffset + 940 <=
           kEnhanceSelfTestTableOffset);
    assert(kEnhanceSelfTestTableOffset + 64 <=
           kEnhanceSelfTestSurfaceOffset);  // 64 B table slot
    assert(kEnhanceSelfTestSurfaceOffset + 4096u * 4u <=
           kGpuProbeLabelOffset);
    assert(53u * 4u <= kEnhanceSelfTestCodeOffset);  // DCB
    assert(kArena + kEnhanceSelfTestTableOffset <= 0xffffffffull);

    // ---- 6. Simulate the dispatch, verify mismatches=0 ----
    EnhanceSimParams params{};
    assert(decode_enhance_dispatch(selftest.user_data_dcb,
                                   selftest.descriptor,
                                   &params) == EnhanceSimError::none);
    assert(params.table_addr ==
           static_cast<std::uint32_t>(kArena +
                                      kEnhanceSelfTestTableOffset));
    assert(params.surface_addr ==
           kArena + kEnhanceSelfTestSurfaceOffset);
    assert(params.surface_bytes == 4096u * 4u);
    assert(params.pixel_count == 4096);
    assert(params.ten_bit == 1);

    static std::uint32_t surface[4096];
    pne_nr_runtime_gpu_enhance_selftest_fill(surface);
    // Untouched surface must mismatch: the verify path is
    // live, not a constant zero.
    {
        std::uint32_t first = 0, expected = 0, got = 0;
        const std::uint32_t untouched =
            pne_nr_runtime_gpu_enhance_selftest_verify(
                surface, &first, &expected, &got);
        assert(untouched > 0);
        assert(got == surface[first] && expected != got);
    }
    assert(simulate_enhance_dispatch(params, selftest.groups_x,
                                     selftest.groups_y, 8, 8,
                                     surface) == EnhanceSimError::none);
    {
        std::uint32_t first = 0, expected = 0, got = 0;
        const std::uint32_t mismatches =
            pne_nr_runtime_gpu_enhance_selftest_verify(
                surface, &first, &expected, &got);
        std::printf("gpu_enhance_selftest host pixels=%u "
                    "mismatches=%u first=%u expected=%08x "
                    "got=%08x\n",
                    selftest.pixel_count, mismatches, first,
                    expected, got);
        assert(mismatches == 0);
        // Success writes the sentinel first_index ==
        // pixel_count ("no first mismatch"), never a stale
        // first mismatch from an earlier verify.
        assert(first == kEnhanceSelfTestPixels && expected == 0 &&
               got == 0);
    }
    // Null surface: same sentinels, full mismatch count.
    {
        std::uint32_t first = 7, expected = 8, got = 9;
        assert(pne_nr_runtime_gpu_enhance_selftest_verify(
                   nullptr, &first, &expected, &got) ==
               kEnhanceSelfTestPixels);
        assert(first == kEnhanceSelfTestPixels && expected == 0 &&
               got == 0);
    }

    // Negative controls: a wrong param or a wrong format in
    // the simulated dispatch must mismatch, so the zero
    // above is evidence, not a vacuous pass.
    {
        static std::uint32_t probe_surface[4096];
        EnhanceSimParams wrong = params;
        wrong.veil_reduction += 1;
        pne_nr_runtime_gpu_enhance_selftest_fill(probe_surface);
        assert(simulate_enhance_dispatch(
                   wrong, 8, 8, 8, 8, probe_surface) ==
               EnhanceSimError::none);
        assert(pne_nr_runtime_gpu_enhance_selftest_verify(
                   probe_surface, nullptr, nullptr, nullptr) > 0);
        wrong = params;
        wrong.ten_bit = 0;
        pne_nr_runtime_gpu_enhance_selftest_fill(probe_surface);
        assert(simulate_enhance_dispatch(
                   wrong, 8, 8, 8, 8, probe_surface) ==
               EnhanceSimError::none);
        assert(pne_nr_runtime_gpu_enhance_selftest_verify(
                   probe_surface, nullptr, nullptr, nullptr) > 0);
    }
    // Bad grids fail closed without touching the surface.
    {
        static std::uint32_t probe_surface[4096];
        pne_nr_runtime_gpu_enhance_selftest_fill(probe_surface);
        std::uint32_t before = probe_surface[0];
        // 7x8 groups cover only 3584 threads: coverage gap.
        assert(simulate_enhance_dispatch(params, 7, 8, 8, 8,
                                         probe_surface) ==
               EnhanceSimError::coverage_gap);
        assert(probe_surface[0] == before);
        assert(simulate_enhance_dispatch(params, 0, 8, 8, 8,
                                         probe_surface) ==
               EnhanceSimError::bad_dispatch_dims);
    }
    // Bad DCB/descriptor decode fails closed.
    {
        std::uint32_t bad_dcb[10];
        for (int i = 0; i < 10; ++i)
            bad_dcb[i] = selftest.user_data_dcb[i];
        bad_dcb[0] ^= 0xffu;
        EnhanceSimParams out{};
        assert(decode_enhance_dispatch(bad_dcb,
                                       selftest.descriptor,
                                       &out) ==
               EnhanceSimError::bad_user_data_header);
        std::uint32_t bad_desc[4];
        for (int i = 0; i < 4; ++i)
            bad_desc[i] = selftest.descriptor[i];
        bad_desc[3] ^= 1u;
        assert(decode_enhance_dispatch(selftest.user_data_dcb,
                                       bad_desc, &out) ==
               EnhanceSimError::bad_descriptor_word3);
        bad_desc[3] = selftest.descriptor[3];
        bad_desc[2] = 4096u * 4u - 4u;  // V# short of the
        // pixel_count the DCB promises: fail-closed.
        assert(decode_enhance_dispatch(selftest.user_data_dcb,
                                       bad_desc, &out) ==
               EnhanceSimError::bad_descriptor_size);
    }

    // ---- 7. Differential sweep: simulator vs CPU ref ----
    // Both formats, edge pixels, full param grid. Any
    // single mismatch fails the test: the .comp math and
    // the CPU math must be bit-identical, not close.
    const std::uint32_t chan10[] = {0, 1, 2, 511, 512, 1022, 1023};
    const std::uint32_t chan8[] = {0, 1, 2, 127, 128, 254, 255};
    const std::uint32_t veils[] = {0, 1, 40, 100};
    const std::uint32_t vibs[] = {0, 1, 50, 100};
    const std::uint32_t clars[] = {0, 30, 100};
    const std::uint32_t blacks[] = {0, 20, 100};
    const std::int32_t temps[] = {-50, -10, 0, 10, 50};
    std::uint64_t compared = 0;
    std::uint64_t swept_mismatches = 0;
    for (int ten = 0; ten <= 1; ++ten) {
        const std::int32_t format =
            ten ? (std::int32_t)0x88000000u
                : (std::int32_t)0x80000000u;
        for (std::uint32_t vi = 0; vi < 4; ++vi)
            for (std::uint32_t bi = 0; bi < 4; ++bi)
                for (std::uint32_t ci = 0; ci < 3; ++ci)
                    for (std::uint32_t di = 0; di < 3; ++di)
                        for (std::uint32_t ti = 0; ti < 5; ++ti) {
                            EnhanceSimParams p{};
                            p.ten_bit = ten;
                            p.pixel_count = 4096;
                            p.veil_reduction = veils[vi];
                            p.vibrance = vibs[bi];
                            p.clarity = clars[ci];
                            p.deep_blacks = blacks[di];
                            p.color_temperature = temps[ti];
                            const DisplayEnhanceParams ref{
                                static_cast<std::uint8_t>(p.veil_reduction),
                                static_cast<std::uint8_t>(p.vibrance),
                                static_cast<std::uint8_t>(p.clarity),
                                static_cast<std::uint8_t>(p.deep_blacks),
                                static_cast<std::int8_t>(
                                    p.color_temperature)};
                            // Edge pixels: channel extremes
                            // crossed, both alpha extremes.
                            for (std::uint32_t ri = 0; ri < 7; ++ri)
                                for (std::uint32_t gi = 0; gi < 7; ++gi)
                                    for (std::uint32_t xi = 0; xi < 7;
                                         ++xi) {
                                        const std::uint32_t px =
                                            ten
                                                ? make_pixel10(
                                                      (ri + gi) & 3u,
                                                      chan10[ri],
                                                      chan10[gi],
                                                      chan10[xi])
                                                : make_pixel8(
                                                      (ri & 1u)
                                                          ? 0xffu
                                                          : 0u,
                                                      chan8[ri],
                                                      chan8[gi],
                                                      chan8[xi]);
                                        const std::uint32_t got =
                                            simulate_enhance_pixel(px,
                                                                   p);
                                        const std::uint32_t want =
                                            display_enhance_packed_pixel(
                                                format, px, ref);
                                        ++compared;
                                        if (got != want) {
                                            if (swept_mismatches == 0)
                                                std::printf(
                                                    "sweep mismatch "
                                                    "ten=%d "
                                                    "px=%08x "
                                                    "got=%08x "
                                                    "want=%08x "
                                                    "veil=%u vib=%u "
                                                    "clar=%u "
                                                    "black=%u "
                                                    "temp=%d\n",
                                                    ten, px, got,
                                                    want,
                                                    p.veil_reduction,
                                                    p.vibrance,
                                                    p.clarity,
                                                    p.deep_blacks,
                                                    p.color_temperature);
                                            ++swept_mismatches;
                                        }
                                    }
                            // Deterministic pseudo-random
                            // pixels (LCG) per param combo.
                            std::uint32_t rng =
                                0x12345678u ^ (ten ? 0x9e3779b9u : 0u) ^
                                (vi * 131u + bi * 17u + ci * 7u +
                                 di * 3u + ti);
                            for (int k = 0; k < 64; ++k) {
                                rng = rng * 1664525u + 1013904223u;
                                const std::uint32_t px = rng;
                                const std::uint32_t got =
                                    simulate_enhance_pixel(px, p);
                                const std::uint32_t want =
                                    display_enhance_packed_pixel(
                                        format, px, ref);
                                ++compared;
                                if (got != want) ++swept_mismatches;
                            }
                        }
    }
    std::printf("gpu_enhance differential sweep compared=%llu "
                "mismatches=%llu\n",
                (unsigned long long)compared,
                (unsigned long long)swept_mismatches);
    assert(swept_mismatches == 0);
    assert(compared > 100000);

    // ---- 8. Self-test evidence -> display path ----
    // Display staging refuses before the evidence report,
    // naming the exact blocker, and leaves *out untouched.
    {
        PneNrGpuEnhanceDisplay disp{};
        std::memset(&disp, 0xA5, sizeof(disp));
        PneNrGpuEnhanceDisplay before = disp;
        const char* blocker = nullptr;
        assert(pne_nr_runtime_gpu_enhance_display_prepare(
                   kArena + kEnhanceSelfTestTableOffset,
                   0x200000000ull, (std::int32_t)0x88000000u, 0,
                   3840, 2160, 3840, &disp, &blocker) == 0);
        assert(blocker != nullptr &&
               std::strcmp(blocker,
                   "display_descriptor_unqualified") == 0);
        assert(std::memcmp(&disp, &before, sizeof(disp)) == 0);
    }
    // A non-exact report (one mismatch) clears nothing.
    assert(pne_nr_runtime_gpu_enhance_selftest_report(
               0, 0, 1, kEnhanceSelfTestPixels, 1,
               kArena + kEnhanceSelfTestTableOffset, 1) ==
           0x70u);
    // Exact pass from the hook: descriptor + hook-submit
    // clear, only the shader registry bit remains in the
    // raw verdict and the plan reaches ready=1.
    assert(pne_nr_runtime_gpu_enhance_selftest_report(
               0, 0, 1, kEnhanceSelfTestPixels, 0,
               kArena + kEnhanceSelfTestTableOffset, 1) ==
           (std::uint32_t)PNE_NR_GPU_BLOCK_SHADER_ABSENT);
    assert(pne_nr_runtime_gpu_enhance_plan(
               (std::int32_t)0x88000000u, 0, 3840, 2160, 3840,
               &plan) == 1);
    assert(plan.ready == 1 && plan.blockers == 0);
    // Stage the display dispatch: same raw V# over the full
    // raw surface, menu/preset params in user-data, groups
    // covering every raw pixel.
    PneNrGpuEnhanceDisplay disp{};
    const char* disp_blocker = nullptr;
    assert(pne_nr_runtime_gpu_enhance_display_prepare(
               kArena + kEnhanceSelfTestTableOffset,
               0x200000000ull, (std::int32_t)0x88000000u, 0,
               3840, 2160, 3840, &disp, &disp_blocker) == 1);
    assert(disp.pixel_count == 3840u * 2176u);
    assert(disp.surface_bytes == disp.pixel_count * 4ull);
    assert(disp.groups_x == 480 && disp.groups_y == 272);
    assert(disp.ten_bit == 1);
    assert(disp.descriptor[2] == disp.surface_bytes);
    assert(disp.user_data_dcb[4] == disp.pixel_count);
    assert(disp.user_data_dcb[5] == plan.veil_reduction);
    // Simulate the staged dispatch over a raw surface and
    // compare every pixel with the CPU reference: the
    // display path executes the menu enhance bit-exact,
    // padding tail included.
    {
        EnhanceSimParams dp{};
        assert(decode_enhance_dispatch(disp.user_data_dcb,
                                       disp.descriptor,
                                       &dp) ==
               EnhanceSimError::none);
        assert(dp.surface_addr == 0x200000000ull);
        assert(dp.pixel_count == disp.pixel_count);
        static std::uint32_t raw[3840 * 2176];
        for (std::uint32_t i = 0; i < disp.pixel_count; ++i)
            raw[i] = enhance_selftest_pattern_pixel(i);
        assert(simulate_enhance_dispatch(
                   dp, disp.groups_x, disp.groups_y, 8, 8,
                   raw) == EnhanceSimError::none);
        const DisplayEnhanceParams ref{
            static_cast<std::uint8_t>(plan.veil_reduction),
            static_cast<std::uint8_t>(plan.vibrance),
            static_cast<std::uint8_t>(plan.clarity),
            static_cast<std::uint8_t>(plan.deep_blacks),
            static_cast<std::int8_t>(
                plan.color_temperature),
            static_cast<std::uint8_t>(plan.multiplier)};
        std::uint32_t mismatches = 0;
        for (std::uint32_t i = 0; i < disp.pixel_count; ++i) {
            const std::uint32_t want =
                display_enhance_packed_pixel(
                    (std::int32_t)0x88000000u,
                    enhance_selftest_pattern_pixel(i), ref);
            if (raw[i] != want) ++mismatches;
        }
        std::printf("gpu_display_enhance host pixels=%u "
                    "mismatches=%u\n",
                    disp.pixel_count, mismatches);
        assert(mismatches == 0);
    }
    // Bad display address fails closed, named.
    {
        PneNrGpuEnhanceDisplay bad{};
        const char* blocker = nullptr;
        assert(pne_nr_runtime_gpu_enhance_display_prepare(
                   kArena + kEnhanceSelfTestTableOffset, 0,
                   (std::int32_t)0x88000000u, 0, 3840, 2160,
                   3840, &bad, &blocker) == 0);
        assert(std::strcmp(
                   blocker,
                   "gpu_display_descriptor_build_failed") == 0);
    }

    std::printf("gpu_enhance_selftest ok\n");
    return 0;
}
