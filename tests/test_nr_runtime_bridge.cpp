// Host test for the PRX bridge seam: default state must be
// observe-only, and neural planning requires every gate plus
// toggle ON plus a >1x multiplier plus calibration.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <thread>
#include <vector>

#include "display_overlay.h"
#include "fg_synthesis_gate.h"
#include "nr_runtime_bridge.h"

namespace {
constexpr std::uint64_t kTitle = 0x600dULL;
constexpr std::uint64_t kFreq = 1000000;

int flip(std::uint64_t counter) {
  return pne_nr_runtime_on_flip(counter, kFreq, 0, 1, 1, kTitle);
}

void all_gates() {
  pne_nr_runtime_set_preflight(1, 1, 1, 1, 1, 20, 1, 1);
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
// Settable fake clock for the event-to-draw delay test.
static std::uint64_t g_fake_set_t = 0;
extern "C" std::uint64_t fake_now_set() { return g_fake_set_t; }
// Stepping clock: +7us per call, so one draw attempt (t0 +
// finish stamp, no other clock reads on the disabled-enhance
// paths) measures exactly 7us on every return path.
static std::uint64_t g_fake_step_t = 1000000;
extern "C" std::uint64_t fake_now_step() {
  return g_fake_step_t += 7;
}
namespace {
}  // namespace

// Host proof tests call state-changing functions inside
// assert() (combo samples, draws, probe reports); under
// NDEBUG those calls compile out and the test passes
// vacuously -- found 2026-12-11 in the GPU self-test,
// which printed `mismatches=4096` in Release yet "ok".
// Refuse that build instead of pretending to prove
// anything. CI builds with no build type, so asserts
// stay live there.
#ifdef NDEBUG
#error "Build host proof tests with asserts enabled (no NDEBUG)"
#endif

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

  // Every caller-asserted gate green, but the bridge derives
  // shader semantics from the registry: block_upsample is
  // incomplete, so exactly that blocker remains and neural
  // planning stays off (overlay flag is independent).
  all_gates();
  assert(pne_nr_runtime_blockers() == (1u << 8));
  assert(flip(2 * kFreq) == 0);
  flags = pne_nr_runtime_combo_sample(1, 2000000);
  assert((flags & 1u) == 0);   // neural not enabled
  assert((flags & 16u) == 0);  // overlay toggled back off
  pne_nr_runtime_combo_sample(0, 2200000);
  assert(flip(3 * kFreq) == 0);

  // Calibrated: still plain while semantics incomplete.
  pne_nr_runtime_set_calibration(10, 100000);
  assert(flip(4 * kFreq) == 0);

  // Losing a gate forces OFF + plain flip at once.
  pne_nr_runtime_set_preflight(1, 1, 1, 1, 0, 20, 1, 1);
  assert(pne_nr_runtime_blockers() != 0);
  assert(flip(5 * kFreq) == 0);
  all_gates();
  assert(flip(6 * kFreq) == 0);  // toggle did not latch back ON

  // Invalid flip metadata fails closed.
  assert(pne_nr_runtime_on_flip(0, kFreq, 0, 1, 1, kTitle) == 0);
  assert(pne_nr_runtime_on_flip(kFreq, 0, 0, 1, 1, kTitle) == 0);

  // Observe-only preparation: 20 embedded .sb parsed, scratch
  // clear, arena planned, but submit gate stays blocked until
  // device evidence (arena/fence/hook proofs) exists.
  pne_nr_runtime_reset();
  assert(pne_nr_runtime_may_submit() == 0);
  assert(pne_nr_runtime_prepare() == 20);
  assert(pne_nr_runtime_prepare() == 20);  // idempotent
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
  // Semantics gate (block_upsample) keeps preflight red, so
  // submit stays blocked despite every device proof asserted.
  assert(pne_nr_runtime_may_submit() == 0);
  assert(pne_nr_runtime_submit_blockers() != 0);
  assert(pne_nr_runtime_submit_guard_acquire() == 1);
  assert(pne_nr_runtime_submit_guard_acquire() == 0);
  pne_nr_runtime_submit_guard_release();
  assert(pne_nr_runtime_may_submit() == 0);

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

  // CPU display write disabled until displayed-buffer
  // identity is proven (device 2026-12-09: bubble invisible,
  // image flickering/dark on 1ed5e57 and c8e477d). Draw is
  // a no-op: zero written, reason 8, every pixel untouched,
  // enhance stats stay zero.
  // Gate shared with main.c: hook passthrough / no flip
  // thread while this is 0.
  assert(pne_nr_runtime_display_write_enabled() == 0);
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
      0, fake_now_fast) == 0);
  assert(pne_nr_runtime_overlay_diag().reason == 8);
  for (std::uint32_t i = 0; i < 1920u * 1080u; ++i) {
    std::uint32_t v; std::memcpy(&v, frame + i * 4, 4);
    assert(v == 0xff6a5a4au);  // no pixel altered, incl. bubble area
  }
  PneNrEnhanceStats stats = pne_nr_runtime_enhance_stats();
  assert(stats.frames == 0 && stats.last_pixels == 0 &&
         stats.total_pixels == 0 && stats.cursor == 0);
  // Repeated flips: still no slice, cursor never advances.
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 16667,
      0, fake_now_slow) == 0);
  stats = pne_nr_runtime_enhance_stats();
  assert(stats.last_pixels == 0 && stats.cursor == 0);
  // Overlay off: nothing drawn.
  pne_nr_runtime_combo_sample(1, 2000000);
  pne_nr_runtime_combo_sample(0, 2200000);
  assert(pne_nr_runtime_overlay_on() == 0);
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 16667,
      0, fake_now_fast) == 0);

  // Tiled 4K (device geometry): gated draw alters no pixel
  // and diag names the identity blocker, enhance_px=0.
  pne_nr_runtime_reset();
  pne_nr_runtime_combo_sample(1, 1000000);
  pne_nr_runtime_combo_sample(0, 1200000);
  static std::uint8_t tiled[3840ull * 2176 * 4];
  const std::uint32_t muted10 = pne::gcn8::display_pack_pixel(
      (std::int32_t)0x88000000u, 0xff6a5a4au);
  for (std::uint64_t i = 0; i < 3840ull * 2176; ++i)
    std::memcpy(tiled + i * 4, &muted10, 4);
  for (int i = 0; i < 3; ++i)
    assert(pne_nr_runtime_draw_bubble(tiled, sizeof(tiled),
        (std::int32_t)0x88000000u, 0, 3840, 2160, 3840, 16667,
        0, fake_now_fast) == 0);
  PneNrOverlayDiag diag = pne_nr_runtime_overlay_diag();
  assert(diag.reason == 8 && diag.enhance_last_pixels == 0);
  assert(diag.written_last == 0 && diag.drawn_frames == 0);
  for (std::uint64_t i = 0; i < 3840ull * 2176; ++i) {
    std::uint32_t v; std::memcpy(&v, tiled + i * 4, 4);
    assert(v == muted10);  // image untouched while gated
  }

  // Runtime authorization (main.c sets it only after the
  // bubble gate is ready) enables the existing draw path;
  // reset/force-off clear it again.
  pne_nr_runtime_set_bubble_write_authorized(1);
  assert(pne_nr_runtime_display_write_enabled() == 1);
  uint32_t authorized_written = 0;
  for (int i = 0; i < 4 && authorized_written == 0; ++i)
    authorized_written = pne_nr_runtime_draw_bubble(
        frame, sizeof(frame), (std::int32_t)0x80000000u, 1,
        1920, 1080, 1920, 16667, 0, fake_now_fast);
  assert(authorized_written > 0);
  // Up+X opened the in-game menu (Deniz spec 2026-12-13):
  // the authorized draw above was the left panel, not the
  // bubble. Closing it (back) returns to the bubble.
  assert(pne_nr_runtime_menu_is_open() == 1);
  assert(pne_nr_runtime_overlay_diag().menu_open == 1);
  // 0.26: first session uncalibrated = bubble only (menu
  // CPU draw refused whole-panel); bubble redraw is only
  // on change per buffer. Same buffer + same shown state:
  // bubble skips, written still reports pixels present.
  // After displayed (title re-renders), bubble redraws.
  {
    const PneNrOverlayDiag d0 = pne_nr_runtime_overlay_diag();
    assert(d0.menu_redraws == 0 && d0.bubble_redraws == 1);
    assert(std::strcmp(d0.menu_blocker,
                       "menu_uncalibrated_first_session") == 0);
    assert(d0.bubble_diameter_px == 77);  // bubble with menu
    assert(pne_nr_runtime_draw_bubble(
               frame, sizeof(frame), (std::int32_t)0x80000000u, 1,
               1920, 1080, 1920, 16667, 0, fake_now_fast) ==
           authorized_written);
    const PneNrOverlayDiag d1 = pne_nr_runtime_overlay_diag();
    assert(d1.menu_redraws == 0 && d1.bubble_redraws == 1);
    assert(d1.redraw_skips == d0.redraw_skips + 1);
    pne_nr_runtime_overlay_buffer_displayed(frame);
    assert(pne_nr_runtime_draw_bubble(
               frame, sizeof(frame), (std::int32_t)0x80000000u, 1,
               1920, 1080, 1920, 16667, 0, fake_now_fast) ==
           authorized_written);
    const PneNrOverlayDiag d2 = pne_nr_runtime_overlay_diag();
    assert(d2.menu_redraws == 0 && d2.bubble_redraws == 2);
  }
  assert((pne_nr_runtime_menu_action(6) & 1u) == 0);
  assert(pne_nr_runtime_menu_is_open() == 0);
  {
    char cfg[4096];
    const std::uint32_t cfg_n =
        pne_nr_runtime_serialize_config(cfg, sizeof(cfg));
    assert(cfg_n > 0 && cfg_n <= sizeof(cfg));
    assert(std::strncmp(cfg, "PNE_RENDER_CONFIG_V10\n",
                        21) == 0);
  }
  assert(pne_nr_runtime_draw_bubble(
             frame, sizeof(frame), (std::int32_t)0x80000000u, 1,
             1920, 1080, 1920, 16667, 0, fake_now_fast) > 0);
  // Bubble geometry proof: the diag (and therefore the
  // bubble_drawn klog line) reports the diameter that
  // actually drew -- default size 72 permille, d=77 at
  // 1080p (d=155 at 2160p), never the illegible smallest
  // size (36 permille) from build 77532b8.
  assert(pne_nr_runtime_overlay_diag().bubble_diameter_px ==
         77);
  assert(pne_nr_runtime_overlay_diag()
             .bubble_frame_height_px == 1080);
  // Deformed-bubble fix: the authorized draw uses the
  // precomputed-offset blit (no per-pixel offset math in
  // the flip thread), proven by the diag flag.
  assert(pne_nr_runtime_overlay_diag().blit_cached == 1);
  // A second draw on the same surface reuses the cache.
  assert(pne_nr_runtime_draw_bubble(
             frame, sizeof(frame), (std::int32_t)0x80000000u, 1,
             1920, 1080, 1920, 16667, 0, fake_now_fast) > 0);
  assert(pne_nr_runtime_overlay_diag().blit_cached == 1);
  // Raster cache keyed on SHOWN values: tenths-only FPS
  // changes must NOT re-rasterize. The frame times below
  // move the EMA tenths (fps_x10 500 -> 503) while the
  // shown FPS stays 50; a shown-digit change re-rasterizes
  // exactly once. (With the old raw-tenths key the second
  // draw re-rasterized: raster_runs would be 2, not 1.)
  pne_nr_runtime_reset();
  pne_nr_runtime_combo_sample(1, 1000000);
  pne_nr_runtime_combo_sample(0, 1200000);
  pne_nr_runtime_set_bubble_write_authorized(1);
  // Close the menu Up+X opened: this section proves the
  // bubble raster cache.
  assert((pne_nr_runtime_menu_action(6) & 1u) == 0);
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 20000,
      0, fake_now_fast) > 0);
  assert(pne_nr_runtime_overlay_diag().raster_runs == 1);
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 19000,
      0, fake_now_fast) > 0);
  assert(pne_nr_runtime_overlay_diag().raster_runs == 1);
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 10000,
      0, fake_now_fast) > 0);
  assert(pne_nr_runtime_overlay_diag().raster_runs == 2);
  // Reset clears the bubble caches, not just the diag
  // counters. Settle the EMA at 10000 us first (shown 100):
  // the raster cache then holds the 100 key, and the first
  // post-reset draw at the same frame time shows the same
  // 100 (a fresh EMA starts at the sample itself) -- so a
  // surviving cache would serve it with raster_runs staying
  // 0, while a cleared cache re-rasterizes exactly once.
  for (int i = 0; i < 40; ++i)
    assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
        (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 10000,
        0, fake_now_fast) > 0);
  const std::uint64_t settled =
      pne_nr_runtime_overlay_diag().raster_runs;
  assert(settled > 2);
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 10000,
      0, fake_now_fast) > 0);
  assert(pne_nr_runtime_overlay_diag().raster_runs == settled);
  pne_nr_runtime_reset();
  pne_nr_runtime_combo_sample(1, 1000000);
  pne_nr_runtime_combo_sample(0, 1200000);
  pne_nr_runtime_set_bubble_write_authorized(1);
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 10000,
      0, fake_now_fast) > 0);
  assert(pne_nr_runtime_overlay_diag().raster_runs == 2 /* menu + bubble */);
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 10000,
      0, fake_now_fast) > 0);
  assert(pne_nr_runtime_overlay_diag().raster_runs == 2 /* menu + bubble */);
  pne_nr_runtime_reset();
  assert(pne_nr_runtime_display_write_enabled() == 0);

  // Layout-score throttle + event-to-draw delay (bubble
  // scanout race): scoring ran on EVERY unlocked flip
  // (~6ms/host per flip, several times that on the PS4 CPU)
  // and never locked on tying content, while draw_us
  // excluded the scoring cost entirely, so the klog could
  // not tell a fast blit from a late one. Smooth 4K tiled
  // frame (Neo-written gradient, like a real game frame):
  // exactly 3 scoring runs lock the layout. The combo also
  // opened the menu, so scoring runs unthrottled while it is
  // open (kMenuLayoutFastScores): scores on attempts 1, 2, 3
  // and the menu draws on the 3rd attempt -- the old 1/16/31
  // throttle made the menu take ~0.5-1 s to appear on device
  // (2026-12-13). Then the cached blit draws every flip.
  pne_nr_runtime_reset();
  pne_nr_runtime_combo_sample(1, 1000000);
  pne_nr_runtime_combo_sample(0, 1200000);
  pne_nr_runtime_set_bubble_write_authorized(1);
  const pne::gcn8::DisplaySurface surf4k{
      (std::int32_t)0x88000000u, 0, 3840, 2160, 3840};
  static std::uint8_t smooth[3840ull * 2176 * 4];
  for (std::uint32_t y = 0; y < 2160; ++y)
    for (std::uint32_t x = 0; x < 3840; ++x) {
      std::uint32_t rgba = (x >> 4) | (y >> 4) << 8 | 128u << 16 |
                           255u << 24;
      std::uint32_t packed = pne::gcn8::display_pack_pixel(
          (std::int32_t)0x88000000u, rgba);
      std::memcpy(smooth + pne::gcn8::display_pixel_offset(
                               surf4k, pne::gcn8::DisplayGpuMode::neo,
                               x, y),
                  &packed, 4);
    }
  for (int i = 0; i < 2; ++i)
    assert(pne_nr_runtime_draw_bubble(smooth, sizeof(smooth),
        (std::int32_t)0x88000000u, 0, 3840, 2160, 3840, 16667,
        0, fake_now_fast) == 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.layout_locked == 0 && diag.layout_scores == 2);
  assert(diag.layout_streak == 2 && diag.drawn_frames == 0);
  assert(pne_nr_runtime_draw_bubble(smooth, sizeof(smooth),
      (std::int32_t)0x88000000u, 0, 3840, 2160, 3840, 16667,
      0, fake_now_fast) > 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.layout_locked == 1 && diag.layout_scores == 3);
  assert(diag.layout_streak == 3 && diag.blit_cached == 1);
  assert(diag.drawn_frames == 1 && diag.raster_runs == 2 /* menu + bubble */);
  assert(pne_nr_runtime_draw_bubble(smooth, sizeof(smooth),
      (std::int32_t)0x88000000u, 0, 3840, 2160, 3840, 16667,
      0, fake_now_fast) > 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.layout_scores == 3 && diag.drawn_frames == 2);
  // Uniform 4K tiled frame (layouts tie 0 vs 0): the menu is
  // open, so the first 6 attempts score unthrottled, then
  // the fast-score cap hands back to the 1-in-15 throttle
  // (scores on attempts 7 and 22): 8 runs in 31 attempts,
  // the layout never locks, nothing is drawn, and a
  // throttled attempt pauses (never resets) the streak.
  pne_nr_runtime_reset();
  pne_nr_runtime_combo_sample(1, 1000000);
  pne_nr_runtime_combo_sample(0, 1200000);
  pne_nr_runtime_set_bubble_write_authorized(1);
  for (int i = 0; i < 31; ++i)
    assert(pne_nr_runtime_draw_bubble(tiled, sizeof(tiled),
        (std::int32_t)0x88000000u, 0, 3840, 2160, 3840, 16667,
        0, fake_now_fast) == 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.layout_scores == 8 && diag.layout_locked == 0);
  assert(diag.drawn_frames == 0 &&
         diag.reason == PNE_NR_REASON_LAYOUT_STREAK);
  for (int i = 0; i < 14; ++i)
    assert(pne_nr_runtime_draw_bubble(tiled, sizeof(tiled),
        (std::int32_t)0x88000000u, 0, 3840, 2160, 3840, 16667,
        0, fake_now_fast) == 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.layout_scores == 9 && diag.layout_locked == 0);
  assert(diag.reason == PNE_NR_REASON_LAYOUT_STREAK);
  // Event-to-draw delay: settable clock fixed at 1000us,
  // flip event at 900us -> delay is exactly 100us, and the
  // whole bridge-side draw (layout+enhance+raster+blit) is
  // what draw_last_us reports.
  pne_nr_runtime_reset();
  pne_nr_runtime_combo_sample(1, 1000000);
  pne_nr_runtime_combo_sample(0, 1200000);
  pne_nr_runtime_set_bubble_write_authorized(1);
  g_fake_set_t = 1000;
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 16667,
      900, fake_now_set) > 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.draw_delay_last_us == 100);
  assert(diag.draw_delay_max_us == 100);
  // Unknown event instant (0): no delay recorded, no
  // underflow -- max stays 100 from the previous draw.
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 16667,
      0, fake_now_set) > 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.draw_delay_max_us == 100);
  // draw_us on EVERY return path + partial write is a
  // failure (bubble proof audit): the expensive flips
  // (layout scoring, lock wait) and the early exits used to
  // leave draw_last_us showing the last successful blit,
  // and a blit truncated mid-bubble counted as a drawn
  // frame. Stepping clock: each attempt measures 7us.
  pne_nr_runtime_reset();
  // Overlay off (early exit).
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 16667,
      0, fake_now_step) == 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.reason == PNE_NR_REASON_OVERLAY_OFF);
  assert(diag.draw_last_us == 7 && diag.draw_max_us == 7);
  pne_nr_runtime_combo_sample(1, 1000000);
  pne_nr_runtime_combo_sample(0, 1200000);
  // Unauthorized (identity unproven early exit).
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 16667,
      0, fake_now_step) == 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.reason == PNE_NR_REASON_DISPLAY_IDENTITY_UNPROVEN);
  assert(diag.draw_last_us == 7);
  pne_nr_runtime_set_bubble_write_authorized(1);
  // Bad buffer (early exit).
  assert(pne_nr_runtime_draw_bubble(nullptr, 0,
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 16667,
      0, fake_now_step) == 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.reason == PNE_NR_REASON_BAD_BUFFER);
  assert(diag.draw_last_us == 7);
  // Layout-blocked flip (uniform tiled frame, scoring
  // attempt): draw_us still stamped, nothing drawn.
  assert(pne_nr_runtime_draw_bubble(tiled, sizeof(tiled),
      (std::int32_t)0x88000000u, 0, 3840, 2160, 3840, 16667,
      0, fake_now_step) == 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.reason == PNE_NR_REASON_LAYOUT_AMBIGUOUS);
  assert(diag.draw_last_us == 7 && diag.drawn_frames == 0);
  // Complete draw: written>0, drawn_frames increments.
  const std::uint32_t full_written = pne_nr_runtime_draw_bubble(
      frame, sizeof(frame), (std::int32_t)0x80000000u, 1,
      1920, 1080, 1920, 16667, 0, fake_now_step);
  assert(full_written > 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.reason == PNE_NR_REASON_DRAWN);
  assert(diag.written_last == full_written);
  // Split timing (0.25) reads the clock around bubble/menu
  // blits too, so a complete draw measures more than the
  // 7us early-exit stamp; bubble+menu == blit exactly.
  assert(diag.drawn_frames == 1 && diag.draw_last_us > 7);
  assert(diag.bubble_written_last > 0);
  assert(diag.blit_us == diag.bubble_us + diag.menu_us);
  // Truncated buffer: buffer_bytes cuts inside the bubble
  // rows (linear pitch 1920*4; bubble spans roughly rows
  // 17..55 at 1080p). The sorted blit range-checks every
  // offset before the first store, so nothing lands:
  // return 0, DRAW_WROTE_NOTHING, drawn_frames unchanged,
  // no partial bubble on screen.
  assert(pne_nr_runtime_draw_bubble(frame, 1920u * 4u * 30u,
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 16667,
      0, fake_now_step) == 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.reason == PNE_NR_REASON_DRAW_WROTE_NOTHING);
  assert(diag.written_last == 0);
  assert(diag.drawn_frames == 1 && diag.draw_last_us == 7);
  // Zero-byte buffer: nothing lands, DRAW_WROTE_NOTHING.
  assert(pne_nr_runtime_draw_bubble(frame, 0,
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 16667,
      0, fake_now_step) == 0);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.reason == PNE_NR_REASON_DRAW_WROTE_NOTHING);
  assert(diag.written_last == 0 && diag.drawn_frames == 1);
  // A complete draw after the truncation still succeeds with
  // the same written count (raster/expected cache intact).
  assert(pne_nr_runtime_draw_bubble(frame, sizeof(frame),
      (std::int32_t)0x80000000u, 1, 1920, 1080, 1920, 16667,
      0, fake_now_step) == full_written);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.reason == PNE_NR_REASON_DRAWN &&
         diag.drawn_frames == 2);
  // 0.25 flip path: prebuild off the flip thread, then
  // draw_overlay only blits. Menu refused whole at
  // pending=1 (mitigation) while the bubble still draws;
  // pending=2 with a deadline draws both; no cache built on
  // the flip path (raster_runs unchanged by draw_overlay).
  pne_nr_runtime_reset();
  pne_nr_runtime_combo_sample(1, 1000000);
  pne_nr_runtime_combo_sample(0, 1200000);
  pne_nr_runtime_set_bubble_write_authorized(1);
  assert(pne_nr_runtime_overlay_prebuild(
             (std::int32_t)0x80000000u, 1, 1920, 1080, 1920,
             16667, fake_now_fast) == 1);
  diag = pne_nr_runtime_overlay_diag();
  assert(diag.prebuild_runs == 1 && diag.raster_runs == 2);
  {
    PneNrOverlayDrawBudget budget{1, 1, 0, 33333};
    budget.deadline_us = fake_now_fast() + 33333;
    const std::uint32_t w = pne_nr_runtime_draw_overlay(
        frame, sizeof(frame), (std::int32_t)0x80000000u, 1,
        1920, 1080, 1920, 16667, 0, fake_now_fast, &budget);
    diag = pne_nr_runtime_overlay_diag();
    assert(w > 0 && diag.bubble_written_last == w);
    assert(diag.menu_written_last == 0);
    assert(diag.menu_skips_pending == 1);
    assert(diag.raster_runs == 2);  // no build on flip path
  }
  pne_nr_runtime_overlay_buffer_displayed(frame);
  {
    // 0.26: first session uncalibrated = bubble only, no
    // whole-panel menu RMW at pending=2 either.
    PneNrOverlayDrawBudget budget{2, 1, 0, 33333};
    budget.deadline_us = fake_now_fast() + 66666;
    const std::uint32_t w = pne_nr_runtime_draw_overlay(
        frame, sizeof(frame), (std::int32_t)0x80000000u, 1,
        1920, 1080, 1920, 16667, 0, fake_now_fast, &budget);
    diag = pne_nr_runtime_overlay_diag();
    assert(w == diag.bubble_written_last);
    assert(diag.menu_written_last == 0);
    assert(std::strcmp(diag.menu_blocker,
                       "menu_uncalibrated_first_session") == 0);
    assert(diag.raster_runs == 2);
  }
  // Second session: capped slice calibrates, then the whole
  // menu draws with the calibrated estimate.
  pne_nr_runtime_combo_sample(1, 3000000);  // off
  pne_nr_runtime_combo_sample(0, 3200000);
  pne_nr_runtime_combo_sample(1, 3400000);  // on, session 2
  pne_nr_runtime_combo_sample(0, 3600000);
  pne_nr_runtime_set_bubble_write_authorized(1);
  assert(pne_nr_runtime_overlay_prebuild(
             (std::int32_t)0x80000000u, 1, 1920, 1080, 1920,
             16667, fake_now_fast) == 1);
  pne_nr_runtime_overlay_buffer_displayed(frame);
  {
    PneNrOverlayDrawBudget budget{2, 1, 0, 33333};
    budget.deadline_us = fake_now_fast() + 66666;
    (void)pne_nr_runtime_draw_overlay(
        frame, sizeof(frame), (std::int32_t)0x80000000u, 1,
        1920, 1080, 1920, 16667, 0, fake_now_fast, &budget);
    diag = pne_nr_runtime_overlay_diag();
    assert(diag.menu_written_last == 0);  // slice only
    assert(std::strcmp(diag.menu_blocker,
                       "menu_uncalibrated_slice_calibrating") ==
           0);
  }
  pne_nr_runtime_overlay_buffer_displayed(frame);
  {
    PneNrOverlayDrawBudget budget{2, 1, 0, 33333};
    budget.deadline_us = fake_now_fast() + 66666;
    const std::uint32_t w = pne_nr_runtime_draw_overlay(
        frame, sizeof(frame), (std::int32_t)0x80000000u, 1,
        1920, 1080, 1920, 16667, 0, fake_now_fast, &budget);
    diag = pne_nr_runtime_overlay_diag();
    assert(w > diag.bubble_written_last);
    assert(diag.menu_written_last > 0);
  }
  pne_nr_runtime_reset();
  assert(pne_nr_runtime_display_write_enabled() == 0);

  pne_nr_runtime_reset();
  assert(pne_nr_runtime_display_write_enabled() == 0);

  // Build identity + coherent bubble target (flip-event
  // draw): klog must prove which binary ran, and only a
  // qualified rotation/index may be drawn into.
  const char* build_id = pne_nr_runtime_build_id();
  assert(build_id && build_id[0] != '\0');
  assert(pne_nr_runtime_bubble_target_index(0, 3, 0) == 0);
  assert(pne_nr_runtime_bubble_target_index(0, 3, 2) == 2);
  assert(pne_nr_runtime_bubble_target_index(2, 3, 4) == 2);
  assert(pne_nr_runtime_bubble_target_index(0, 3, 3) == -1);
  assert(pne_nr_runtime_bubble_target_index(0, 3, -1) == -1);
  assert(pne_nr_runtime_bubble_target_index(0, 1, 0) == -1);
  assert(pne_nr_runtime_bubble_target_index(-1, 3, 0) == -1);

  // GPU probe: one-shot, permanent dispatch blockers stay.
  assert(pne_nr_runtime_gpu_probe_blockers() != 0);
  assert(pne_nr_runtime_gpu_probe_begin() == 1);
  assert(pne_nr_runtime_gpu_probe_begin() == 0);
  // Device 2026-12-09: allowed=0, submit NOT_RUN. That must
  // rearm for the next ON edge instead of latching forever.
  {
    PneNrGpuProbeResult denied{};
    denied.resolved_mask = 7;
    denied.submits_allowed = 0;
    denied.alloc_result = denied.map_result = 0;
    denied.cpu_rw_ok = 1;
    denied.submit_result = denied.submit_done_result =
        PNE_NR_GPU_PROBE_STEP_NOT_RUN;
    (void)pne_nr_runtime_gpu_probe_report(&denied);
    assert(pne_nr_runtime_gpu_probe_begin() == 1);
    assert(pne_nr_runtime_gpu_probe_begin() == 0);
  }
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
  // Absent/corrupt file resets to the universal default (4x),
  // never the stale saved 7x.
  pne_nr_runtime_reset_config();
  assert(pne_nr_runtime_config_entries() == 0);
  assert(pne_nr_runtime_multiplier(1) == 4);

  // GPU enhance plan: probe proven above and the image_enhance
  // .sb is embedded, so SHADER_ABSENT clears; descriptor + hook
  // blockers still keep dispatch gated.
  PneNrGpuEnhancePlan plan{};
  assert(pne_nr_runtime_gpu_enhance_plan(
      (std::int32_t)0x88000000u, 0, 3840, 2160, 3840,
      &plan) == 0);
  assert(plan.ready == 0);
  assert((plan.blockers & PNE_NR_GPU_BLOCK_SHADER_ABSENT) == 0);
  assert((plan.blockers & PNE_NR_GPU_BLOCK_DESCRIPTOR) != 0);
  assert((plan.blockers & PNE_NR_GPU_BLOCK_HOOK_SUBMIT) != 0);
  // Raw coverage: pitch x padded height (2160 -> 2176).
  assert(plan.groups_x == 480 && plan.groups_y == 272);
  assert(plan.pixel_count == 3840ull * 2176);
  assert(plan.ten_bit == 1 && plan.veil_reduction == 25);

  // Own-surface enhance self-test: prepare succeeds once
  // behind the proven fence above; fill/verify round-trips
  // through the CPU reference and detects untouched pixels.
  {
    PneNrGpuEnhanceSelfTest selftest{};
    assert(pne_nr_runtime_gpu_enhance_selftest_prepare(
               0x80000000ull, &selftest) == 1);
    assert(selftest.code_data != nullptr &&
           selftest.code_bytes > 0);
    assert(selftest.groups_x == 8 && selftest.groups_y == 8);
    assert(selftest.pixel_count == 4096);
    assert(selftest.descriptor[2] == 4096u * 4u);
    assert(selftest.user_data_dcb[2] ==
           0x80000000u + (std::uint32_t)selftest.table_offset);
    // One-shot: second prepare fails closed.
    assert(pne_nr_runtime_gpu_enhance_selftest_prepare(
               0x80000000ull, &selftest) == 0);
    static std::uint32_t surface[4096];
    pne_nr_runtime_gpu_enhance_selftest_fill(surface);
    std::uint32_t first = 0, expected = 0, got = 0;
    assert(pne_nr_runtime_gpu_enhance_selftest_verify(
               surface, &first, &expected, &got) > 0);
    assert(got == surface[first] && expected != got);
  }

  // Single toggle state machine: debounce applies to the
  // overlay too (previously the bridge toggled overlay on
  // every raw press edge, ignoring neural_toggle debounce).
  pne_nr_runtime_reset();
  flags = pne_nr_runtime_combo_sample(1, 1000000);  // press
  assert((flags & 16u) != 0 && pne_nr_runtime_overlay_on() == 1);
  pne_nr_runtime_combo_sample(0, 1050000);  // bounced release
  flags = pne_nr_runtime_combo_sample(1, 1100000);  // still held
  assert((flags & 16u) != 0);  // no second toggle
  assert((flags & 2u) == 0);   // and no change reported
  pne_nr_runtime_combo_sample(0, 1200000);  // accepted release
  flags = pne_nr_runtime_combo_sample(1, 1250000);  // bounce press
  assert((flags & 16u) != 0 && pne_nr_runtime_overlay_on() == 1);
  pne_nr_runtime_combo_sample(0, 1400000);
  flags = pne_nr_runtime_combo_sample(1, 1600000);  // real press
  assert((flags & 16u) == 0 && pne_nr_runtime_overlay_on() == 0);
  pne_nr_runtime_combo_sample(0, 1800000);

  // Non-monotonic clock fails closed: intent cleared too.
  pne_nr_runtime_combo_sample(1, 2000000);
  assert(pne_nr_runtime_overlay_on() == 1);
  pne_nr_runtime_combo_sample(0, 2200000);
  flags = pne_nr_runtime_combo_sample(1, 2100000);  // backwards
  assert(pne_nr_runtime_overlay_on() == 0);
  assert((flags & 16u) == 0 && (flags & 8u) != 0);

  // force_off clears overlay + combo level (pad disconnect /
  // quit / unload): a still-held combo sampled afterwards is
  // a fresh press edge, not a desync against stale combo_down.
  pne_nr_runtime_reset();
  pne_nr_runtime_combo_sample(1, 1000000);
  assert(pne_nr_runtime_overlay_on() == 1);
  pne_nr_runtime_force_off();  // while combo still held
  assert(pne_nr_runtime_overlay_on() == 0);
  flags = pne_nr_runtime_combo_sample(1, 1200000);
  assert((flags & 16u) != 0 && pne_nr_runtime_overlay_on() == 1);
  // Gate loss preserves intent (bubble is gate-independent)
  // while neural stays off; explicit force_off clears it.
  pne_nr_runtime_set_preflight(1, 0, 0, 0, 0, 0, 0, 0);
  assert(pne_nr_runtime_overlay_on() == 1);
  assert(flip(7 * kFreq) == 0);
  pne_nr_runtime_force_off();
  assert(pne_nr_runtime_overlay_on() == 0);

  // Concurrency: flip hook, flip-event draw, input toggle and
  // getters hammer the bridge at once; the internal mutex
  // must keep every access serialized (run under TSan in CI
  // manually -- see audit notes). Bounded and join-checked.
  pne_nr_runtime_reset();
  pne_nr_runtime_combo_sample(1, 1000000);
  pne_nr_runtime_combo_sample(0, 1200000);
  static std::uint8_t small[640 * 360 * 4];
  std::atomic<std::uint64_t> clock_us{2000000};
  std::atomic<int> workers_done{0};
  auto bump_clock = [&]() {
    return clock_us.fetch_add(200000);
  };
  std::thread t_flip([&]() {
    for (int i = 0; i < 2000; ++i) {
      pne_nr_runtime_on_flip(1000000ull + (std::uint64_t)i * 16667,
                             kFreq, (std::uint32_t)(i % 2), 1, 0,
                             kTitle);
      PneNrFlipProbe probe{};
      pne_nr_runtime_probe_flip(bump_clock(), 1, 64, 64, 0, 0, 0,
                                0, 1, (std::uint32_t)(i % 2), 0,
                                i, 0, &probe);
    }
    ++workers_done;
  });
  std::thread t_draw([&]() {
    for (int i = 0; i < 200; ++i) {
      pne_nr_runtime_draw_bubble(small, sizeof(small),
          (std::int32_t)0x80000000u, 1, 640, 360, 640, 16667,
          0, fake_now_fast);
      (void)pne_nr_runtime_overlay_diag();
      (void)pne_nr_runtime_overlay_on();
    }
    ++workers_done;
  });
  std::thread t_input([&]() {
    for (int i = 0; i < 500; ++i) {
      pne_nr_runtime_combo_sample(i % 2, bump_clock());
      (void)pne_nr_runtime_blockers();
      (void)pne_nr_runtime_multiplier(kTitle);
    }
    ++workers_done;
  });
  t_flip.join(); t_draw.join(); t_input.join();
  assert(workers_done == 3);
  pne_nr_runtime_force_off();
  assert(pne_nr_runtime_overlay_on() == 0);
  pne_nr_runtime_reset();
  pne_nr_runtime_combo_sample(1, 1000000);
  assert(pne_nr_runtime_overlay_on() == 1);

  // FG synthesis wiring (fg_synthesis_gate.h): default off,
  // fail-closed on every missing proof, and only complete
  // evidence synthesizes into the generated surface -- still
  // never may_present_generated.
  {
    assert(pne_fg_synthesis_opt_in_parse(
               "fg_synthesis_opt_in=1", 21) == 1);
    assert(pne_fg_synthesis_opt_in_parse(
               "fg_synthesis_opt_in=1\n", 22) == 1);
    assert(pne_fg_synthesis_opt_in_parse(
               "fg_synthesis_opt_in=0", 21) == 0);
    assert(pne_fg_synthesis_opt_in_parse(
               "own_flip_opt_in=1", 17) == 0);
    constexpr std::uint32_t kW = 128, kH = 64;
    std::vector<std::uint32_t> prev(kW * kH, 0u);
    std::vector<std::uint32_t> curr(
        kW * kH, 3u << 30 | 1023u << 20 | 1023u << 10 | 1023u);
    std::vector<std::uint32_t> gen(kW * kH, 0xdeadbeefu);
    PneNrFgSynthesisInput in{};
    in.previous = prev.data();
    in.current = curr.data();
    in.generated = gen.data();
    in.pixel_format = (std::int32_t)0x88000000u;
    in.tiling_mode = 1;  // linear: row-major synthesis
    in.width = kW;
    in.height = kH;
    in.pitch = kW;
    in.previous_index = 0;
    in.current_index = 1;
    in.generated_index = 3;
    in.registered_count = 3;
    in.generation = 7;
    in.previous_sequence = 41;
    in.current_sequence = 42;
    in.previous_present_us = 1000000;
    in.generated_present_us = 1000000 + 16666;
    in.current_present_us = 1000000 + 33332;
    in.now_us = 1001000;
    in.submit_by_us = in.generated_present_us - 1000;
    in.interval_us = 33332;
    in.cadence_intervals = 40;
    in.cadence_jitter_us = 100;
    in.synthesis_cost_us = 1000;
    in.opt_in = 1;
    in.generated_owned = 1;
    in.pixels_coherent = 1;
    in.identity_proven = 1;
    in.layout_proven = 1;
    in.layout_neo = 1;
    in.decision_authorized = 1;
    in.own_flip_proven = 1;
    in.pacing_proven = 1;
    in.fallback_proven = 1;
    in.clock_us = fake_now_fast;
    const auto expect_blocked = [&](PneNrFgSynthesisInput bad,
                                    const char* blocker) {
      gen.assign(kW * kH, 0xdeadbeefu);
      bad.generated = gen.data();
      const PneNrFgSynthesisResult r =
          pne_nr_runtime_fg_synthesize(&bad);
      assert(!r.synthesized && !r.may_present_generated);
      assert(std::strcmp(r.blocker, blocker) == 0);
      assert(gen[0] == 0xdeadbeefu);  // surface untouched
    };
    pne_nr_runtime_reset();
    { auto bad = in; bad.opt_in = 0;
      expect_blocked(bad, "fg_synthesis_opt_in_missing"); }
    { auto bad = in; bad.tiling_mode = 0;  // device surface
      bad.layout_proven = 0;
      expect_blocked(bad,
                     "fg_synthesis_tiled_surface_unproven"); }
    { auto bad = in; bad.synthesis_cost_us = 0;
      expect_blocked(bad, "fg_synthesis_cost_unproven"); }
    // Console cost over the half-interval budget (the 4K CPU
    // case) blocks by its own name, before any pixel read.
    { auto bad = in; bad.synthesis_cost_us = 20000;
      expect_blocked(bad, "fg_synthesis_cost_over_budget"); }
    assert(std::strcmp(pne_fg_synthesis_cost_blocker(0, 33332),
                       "fg_synthesis_cost_unproven") == 0);
    assert(std::strcmp(pne_fg_synthesis_cost_blocker(
                           20000, 33332),
                       "fg_synthesis_cost_over_budget") == 0);
    assert(std::strcmp(pne_fg_synthesis_cost_blocker(
                           16666, 33332), "none") == 0);
    // Stage-2 readiness in proof order; raw-copy stage 1 alone
    // never reads as generated-ready.
    assert(std::strcmp(pne_fg_stage2_blocker(0, 0, 0, nullptr),
                       "fg_substitute_opt_in_missing") == 0);
    assert(std::strcmp(pne_fg_stage2_blocker(0, 1, 1, "none"),
                       "fg_stage2_waiting_stage1_proof") == 0);
    assert(std::strcmp(pne_fg_stage2_blocker(1, 1, 0, nullptr),
                       "fg_synthesis_opt_in_missing") == 0);
    assert(std::strcmp(pne_fg_stage2_blocker(
                           1, 1, 1,
                           "fg_synthesis_tiled_surface_unproven"),
                       "fg_synthesis_tiled_surface_unproven") == 0);
    assert(std::strcmp(pne_fg_stage2_blocker(1, 1, 1, "none"),
                       "none") == 0);
    // FG evaluation independence: bubble/export state is not
    // an input; only an FG opt-in opens evaluation.
    assert(pne_fg_evaluation_allowed(1, 0) == 1);
    assert(pne_fg_evaluation_allowed(0, 1) == 1);
    assert(pne_fg_evaluation_allowed(0, 0) == 0);
    // No-present cost calibration breaks the circular cost
    // gate: blocked by name without opt-ins/stage-1/one-shot,
    // runs the real synthesis and times it when allowed, and
    // never authorizes presenting the discarded content.
    {
      PneNrFgCalibrationInput cal{};
      cal.previous = prev.data();
      cal.current = curr.data();
      cal.generated = gen.data();
      cal.pixel_format = (std::int32_t)0x88000000u;
      cal.tiling_mode = 1;
      cal.width = kW; cal.height = kH; cal.pitch = kW;
      cal.substitute_opt_in = 1;
      cal.synthesis_opt_in = 1;
      cal.stage1_proven = 1;
      cal.clock_us = fake_now_step;
      auto bad = cal; bad.stage1_proven = 0;
      auto r = pne_nr_runtime_fg_calibrate_cost(&bad);
      assert(!r.calibrated && !r.may_present_generated);
      assert(std::strcmp(r.blocker,
                         "fg_stage2_waiting_stage1_proof") == 0);
      bad = cal; bad.synthesis_opt_in = 0;
      r = pne_nr_runtime_fg_calibrate_cost(&bad);
      assert(std::strcmp(r.blocker,
                         "fg_synthesis_opt_in_missing") == 0);
      bad = cal; bad.already_calibrated = 1;
      r = pne_nr_runtime_fg_calibrate_cost(&bad);
      assert(std::strcmp(r.blocker,
                         "fg_cost_already_calibrated") == 0);
      bad = cal; bad.clock_us = nullptr;
      r = pne_nr_runtime_fg_calibrate_cost(&bad);
      assert(!r.calibrated && r.measured_us == 0);
      assert(std::strcmp(r.blocker,
                         "fg_synthesis_cost_unproven") == 0);
      gen.assign(kW * kH, 0xdeadbeefu);
      cal.generated = gen.data();
      r = pne_nr_runtime_fg_calibrate_cost(&cal);
      assert(r.calibrated && !r.may_present_generated);
      assert(std::strcmp(r.blocker, "none") == 0);
      assert(r.measured_us == 7);  // fake step clock
      assert(r.blocks_total == 32);
      assert(((gen[0] >> 20) & 1023u) != 512u);  // 500/500
      // Calibration feeds the gate only for the exact path
      // timed: linear, or tiled de-tile through proven layout.
      assert(pne_fg_calibrated_cost_us(1234, 1, 0) == 1234);
      assert(pne_fg_calibrated_cost_us(1234, 0, 0) == 0);
      assert(pne_fg_calibrated_cost_us(1234, 0, 1) == 1234);
      // Opt-in re-read: due while off after 1s, latched on.
      assert(pne_fg_opt_in_reread_due(0, 0, 5) == 1);
      assert(pne_fg_opt_in_reread_due(0, 100, 200) == 0);
      assert(pne_fg_opt_in_reread_due(
                 0, 100, 100 + PNE_FG_OPT_IN_REREAD_US) == 1);
      assert(pne_fg_opt_in_reread_due(
                 1, 100, 100 + 10 * PNE_FG_OPT_IN_REREAD_US) == 0);
      // Effective opt-ins: menu x2 and auto arm all three
      // (0.25: Automatic zero-window may take own-flip),
      // Off disarms the config
      // set again (no latch); file override latches alone.
      {
        auto o = pne_fg_opt_ins_resolve(0, 0, 0, 1);
        assert(o.own_flip && o.synthesis && o.substitute);
        o = pne_fg_opt_ins_resolve(0, 0, 0, 2);
        assert(o.own_flip && o.synthesis && o.substitute);
        o = pne_fg_opt_ins_resolve(0, 0, 0, 0);
        assert(!o.own_flip && !o.synthesis && !o.substitute);
        o = pne_fg_opt_ins_resolve(0, 0, 0, 7);
        assert(!o.own_flip && !o.synthesis && !o.substitute);
        o = pne_fg_opt_ins_resolve(1, 0, 0, 0);
        assert(o.own_flip && !o.synthesis && !o.substitute);
      }
      // Calibration accounting: only measured/failed-inside
      // runs burn a bounded attempt; pre-measurement
      // evidence gaps retry without burning the cost gate.
      assert(pne_fg_calibration_attempt_counts("none") == 1);
      assert(pne_fg_calibration_attempt_counts(
                 "fg_synthesis_tiled_surface_unproven") == 0);
      assert(pne_fg_calibration_attempt_counts(
                 "fg_synthesis_scratch_unavailable") == 0);
      assert(pne_fg_calibration_attempt_counts(
                 "fg_synthesis_cost_unproven") == 0);
      assert(pne_fg_calibration_attempt_counts(nullptr) == 0);
      // Decision evidence: menu mode + opt-ins + cadence +
      // cost + calibration match ratio, each named.
      {
        PneFgDecisionInput d{};
        d.config_mode = 2;
        d.substitute_opt_in = 1;
        d.synthesis_opt_in = 1;
        d.cadence_intervals = 40;
        d.cadence_jitter_us = 100;
        d.interval_us = 33332;
        d.synthesis_cost_us = 1000;
        d.calibration_blocks_total = 100;
        d.calibration_blocks_matched = 80;
        assert(pne_fg_decision_authorized(&d) == 1);
        auto bad_d = d; bad_d.config_mode = 0;
        assert(std::strcmp(pne_fg_decision_blocker(&bad_d),
                           "fg_decision_mode_off") == 0);
        bad_d = d; bad_d.calibration_blocks_matched = 70;
        assert(std::strcmp(pne_fg_decision_blocker(&bad_d),
                           "fg_decision_motion_unproven") == 0);
        bad_d.config_mode = 1;  // x2 floor is lower
        assert(pne_fg_decision_authorized(&bad_d) == 1);
        bad_d = d; bad_d.synthesis_cost_us = 20000;
        assert(std::strcmp(pne_fg_decision_blocker(&bad_d),
                           "fg_synthesis_cost_over_budget") == 0);
      }
    }
    { auto bad = in; bad.identity_proven = 0;
      expect_blocked(bad, "fg_synthesis_identity_unproven"); }
    { auto bad = in; bad.pixels_coherent = 0;
      expect_blocked(bad, "fg_synthesis_pixels_unproven"); }
    { auto bad = in; bad.decision_authorized = 0;
      expect_blocked(bad, "fg_synthesis_decision_unproven"); }
    { auto bad = in; bad.own_flip_proven = 0;
      expect_blocked(bad, "fg_synthesis_own_flip_unproven"); }
    { auto bad = in; bad.previous = curr.data();
      bad.previous_index = 1;
      expect_blocked(bad,
                     "fg_synthesis_previous_frame_missing"); }
    { auto bad = in; bad.current_sequence = 99;
      // Gate passes, executor presentation gate refuses the
      // non-consecutive pair: surface still untouched.
      gen.assign(kW * kH, 0xdeadbeefu);
      bad.generated = gen.data();
      const PneNrFgSynthesisResult r =
          pne_nr_runtime_fg_synthesize(&bad);
      assert(!r.synthesized && !r.may_present_generated);
      assert(std::strcmp(r.blocker, "fallback_blocked") == 0);
      assert(r.presentation_blockers != 0);
      assert(gen[0] == 0xdeadbeefu); }
    // Complete evidence: block synthesis + own neural runs
    // into the generated surface (fade then MLP relevance),
    // presentation still not authorized.
    gen.assign(kW * kH, 0xdeadbeefu);
    in.generated = gen.data();
    const PneNrFgSynthesisResult ok =
        pne_nr_runtime_fg_synthesize(&in);
    assert(ok.synthesized && !ok.may_present_generated);
    assert(std::strcmp(ok.blocker, "none") == 0);
    assert(ok.blocks_total == 32);
    assert(((gen[0] >> 20) & 1023u) != 512u);
    assert(ok.measured_synthesis_us > 0);
    // Replay of the same pair: refused, surface untouched.
    expect_blocked(in, "fallback_replay");
    pne_nr_runtime_reset();
    // Substitute mode, one-frame-delayed pipeline pair
    // gen(41,42) for submit 43: complete stage-1 proof
    // propagates may_present_generated=1; without the
    // executed proof it blocks by name and stays 0.
    {
      auto sub = in;
      sub.mode_substitute = 1;
      sub.substitute_opt_in = 1;
      sub.substitute_executed_proven = 1;
      sub.substitute_real_flip_after_proven = 1;
      sub.substituted_real_index = 1;
      sub.own_flip_proven = 0;  // midpoint proof not demanded
      sub.generated_present_us =
          sub.previous_present_us + 2 * 33332;
      sub.current_present_us =
          sub.generated_present_us + 16666;
      sub.now_us = sub.previous_present_us + 1000;
      sub.submit_by_us = sub.previous_present_us + 33332;
      auto no_proof = sub;
      no_proof.substitute_executed_proven = 0;
      expect_blocked(no_proof,
                     "fg_synthesis_substitute_unproven");
      auto no_opt = sub;
      no_opt.substitute_opt_in = 0;
      expect_blocked(no_opt,
                     "fg_synthesis_substitute_opt_in_missing");
      gen.assign(kW * kH, 0xdeadbeefu);
      sub.generated = gen.data();
      const PneNrFgSynthesisResult r =
          pne_nr_runtime_fg_synthesize(&sub);
      assert(r.synthesized && r.may_present_generated);
      assert(std::strcmp(r.blocker, "none") == 0);
      assert(((gen[0] >> 20) & 1023u) != 512u);
      // Replay in substitute mode also refuses.
      expect_blocked(sub, "fallback_replay");
      pne_nr_runtime_reset();
    }
  }

  // Tiled synthesis through de-tile/re-tile with proven
  // layout + nonzero game start (absolute indices): the
  // device shape (tiling=0) synthesizes in logical space and
  // the generated surface holds the re-tiled 500/500 blend.
  {
    pne_nr_runtime_reset();
    // Menu FG mode defaults to automatic in universal profile.
    assert(pne_nr_runtime_fg_config_mode() == 2);
    constexpr std::uint32_t kW = 128, kH = 128;
    const pne::gcn8::DisplaySurface surf{(std::int32_t)0x88000000u, 0,
                              kW, kH, kW};
    const std::uint64_t raw_bytes = pne::gcn8::display_surface_bytes(surf);
    std::vector<std::uint32_t> logical_prev(kW * kH, 0u);
    std::vector<std::uint32_t> logical_curr(
        kW * kH, 3u << 30 | 1023u << 20 | 1023u << 10 | 1023u);
    std::vector<std::uint8_t> raw_prev(raw_bytes, 0);
    std::vector<std::uint8_t> raw_curr(raw_bytes, 0);
    std::vector<std::uint8_t> raw_gen(raw_bytes, 0xee);
    assert(pne::gcn8::display_retile_frame(
        surf, pne::gcn8::DisplayGpuMode::neo, logical_prev.data(),
        kW * kH * 4u, raw_prev.data(), raw_bytes));
    assert(pne::gcn8::display_retile_frame(
        surf, pne::gcn8::DisplayGpuMode::neo, logical_curr.data(),
        kW * kH * 4u, raw_curr.data(), raw_bytes));
    // Layout evidence: linear proven, tiled unproven until
    // the winner locks for this exact surface.
    assert(pne_nr_runtime_fg_layout_evidence(
               (std::int32_t)0x88000000u, 1, kW, kH, kW)
               .proven == 1);
    assert(pne_nr_runtime_fg_layout_evidence(
               (std::int32_t)0x88000000u, 0, kW, kH, kW)
               .proven == 0);
    // Probe without identity proof reads nothing.
    assert(pne_nr_runtime_fg_layout_probe(
               raw_curr.data(), raw_bytes,
               (std::int32_t)0x88000000u, 0, kW, kH, kW, 0)
               .proven == 0);
    PneNrFgSynthesisInput in{};
    in.previous = raw_prev.data();
    in.current = raw_curr.data();
    in.generated = raw_gen.data();
    in.pixel_format = (std::int32_t)0x88000000u;
    in.tiling_mode = 0;
    in.width = kW; in.height = kH; in.pitch = kW;
    in.previous_index = 3;
    in.current_index = 4;
    in.generated_index = 6;
    in.game_start = 3;
    in.registered_count = 3;
    in.generation = 9;
    in.previous_sequence = 51;
    in.current_sequence = 52;
    in.previous_present_us = 2000000;
    in.generated_present_us = 2000000 + 66664;
    in.current_present_us = in.generated_present_us + 16666;
    in.now_us = 2001000;
    in.submit_by_us = 2000000 + 33332;
    in.interval_us = 33332;
    in.cadence_intervals = 40;
    in.cadence_jitter_us = 100;
    in.synthesis_cost_us = 1000;
    in.opt_in = 1;
    in.generated_owned = 1;
    in.pixels_coherent = 1;
    in.identity_proven = 1;
    in.layout_proven = 1;
    in.layout_neo = 1;
    in.decision_authorized = 1;
    in.pacing_proven = 1;
    in.fallback_proven = 1;
    in.mode_substitute = 1;
    in.substitute_opt_in = 1;
    in.substitute_executed_proven = 1;
    in.substitute_real_flip_after_proven = 1;
    in.substituted_real_index = 4;
    in.clock_us = fake_now_fast;
    const auto r = pne_nr_runtime_fg_synthesize(&in);
    assert(r.synthesized && r.may_present_generated);
    assert(std::strcmp(r.blocker, "none") == 0);
    std::vector<std::uint32_t> logical_gen(kW * kH, 0);
    assert(pne::gcn8::display_detile_frame(
        surf, pne::gcn8::DisplayGpuMode::neo, raw_gen.data(), raw_bytes,
        logical_gen.data(), kW * kH * 4u));
    assert(((logical_gen[0] >> 20) & 1023u) != 512u);
    assert(((logical_gen[kW * kH - 1] >> 20) & 1023u) != 512u);
    // Tiled calibration times de-tile+synthesis+re-tile and
    // never authorizes presenting the discarded content.
    PneNrFgCalibrationInput cal{};
    cal.previous = raw_prev.data();
    cal.current = raw_curr.data();
    cal.generated = raw_gen.data();
    cal.pixel_format = (std::int32_t)0x88000000u;
    cal.tiling_mode = 0;
    cal.layout_proven = 1;
    cal.layout_neo = 1;
    cal.width = kW; cal.height = kH; cal.pitch = kW;
    cal.substitute_opt_in = 1;
    cal.synthesis_opt_in = 1;
    cal.stage1_proven = 1;
    cal.clock_us = fake_now_step;
    const auto cr = pne_nr_runtime_fg_calibrate_cost(&cal);
    assert(cr.calibrated && !cr.may_present_generated);
    assert(cr.measured_us == 7);
    auto bad_cal = cal;
    bad_cal.layout_proven = 0;
    const auto br = pne_nr_runtime_fg_calibrate_cost(&bad_cal);
    assert(!br.calibrated);
    assert(std::strcmp(
               br.blocker,
               "fg_synthesis_tiled_surface_unproven") == 0);
    pne_nr_runtime_reset();
  }

  std::printf("nr_runtime_bridge ok\n");
  return 0;
}
