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
  // 0.28: poisoned calibrated estimate (device menu_est
  // 311398us), blown deadline, pending=0, cpu latch set:
  // STILL draws menu+bubble. Estimates are diagnostic only.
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
    assert(d.menu_opaque_degraded);  // budget degrades, not disables
    assert(d.menu_est_us > 16000);
    assert(std::strcmp(d.menu_blocker, "none") == 0);
    assert(std::strcmp(d.bubble_blocker, "none") == 0);
  }
  // Only real absence refuses: cache unbuilt / menu closed,
  // and each refusal never blocks the other component.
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
  // Calibration still scales estimate (diagnostic).
  {
    PneOverlayCostModel m = pne_overlay_cost_init();
    const uint64_t before = pne_overlay_estimate_us(&m, 1000000, 0, 0);
    pne_overlay_cost_calibrate(&m, 1000000, 0, 0, 2000);
    const uint64_t after = pne_overlay_estimate_us(&m, 1000000, 0, 0);
    assert(after < before && after >= 2000 && after <= 2600);
  }
  // Budget blown NEVER latches (0.28).
  assert(!pne_overlay_menu_budget_blown(906329, 999999, 1));
  assert(!pne_overlay_menu_budget_blown(17000, 0, 0));
  return 0;
}
