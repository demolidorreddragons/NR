// Overlay budget/freshness/decoupling decisions, merged
// 0.28 (draw whole unconditionally, opaque degrade, no
// latch/retry/pending refusal) + PR #215 item 4 (measured
// frame pacing sizes the degrade budget, recalibration
// self-heals) as 0.29: pacing never slices-only, never
// disables; cache-ready menu+bubble draw whole this flip.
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
  in.deadline_us = in.now_us + 66000;
  in.bubble_opaque_px = 18000;
  in.bubble_spans = 18000;
  in.menu_alpha_px = 1382400;
  in.menu_spans = 39000;
  in.bubble_cost = bubble;
  in.menu_cost = menu;
  in.session = 2;
  in.frame_interval_us = 33333;
  return in;
}

int main() {
  PneOverlayCostModel bubble = pne_overlay_cost_init();
  PneOverlayCostModel menu = pne_overlay_cost_init();
  assert(!pne_overlay_event_stale(16000, 33333));
  assert(pne_overlay_event_stale(17000, 33333));
  assert(!pne_overlay_event_stale(999999, 0));
  // First session, uncalibrated, draws the WHOLE menu.
  {
    auto in = base_input(&bubble, &menu);
    in.session = 1;
    auto d = pne_overlay_decide(&in);
    assert(d.draw_bubble && d.draw_menu);
    assert(std::strcmp(d.menu_blocker, "none") == 0);
    in.pending = 1;
    in.deadline_us = in.now_us + 33000;
    assert(pne_overlay_decide(&in).draw_menu);
    in.deadline_us = 0;
    assert(pne_overlay_decide(&in).draw_menu);
  }
  // Calibrated cheap menu draws whole, not degraded; a
  // tight deadline pacing-degrades to opaque, still whole
  // (never the pre-merge slice-only draw).
  {
    PneOverlayCostModel cheap = pne_overlay_cost_init();
    pne_overlay_cost_calibrate(&cheap, 1382400, 0, 39000, 4000);
    auto in = base_input(&bubble, &cheap);
    auto d = pne_overlay_decide(&in);
    assert(d.draw_bubble && d.draw_menu && !d.menu_opaque_degraded);
    in.deadline_us = in.now_us + 3000;
    d = pne_overlay_decide(&in);
    assert(d.draw_menu && d.menu_opaque_degraded);
    assert(std::strcmp(d.menu_blocker, "none") == 0);
  }
  // 0.28 regression: poisoned estimate (311398us), blown
  // deadline, pending=0, legacy latch: STILL whole menu+
  // bubble, opaque. Pacing band sized inside half frame.
  {
    PneOverlayCostModel poisoned = pne_overlay_cost_init();
    pne_overlay_cost_calibrate(&poisoned, 1382400, 0, 39000, 311398);
    PneOverlayCostModel poisoned_b = pne_overlay_cost_init();
    pne_overlay_cost_calibrate(&poisoned_b, 0, 18000, 18000, 50000);
    auto in = base_input(&poisoned_b, &poisoned);
    in.menu_cpu_disabled = 1;
    in.pending = 0;
    in.deadline_us = in.now_us + 1;
    auto d = pne_overlay_decide(&in);
    assert(d.draw_bubble && d.draw_menu);
    assert(d.menu_opaque_degraded);
    assert(d.menu_est_us > 16000);
    assert(d.menu_slice_px > 0 &&
           d.menu_slice_px <= PNE_OVERLAY_MENU_SLICE_PX);
    assert(d.menu_slice_est_us <= in.frame_interval_us / 2 + 1000);
    assert(std::strcmp(d.menu_blocker, "none") == 0);
    assert(std::strcmp(d.bubble_blocker, "none") == 0);
    // Measured whole blit recalibrates: poison self-heals.
    pne_overlay_cost_calibrate(&poisoned, 1382400, 0, 39000, 4000);
    in.pending = 2;
    in.deadline_us = in.now_us + 66000;
    d = pne_overlay_decide(&in);
    assert(d.draw_menu && !d.menu_opaque_degraded);
  }
  // Pacing threshold (item 4): estimate under the 16ms cap
  // but over half the MEASURED frame (20ms -> 10ms)
  // degrades opaque; at 33.3ms pacing it does not.
  {
    PneOverlayCostModel mid = pne_overlay_cost_init();
    pne_overlay_cost_calibrate(&mid, 1382400, 0, 39000, 14000);
    auto in = base_input(&bubble, &mid);
    auto d = pne_overlay_decide(&in);
    assert(d.draw_menu && !d.menu_opaque_degraded);
    in.frame_interval_us = 20000;
    d = pne_overlay_decide(&in);
    assert(d.draw_menu && d.menu_opaque_degraded);
    assert(d.menu_slice_px > 0);
  }
  // Only real absence refuses; decoupling both ways.
  {
    auto in = base_input(&bubble, &menu);
    in.menu_cache_ready = 0;
    auto d = pne_overlay_decide(&in);
    assert(!d.draw_menu && d.draw_bubble);
    in = base_input(&bubble, &menu);
    in.bubble_cache_ready = 0;
    d = pne_overlay_decide(&in);
    assert(d.draw_menu && !d.draw_bubble);
    in = base_input(&bubble, &menu);
    in.menu_open = 0;
    d = pne_overlay_decide(&in);
    assert(!d.draw_menu && d.draw_bubble);
  }
  // Calibration scales estimate, no margin compounding.
  {
    PneOverlayCostModel m = pne_overlay_cost_init();
    const uint64_t before = pne_overlay_estimate_us(&m, 1000000, 0, 0);
    pne_overlay_cost_calibrate(&m, 1000000, 0, 0, 2000);
    const uint64_t after = pne_overlay_estimate_us(&m, 1000000, 0, 0);
    assert(after < before && after >= 2000 && after <= 2600);
  }
  // Blown budget is a degrade SIGNAL only, never a latch.
  assert(pne_overlay_menu_budget_blown(17000, 0, 0));
  assert(!pne_overlay_menu_budget_blown(15000, 100, 200));
  assert(pne_overlay_menu_budget_blown(100, 300, 200));
  {
    auto in = base_input(&bubble, &menu);
    in.menu_cpu_disabled = 1;
    assert(pne_overlay_decide(&in).draw_menu);
  }
  return 0;
}
