// Overlay budget/freshness/decoupling decisions (0.25):
// bubble first, menu refused whole, stale events skipped,
// blown menu budget latches the session disable.
#include <cassert>
#include <cstring>
#include "overlay_budget.h"

static PneOverlayDrawInput base_input(
    const PneOverlayCostModel* bubble,
    const PneOverlayCostModel* menu) {
  PneOverlayDrawInput in{};
  in.menu_open = 1;
  in.bubble_cache_ready = 1;
  in.menu_cache_ready = 1;
  in.menu_cpu_disabled = 0;
  in.pending = 2;
  in.now_us = 1000000;
  in.deadline_us = in.now_us + 66000;  // pending=2 at 30fps
  in.bubble_opaque_px = 18000;
  in.bubble_spans = 18000;
  in.menu_alpha_px = 1382400;  // 960x1440 panel at 2160p
  in.menu_spans = 39000;
  in.bubble_cost = bubble;
  in.menu_cost = menu;
  in.session = 2;
  in.frame_interval_us = 33333;  // measured 30 fps pacing
  return in;
}

int main() {
  PneOverlayCostModel bubble = pne_overlay_cost_init();
  PneOverlayCostModel menu = pne_overlay_cost_init();
  // Freshness: older than half the interval is stale.
  assert(!pne_overlay_event_stale(16000, 33333));
  assert(pne_overlay_event_stale(17000, 33333));
  assert(!pne_overlay_event_stale(999999, 0));  // unjudged
  // 0.27: FIRST session, uncalibrated, draws the WHOLE
  // menu (0.26 bubble-only/slice gates + stale gate meant
  // nothing ever drew on device).
  {
    auto in = base_input(&bubble, &menu);
    in.session = 1;
    auto d = pne_overlay_decide(&in);
    assert(d.draw_bubble && d.draw_menu && !d.draw_menu_slice);
    assert(std::strcmp(d.menu_blocker, "none") == 0);
    // pending=1 still draws (queued target exists).
    in.pending = 1;
    in.deadline_us = in.now_us + 33000;
    assert(pne_overlay_decide(&in).draw_menu);
    // Unknown deadline no longer refuses the menu.
    in.deadline_us = 0;
    assert(pne_overlay_decide(&in).draw_menu);
  }
  // Calibrated cheap menu draws whole inside budget+deadline.
  {
    PneOverlayCostModel cheap = pne_overlay_cost_init();
    pne_overlay_cost_calibrate(&cheap, 1382400, 0, 39000, 4000);
    auto in = base_input(&bubble, &cheap);
    auto d = pne_overlay_decide(&in);
    assert(d.draw_bubble && d.draw_menu && !d.draw_menu_slice);
  }
  // Deadline recalculated after the bubble: the same input
  // that fit pre-bubble is refused once now_us advances past
  // the point where estimate+guard fits the deadline.
  {
    PneOverlayCostModel cheap = pne_overlay_cost_init();
    pne_overlay_cost_calibrate(&cheap, 1382400, 0, 39000, 4000);
    auto in = base_input(&bubble, &cheap);
    in.deadline_us = in.now_us + 8000;
    assert(pne_overlay_decide(&in).draw_menu);
    in.now_us += 4000;  // bubble consumed this time
    auto d = pne_overlay_decide(&in);
    // Degrade-never-disable: tight deadline -> pacing slice.
    assert(!d.draw_menu && d.draw_menu_slice);
    assert(d.menu_slice_px > 0);
    assert(std::strcmp(d.menu_blocker,
                       "menu_degraded_slice_pacing") == 0);
  }
  // Menu failures never skip the bubble (decoupling).
  for (int variant = 0; variant < 5; ++variant) {
    auto in = base_input(&bubble, &menu);
    if (variant == 0) in.menu_cache_ready = 0;
    if (variant == 1) in.pending = 0;  // no queued target
    if (variant == 2) in.menu_cpu_disabled = 1;
    if (variant == 3) in.menu_open = 0;
    if (variant == 4) in.deadline_us = in.now_us + 2000;
    auto d = pne_overlay_decide(&in);
    if (variant == 2) {
      // Legacy session latch is ignored: degrade, not disable.
      assert(d.draw_menu || d.draw_menu_slice);
    } else if (variant == 4) {
      // Uncalibrated estimate never refuses the first draw.
      assert(d.draw_menu);
    } else {
      assert(!d.draw_menu && !d.draw_menu_slice);
      assert(std::strcmp(d.menu_blocker, "none") != 0);
    }
    // pending=0 has no queued target for either.
    assert(d.draw_bubble == (variant != 1));
  }
  // Bubble failures never skip the menu.
  {
    auto in = base_input(&bubble, &menu);
    in.bubble_cache_ready = 0;
    auto d = pne_overlay_decide(&in);
    assert(!d.draw_bubble && d.draw_menu);
  }
  // pending==0: no queued target for either (never scanout).
  {
    auto in = base_input(&bubble, &menu);
    in.pending = 0;
    auto d = pne_overlay_decide(&in);
    assert(!d.draw_bubble && !d.draw_menu);
  }
  // Calibrated expensive menu: refused whole on budget even
  // with a distant deadline; bubble still draws.
  {
    PneOverlayCostModel expensive = pne_overlay_cost_init();
    pne_overlay_cost_calibrate(&expensive, 1382400, 0, 39000,
                               20000);
    assert(expensive.calibrated);
    auto in = base_input(&bubble, &expensive);
    auto d = pne_overlay_decide(&in);
    assert(!d.draw_menu && d.draw_menu_slice && d.draw_bubble);
    assert(d.menu_slice_px > 0 &&
           d.menu_slice_px <= PNE_OVERLAY_MENU_SLICE_PX);
    assert(std::strcmp(d.menu_blocker,
                       "menu_degraded_slice_pacing") == 0);
  }
  // Calibrated cheap menu draws inside budget+deadline, and
  // is refused when the deadline cannot contain it.
  {
    PneOverlayCostModel cheap = pne_overlay_cost_init();
    pne_overlay_cost_calibrate(&cheap, 1382400, 0, 39000, 4000);
    auto in = base_input(&bubble, &cheap);
    assert(pne_overlay_decide(&in).draw_menu);
    in.deadline_us = in.now_us + 3000;
    auto d = pne_overlay_decide(&in);
    assert(!d.draw_menu && d.draw_menu_slice);
    assert(std::strcmp(d.menu_blocker,
                       "menu_degraded_slice_pacing") == 0);
  }
  // Calibration scales the estimate to the measured shape.
  {
    PneOverlayCostModel m = pne_overlay_cost_init();
    const uint64_t before =
        pne_overlay_estimate_us(&m, 1000000, 0, 0);
    pne_overlay_cost_calibrate(&m, 1000000, 0, 0, 2000);
    const uint64_t after =
        pne_overlay_estimate_us(&m, 1000000, 0, 0);
    assert(after < before);
    assert(after >= 2000 && after <= 2600);  // +25% margin
  }
  // Poisoned 311 ms estimate (0.27 written=0): measured
  // 33.3 ms pacing degrades to a slice inside half the
  // frame, never disables; recalibrating from the measured
  // slice cost then restores the whole menu.
  {
    PneOverlayCostModel poisoned = pne_overlay_cost_init();
    // Calibrate so the whole-menu estimate is ~311 ms.
    pne_overlay_cost_calibrate(&poisoned, 1382400, 0, 39000,
                               248800);
    auto in = base_input(&bubble, &poisoned);
    auto d = pne_overlay_decide(&in);
    assert(d.menu_est_us >= 300000);
    assert(!d.draw_menu && d.draw_menu_slice && d.draw_bubble);
    assert(d.menu_slice_px > 0);
    assert(d.menu_slice_est_us <= in.frame_interval_us / 2 + 1000);
    // Even with the legacy latch set, still degraded-drawn.
    in.menu_cpu_disabled = 1;
    assert(pne_overlay_decide(&in).draw_menu_slice);
    // Measured slice was actually cheap: recalibration
    // un-poisons the model and the whole menu returns.
    pne_overlay_cost_calibrate(&poisoned, d.menu_slice_px, 0,
                               1000, 200);
    in.menu_cpu_disabled = 0;
    assert(pne_overlay_decide(&in).draw_menu);
  }
  // Blown budget / missed deadline is the degrade signal.
  assert(pne_overlay_menu_budget_blown(17000, 0, 0));
  assert(!pne_overlay_menu_budget_blown(15000, 100, 200));
  assert(pne_overlay_menu_budget_blown(100, 300, 200));
  return 0;
}
