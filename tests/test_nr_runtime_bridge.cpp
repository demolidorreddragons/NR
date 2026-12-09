// Host test for the PRX bridge seam: default state must be
// observe-only, and neural planning requires every gate plus
// toggle ON plus a >1x multiplier plus calibration.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "display_overlay.h"
#include "nr_runtime_bridge.h"

namespace {
constexpr std::uint64_t kTitle = 0x600dULL;
constexpr std::uint64_t kFreq = 1000000;

int flip(std::uint64_t counter) {
  return pne_nr_runtime_on_flip(counter, kFreq, 0, 1, 1, kTitle);
}

void all_gates() {
  pne_nr_runtime_set_preflight(1, 1, 1, 1, 1, 19, 1, 1);
}
}  // namespace
// Fake monotonic clocks (extern "C" to match the bridge seam):
// fast = 1us per call, slow = 100us per call (pass hits cap).
extern "C" std::uint64_t fake_now_fast() {
  static std::uint64_t t = 0;
  return t += 1;
}
extern "C" std::uint64_t fake_now_slow() {
  static std::uint64_t t = 0;
  return t += 100;
}
namespace {
}  // namespace

int main() {
  pne_nr_runtime_reset();
  // Empty evidence: blockers present, plain flip, toggle blocked.
  assert(pne_nr_runtime_blockers() != 0);
  assert(flip(kFreq) == 0);
  std::uint32_t flags = pne_nr_runtime_combo_sample(1, 1000000);
  assert((flags & 1u) == 0);   // not enabled
  assert((flags & 8u) != 0);   // plain flip
  pne_nr_runtime_combo_sample(0, 1200000);

  // Multiplier validation + per-title save. No saved profile
  // resolves to the universal default multiplier.
  assert(pne_nr_runtime_multiplier(kTitle) == 4);
  assert(pne_nr_runtime_set_multiplier(kTitle, 0) == 0);
  assert(pne_nr_runtime_set_multiplier(kTitle, 11) == 0);
  assert(pne_nr_runtime_set_multiplier(kTitle, 4) == 1);
  assert(pne_nr_runtime_multiplier(kTitle) == 4);
  assert(pne_nr_runtime_multiplier(0xbeefULL) == 4);

  // FPS bubble: universal default has the counter on; the
  // saved profile above (multiplier-only update) preserves it.
  PneNrFpsOverlay overlay = pne_nr_runtime_fps_overlay(kTitle, 16667);
  assert(overlay.visible == 1);
  assert(pne_nr_runtime_set_fps_counter(kTitle, 1) == 1);
  overlay = pne_nr_runtime_fps_overlay(kTitle, 16667);
  assert(overlay.visible == 1);
  assert(overlay.margin_permille == 16);
  assert(overlay.diameter_permille == 72);
  assert(overlay.fps_x10 > 0);

  // All gates green but toggle OFF and uncalibrated: still plain.
  all_gates();
  assert(pne_nr_runtime_blockers() == 0);
  assert(flip(2 * kFreq) == 0);
  flags = pne_nr_runtime_combo_sample(1, 2000000);
  assert((flags & 1u) != 0);   // enabled
  assert((flags & 2u) != 0);   // changed
  pne_nr_runtime_combo_sample(0, 2200000);
  assert(flip(3 * kFreq) == 0);  // uncalibrated cost = plain

  // Calibrated: neural planning allowed.
  pne_nr_runtime_set_calibration(10, 100000);
  assert(flip(4 * kFreq) == 1);

  // Losing a gate forces OFF + plain flip at once.
  pne_nr_runtime_set_preflight(1, 1, 1, 1, 0, 19, 1, 1);
  assert(pne_nr_runtime_blockers() != 0);
  assert(flip(5 * kFreq) == 0);
  all_gates();
  assert(flip(6 * kFreq) == 0);  // toggle did not latch back ON

  // Invalid flip metadata fails closed.
  assert(pne_nr_runtime_on_flip(0, kFreq, 0, 1, 1, kTitle) == 0);
  assert(pne_nr_runtime_on_flip(kFreq, 0, 0, 1, 1, kTitle) == 0);

  // Observe-only preparation: 19 embedded .sb parsed, scratch
  // clear, arena planned, but submit gate stays blocked until
  // device evidence (arena/fence/hook proofs) exists.
  pne_nr_runtime_reset();
  assert(pne_nr_runtime_may_submit() == 0);
  assert(pne_nr_runtime_prepare() == 19);
  assert(pne_nr_runtime_prepare() == 19);  // idempotent
  assert(pne_nr_runtime_scratch_clear() == 1);
  assert(pne_nr_runtime_arena_bytes() >= 2ull * 1024 * 1024);
  assert(pne_nr_runtime_may_submit() == 0);
  assert(pne_nr_runtime_submit_blockers() != 0);
  assert(pne_nr_runtime_set_arena_base(0) == 0);
  assert(pne_nr_runtime_set_arena_base(0x100000001ull) == 0);
  assert(pne_nr_runtime_set_arena_base(0x200000000ull) == 1);
  assert(pne_nr_runtime_may_submit() == 0);  // proofs missing
  pne_nr_runtime_set_submit_evidence(1, 1, 1, 1);
  assert(pne_nr_runtime_may_submit() == 0);  // preflight empty
  all_gates();
  assert(pne_nr_runtime_may_submit() == 1);
  assert(pne_nr_runtime_submit_blockers() == 0);
  assert(pne_nr_runtime_submit_guard_acquire() == 1);
  assert(pne_nr_runtime_may_submit() == 0);  // single-flight
  assert(pne_nr_runtime_submit_guard_acquire() == 0);
  pne_nr_runtime_submit_guard_release();
  assert(pne_nr_runtime_may_submit() == 1);

  // Pacing: recorded observe-only from flip metadata.
  pne_nr_runtime_reset();
  assert(pne_nr_runtime_pacing().valid == 0);
  for (int i = 0; i < 130; ++i)
    pne_nr_runtime_on_flip(1000000ull + (std::uint64_t)i * 16667,
                           kFreq, (std::uint32_t)(i % 2), 1, 0,
                           kTitle);
  const PneNrPacing pacing = pne_nr_runtime_pacing();
  assert(pacing.valid == 1);
  assert(pacing.frame_time_p50_us == 16667);
  assert(pacing.distinct_buffers == 2);
  assert(pacing.repeated_buffer_seen == 0);

  // Calibration: unqualified samples keep plain flip; qualified
  // samples set cost + budget.
  assert(pne_nr_runtime_apply_calibration(16667, 2000) == 0);
  for (int i = 0; i < 8; ++i)
    pne_nr_runtime_add_calibration_sample(100, 1000);
  assert(pne_nr_runtime_apply_calibration(16667, 2000) == 1);

  // Menu + overlay raster through the bridge; blit plan
  // accepts linear frames and rejects tiled ones.
  std::vector<std::uint8_t> px(640 * 360 * 4, 0);
  assert(pne_nr_runtime_menu_open(kTitle) == 1);
  assert((pne_nr_runtime_menu_action(2) & 1u) != 0);  // down
  assert(pne_nr_runtime_rasterize_overlay(kTitle, 16667,
                                          px.data(), 640, 360,
                                          640 * 4) > 0);
  assert((pne_nr_runtime_menu_action(6) & 1u) == 0);  // back
  std::uint32_t packets = 0, dwords = 0;
  assert(pne_nr_runtime_blit_plan(64, 64, 256, 1920 * 4, 1,
                                  &packets, &dwords) == 1);
  assert(packets == 64 && dwords == 64 * 7);
  assert(pne_nr_runtime_blit_plan(64, 64, 256, 1920 * 4, 0,
                                  &packets, &dwords) == 0);

  // Image alteration behind Up+X: linear fake display buffer,
  // muted color everywhere; enhance must change pixels far
  // from the bubble and report stats; budget adapts down on
  // measured pass time under a hard microsecond cap.
  pne_nr_runtime_reset();
  pne_nr_runtime_combo_sample(1, 1000000);  // overlay on
  pne_nr_runtime_combo_sample(0, 1200000);
  assert(pne_nr_runtime_overlay_on() == 1);
  static std::uint8_t frame[1920 * 1080 * 4];
  for (std::uint32_t i = 0; i < 1920u * 1080u; ++i) {
    const std::uint32_t v = 0xff6a5a4au;  // A8R8G8B8 muted
    std::memcpy(frame + i * 4, &v, 4);
  }
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 16667,
      fake_now_fast) > 0);
  std::uint32_t center; std::memcpy(&center,
      frame + 960 * 4, 4);
  assert(center != 0xff6a5a4au);  // image really altered
  PneNrEnhanceStats stats = pne_nr_runtime_enhance_stats();
  assert(stats.frames == 1 && stats.last_pixels == 16384 &&
         stats.cap_us == 1500 && stats.last_pass_us < stats.cap_us);
  // Fast measured pass grows the budget at most 2x.
  assert(stats.budget_pixels <= 16384u * 2);
  // Slow measured pass (not frame time): hard cap stops it
  // early and the next budget shrinks from measured cost.
  const std::uint32_t budget_before = stats.budget_pixels;
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 16667,
      fake_now_slow) > 0);
  stats = pne_nr_runtime_enhance_stats();
  assert(stats.last_pass_us >= stats.cap_us);
  assert(stats.last_pixels < budget_before);
  assert(stats.budget_pixels < budget_before);
  // Overlay off: nothing altered.
  pne_nr_runtime_combo_sample(1, 2000000);
  pne_nr_runtime_combo_sample(0, 2200000);
  assert(pne_nr_runtime_overlay_on() == 0);
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 16667,
      fake_now_fast) == 0);

  // Rotating coverage: the enhance slice must advance
  // instead of re-enhancing the fixed start=0 band every
  // flip (device artifact, ~3-4k px/flip at the cap).
  pne_nr_runtime_reset();
  pne_nr_runtime_combo_sample(1, 1000000);
  pne_nr_runtime_combo_sample(0, 1200000);
  for (std::uint32_t i = 0; i < 1920u * 1080u; ++i) {
    const std::uint32_t v = 0xff6a5a4au;
    std::memcpy(frame + i * 4, &v, 4);
  }
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 16667,
      fake_now_fast) > 0);
  stats = pne_nr_runtime_enhance_stats();
  assert(stats.cursor == stats.last_pixels && stats.cursor > 0);
  const std::uint64_t cursor_after_first = stats.cursor;
  for (std::uint32_t i = 0; i < 1920u * 1080u; ++i) {
    const std::uint32_t v = 0xff6a5a4au;
    std::memcpy(frame + i * 4, &v, 4);
  }
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 16667,
      fake_now_fast) > 0);
  stats = pne_nr_runtime_enhance_stats();
  assert(stats.cursor == cursor_after_first + stats.last_pixels);
  std::uint32_t px_first, px_rotated;
  std::memcpy(&px_first, frame, 4);
  std::memcpy(&px_rotated, frame + (cursor_after_first + 100) * 4, 4);
  // Bubble may overwrite the top-left, so probe just past it:
  // the rotated slice changed, the pre-cursor slice did not
  // (except bubble rows, avoided by the offset below).
  std::uint32_t px_before;
  std::memcpy(&px_before, frame + 8000 * 4, 4);
  assert(px_rotated != 0xff6a5a4au);
  assert(px_before == 0xff6a5a4au);
  (void)px_first;

  // Tiled 4K (device geometry): layout-ambiguous uniform
  // frame must still get the pointwise enhance (invariant to
  // tiling), with diag naming the bubble blocker; a detailed
  // Neo frame (realistic ~1.05x score separation, far under
  // the old unreachable 2x margin) must draw after 3 flips.
  pne_nr_runtime_reset();
  pne_nr_runtime_combo_sample(1, 1000000);
  pne_nr_runtime_combo_sample(0, 1200000);
  static std::uint8_t tiled[3840ull * 2176 * 4];
  const std::uint32_t muted10 = pne::gcn8::display_pack_pixel(
      (std::int32_t)0x88000000u, 0xff6a5a4au);
  for (std::uint64_t i = 0; i < 3840ull * 2176; ++i)
    std::memcpy(tiled + i * 4, &muted10, 4);
  assert(pne_nr_runtime_draw_bubble(tiled, sizeof(tiled),
      (std::int32_t)0x88000000u, 0, 3840, 2160, 3840, 16667,
      fake_now_fast) == 0);
  PneNrOverlayDiag diag = pne_nr_runtime_overlay_diag();
  assert(diag.reason == 4 && diag.enhance_last_pixels == 16384);
  std::uint32_t px0; std::memcpy(&px0, tiled, 4);
  assert(px0 != muted10);  // image altered despite no bubble
  // Detailed Neo frame: smooth gradient + deterministic noise.
  const pne::gcn8::DisplaySurface surf{
      (std::int32_t)0x88000000u, 0, 3840, 2160, 3840};
  std::uint32_t rng = 12345;
  for (std::uint32_t y = 0; y < 2160; ++y)
    for (std::uint32_t x = 0; x < 3840; ++x) {
      rng = rng * 1664525u + 1013904223u;
      const std::uint32_t n = (rng >> 24) % 21;
      const std::uint32_t rgba =
          (60 + x * 120 / 3840 + n) |
          (60 + y * 100 / 2160 + n) << 8 |
          (90 + n) << 16 | 255u << 24;
      const std::uint32_t packed = pne::gcn8::display_pack_pixel(
          surf.pixel_format, rgba);
      std::memcpy(tiled + pne::gcn8::display_pixel_offset(
          surf, pne::gcn8::DisplayGpuMode::neo, x, y), &packed, 4);
    }
  // Ambiguous frame pauses (not resets) the streak: device
  // evidence had winner=1 streak=1 forever under motion.
  static std::uint8_t saved[3840ull * 2176 * 4];
  std::memcpy(saved, tiled, sizeof(tiled));
  assert(pne_nr_runtime_draw_bubble(tiled, sizeof(tiled),
      (std::int32_t)0x88000000u, 0, 3840, 2160, 3840, 16667,
      fake_now_fast) == 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.reason == 5 && diag.layout_streak == 1);
  for (std::uint64_t i = 0; i < 3840ull * 2176; ++i)
    std::memcpy(tiled + i * 4, &muted10, 4);
  assert(pne_nr_runtime_draw_bubble(tiled, sizeof(tiled),
      (std::int32_t)0x88000000u, 0, 3840, 2160, 3840, 16667,
      fake_now_fast) == 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.reason == 4 && diag.layout_streak == 1 &&
         diag.layout_winner == 1);
  std::memcpy(tiled, saved, sizeof(tiled));
  std::uint32_t drawn = 0;
  for (int i = 0; i < 2; ++i)
    drawn = pne_nr_runtime_draw_bubble(tiled, sizeof(tiled),
        (std::int32_t)0x88000000u, 0, 3840, 2160, 3840, 16667,
        fake_now_fast);
  diag = pne_nr_runtime_overlay_diag();
  assert(drawn > 0 && diag.reason == 0 && diag.layout_winner == 1);
  assert(diag.drawn_frames == 1 && diag.layout_locked == 1);
  // Locked: scoring stops, so even a now-uniform (ambiguous)
  // frame still draws through the locked Neo layout and the
  // recorded scores do not change.
  const std::uint64_t sb = diag.score_base, sn = diag.score_neo;
  for (std::uint64_t i = 0; i < 3840ull * 2176; ++i)
    std::memcpy(tiled + i * 4, &muted10, 4);
  assert(pne_nr_runtime_draw_bubble(tiled, sizeof(tiled),
      (std::int32_t)0x88000000u, 0, 3840, 2160, 3840, 16667,
      fake_now_fast) > 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.layout_locked == 1 && diag.score_base == sb &&
         diag.score_neo == sn && diag.drawn_frames == 2);

  // GPU probe: one-shot, permanent dispatch blockers stay.
  assert(pne_nr_runtime_gpu_probe_blockers() != 0);
  assert(pne_nr_runtime_gpu_probe_begin() == 1);
  assert(pne_nr_runtime_gpu_probe_begin() == 0);
  std::uint32_t probe_dcb[6] = {};
  assert(pne_nr_runtime_gpu_probe_build_dcb(0x200000ull,
                                            probe_dcb) == 1);
  assert(probe_dcb[0] != 0 && probe_dcb[4] != 0);
  assert(pne_nr_runtime_gpu_probe_build_dcb(0, probe_dcb) == 0);
  PneNrGpuProbeResult probe{};
  probe.resolved_mask = 7;
  probe.submits_allowed = 1;
  probe.alloc_result = probe.map_result = 0;
  probe.cpu_rw_ok = 1;
  probe.submit_result = probe.submit_done_result = 0;
  probe.label_seen = 1;
  probe.arena_base = 0x200000000ull;
  const std::uint32_t probe_blockers =
      pne_nr_runtime_gpu_probe_report(&probe);
  // Shader/descriptor/hook blockers (bits 4-6) remain.
  assert(probe_blockers == 0x70u);
  assert(pne_nr_runtime_gpu_probe_blockers() == 0x70u);
  assert(pne_nr_runtime_gpu_probe_report(nullptr) == 0x70u);

  // Saved menu config: valid store applies, corrupt keeps it.
  const char saved_cfg[] = "PNE_RENDER_CONFIG_V1\n1 7\n";
  assert(pne_nr_runtime_load_config_text(saved_cfg,
      sizeof(saved_cfg) - 1) == 1);
  assert(pne_nr_runtime_config_entries() == 1);
  assert(pne_nr_runtime_multiplier(1) == 7);
  const char corrupt[] = "not a config\n";
  assert(pne_nr_runtime_load_config_text(corrupt,
      sizeof(corrupt) - 1) == 0);
  assert(pne_nr_runtime_multiplier(1) == 7);
  assert(pne_nr_runtime_load_config_text(nullptr, 0) == 0);

  // GPU enhance plan: probe proven above, but shader absent
  // + descriptor + hook blockers keep dispatch gated.
  PneNrGpuEnhancePlan plan{};
  assert(pne_nr_runtime_gpu_enhance_plan(
      (std::int32_t)0x88000000u, 0, 3840, 2160, 3840,
      &plan) == 0);
  assert(plan.ready == 0);
  assert((plan.blockers & PNE_NR_GPU_BLOCK_SHADER_ABSENT) != 0);
  assert((plan.blockers & PNE_NR_GPU_BLOCK_DESCRIPTOR) != 0);
  assert((plan.blockers & PNE_NR_GPU_BLOCK_HOOK_SUBMIT) != 0);
  assert(plan.groups_x == 480 && plan.groups_y == 270);
  assert(plan.pixel_count == 3840ull * 2160);
  assert(plan.ten_bit == 1 && plan.veil_reduction == 25);

  std::printf("nr_runtime_bridge ok\n");
  return 0;
}
