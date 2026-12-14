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
  return in;
}

int main() {
  PneOverlayCostModel bubble = pne_overlay_cost_init();
  PneOverlayCostModel menu = pne_overlay_cost_init();
  // Freshness: older than half the interval is stale.
  assert(!pne_overlay_event_stale(16000, 33333));
  assert(pne_overlay_event_stale(17000, 33333));
  assert(!pne_overlay_event_stale(999999, 0));  // unjudged
  // Happy path: bubble and menu both draw; the uncalibrated
  // first menu blit may exceed 8ms only inside the deadline.
  {
    auto in = base_input(&bubble, &menu);
    auto d = pne_overlay_decide(&in);
    assert(d.draw_bubble && d.draw_menu);
    assert(d.bubble_est_us <= PNE_OVERLAY_BUBBLE_BUDGET_US ||
           !bubble.calibrated);
  }
  // Menu failures never skip the bubble (decoupling).
  for (int variant = 0; variant < 5; ++variant) {
    auto in = base_input(&bubble, &menu);
    if (variant == 0) in.menu_cache_ready = 0;
    if (variant == 1) in.pending = 1;  // menu mitigation
    if (variant == 2) in.menu_cpu_disabled = 1;
    if (variant == 3) in.deadline_us = 0;
    if (variant == 4) in.deadline_us = in.now_us + 2000;
    auto d = pne_overlay_decide(&in);
    assert(!d.draw_menu);
    assert(d.draw_bubble);
    assert(std::strcmp(d.menu_blocker, "none") != 0);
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
    assert(!d.draw_menu && d.draw_bubble);
    assert(std::strcmp(d.menu_blocker,
                       "menu_budget_exceeded") == 0);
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
    assert(!d.draw_menu);
    assert(std::strcmp(d.menu_blocker,
                       "menu_deadline_missed") == 0);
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
  // Blown budget / missed deadline latches session disable.
  assert(pne_overlay_menu_budget_blown(9000, 0, 0));
  assert(!pne_overlay_menu_budget_blown(7000, 100, 200));
  assert(pne_overlay_menu_budget_blown(100, 300, 200));
  return 0;
}
