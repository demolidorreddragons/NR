#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
// Overlay draw budget/freshness decisions (0.25). Pure logic
// shared by main.c (C), the bridge (C++) and host tests.
//
// Device root cause (0.24, klog 49315662666): the gate DID
// prove (flip_identity 30/30, bubble_gate ready), then ONE
// coupled menu+bubble draw took draw_us=906329 -- menu
// raster + span build + 1.38Mpx alpha-175 volatile RMW blend
// on the flip thread under the state lock, redrawn into a
// target that recycled ~9x during the draw. The flip thread
// then starved (<600 events in ~3900 flips), the bubble was
// overwritten/partial and the game slowed. Fixes judged here:
// bubble first and decoupled, raster/spans prebuilt off the
// flip thread, a whole-draw deadline/budget refusal (never a
// partial menu), stale-event skipping, and a fail-closed
// session disable of the CPU menu draw when a measured blit
// blows its budget. No GPU-completion proof per target exists
// yet (gpu_pending=1 on device), so pending depth is the
// mitigation and is labeled as such: bubble needs pending>=1
// (queued behind scanout) plus freshness+budget; the menu
// needs pending>=2 so its whole blit is refused unless it can
// finish before that target reaches scanout.

// 0.26 crash fix: the first (uncalibrated) menu blit is
// never a whole-panel RMW. Session 1 is bubble-only; from
// session 2 a single band slice capped at this many pixels
// calibrates the real display-buffer RMW cost, and only a
// calibrated estimate inside budget+deadline may draw the
// whole menu. A blown-budget latch is not reset while the
// model is still uncalibrated (begin_overlay_session).
#define PNE_OVERLAY_MENU_SLICE_PX 131072ull
// Bubble blit budget: cached opaque paired writes only.
#define PNE_OVERLAY_BUBBLE_BUDGET_US 500ull
// Whole overlay (bubble+menu) draw target on the flip thread.
#define PNE_OVERLAY_DRAW_BUDGET_US 16000ull
// Guard kept between estimated finish and target scanout.
#define PNE_OVERLAY_DEADLINE_GUARD_US 1000ull
// Initial cost model, calibrated from the first measured blit
// on device (never from host numbers): alpha-blend pixels are
// volatile read-modify-write, opaque pixels paired 64-bit
// stores, spans carry per-span loop overhead.
#define PNE_OVERLAY_INIT_ALPHA_NS_PER_PX 8ull
#define PNE_OVERLAY_INIT_OPAQUE_NS_PER_PX 2ull
#define PNE_OVERLAY_INIT_SPAN_NS 20ull

typedef struct PneOverlayCostModel {
  uint64_t alpha_ns_per_px;
  uint64_t opaque_ns_per_px;
  uint64_t span_ns;
  int calibrated;  // a device blit measured this model
} PneOverlayCostModel;

static inline PneOverlayCostModel pne_overlay_cost_init(void) {
  PneOverlayCostModel m;
  m.alpha_ns_per_px = PNE_OVERLAY_INIT_ALPHA_NS_PER_PX;
  m.opaque_ns_per_px = PNE_OVERLAY_INIT_OPAQUE_NS_PER_PX;
  m.span_ns = PNE_OVERLAY_INIT_SPAN_NS;
  m.calibrated = 0;
  return m;
}

static inline uint64_t pne_overlay_estimate_us(
    const PneOverlayCostModel* m, uint64_t alpha_px,
    uint64_t opaque_px, uint64_t spans) {
  if (!m) return UINT64_MAX;
  const uint64_t ns = alpha_px * m->alpha_ns_per_px +
                      opaque_px * m->opaque_ns_per_px +
                      spans * m->span_ns;
  return (ns + 999ull) / 1000ull;
}

// Calibrate from one measured blit: scale the dominant term
// so the next estimate is the measured cost for the same
// shape, with a 25% safety margin. A zero-pixel or zero-time
// sample calibrates nothing.
static inline void pne_overlay_cost_calibrate(
    PneOverlayCostModel* m, uint64_t alpha_px,
    uint64_t opaque_px, uint64_t spans, uint64_t measured_us) {
  if (!m || !measured_us) return;
  const uint64_t px = alpha_px + opaque_px;
  if (!px) return;
  const uint64_t measured_ns = measured_us * 1000ull;
  const uint64_t span_ns_total = spans * m->span_ns;
  const uint64_t px_ns =
      measured_ns > span_ns_total ? measured_ns - span_ns_total
                                  : measured_ns / 2;
  // 0.28 concept fix: no +25% margin compounding on every
  // recalibration (slice sample extrapolated to the whole
  // panel already carried error; margin made est 311ms and
  // budget refused forever). Estimate = measured cost for
  // the same shape, capped at a sane 2us/px.
  uint64_t per_px = px_ns / px;
  if (per_px == 0) per_px = 1;
  if (per_px > 2000ull) per_px = 2000ull;
  if (alpha_px >= opaque_px)
    m->alpha_ns_per_px = per_px;
  else
    m->opaque_ns_per_px = per_px;
  m->calibrated = 1;
}

// Freshness: an event older than half the cadence interval at
// draw start is stale -- drawing for it targets a buffer whose
// scanout slot has already moved on. Unknown interval/age is
// not stale (the gate evidence still applies), it is unjudged.
static inline int pne_overlay_event_stale(uint64_t event_age_us,
                                          uint64_t interval_us) {
  return interval_us != 0 && event_age_us > interval_us / 2;
}

typedef struct PneOverlayDrawDecision {
  int draw_bubble;
  int draw_menu;
  // 0.29: no slice-only draw. Pacing evidence below sizes
  // the band that WOULD fit the measured frame; the whole
  // menu still draws this flip (0.28), opaque-degraded.
  int menu_opaque_degraded;  // budget -> opaque fast path
  const char* bubble_blocker;  // "none" when draw_bubble
  const char* menu_blocker;    // "none" when draw_menu
  uint64_t bubble_est_us;
  uint64_t menu_est_us;
  uint64_t menu_slice_est_us;
  // Pacing band that would fit half the measured frame
  // (0 = estimate already fits). Diagnostic/degrade sizing
  // only in 0.29: never a partial-menu draw, never off.
  uint64_t menu_slice_px;
} PneOverlayDrawDecision;

typedef struct PneOverlayDrawInput {
  int menu_open;
  int bubble_cache_ready;  // prebuilt raster+writes, exact shape
  int menu_cache_ready;    // prebuilt raster+spans, exact state
  int menu_cpu_disabled;   // session latch after a blown budget
  int32_t pending;         // numFlipPending at the event
  uint64_t now_us;
  uint64_t deadline_us;    // target scanout estimate, 0 unknown
  uint64_t bubble_alpha_px;
  uint64_t bubble_opaque_px;
  uint64_t bubble_spans;
  uint64_t menu_alpha_px;
  uint64_t menu_opaque_px;
  uint64_t menu_spans;
  const PneOverlayCostModel* bubble_cost;
  const PneOverlayCostModel* menu_cost;
  uint32_t session;  // overlay sessions this load (1-based)
  // Measured frame interval (pacing evidence, 0 = unknown).
  // The degrade budget is half the measured frame, capped
  // by the whole-draw budget; unknown pacing uses the cap.
  uint64_t frame_interval_us;
} PneOverlayDrawInput;

// Bubble first, decoupled: a menu refusal (cache, pending,
// budget, deadline, session latch) never blocks the bubble,
// and a bubble refusal never blocks the menu. The caller
// re-decides after the bubble blit with a fresh now_us, so
// the menu deadline is judged from real post-bubble time,
// never from the pre-bubble estimate (0.26). The whole menu
// draws only with a calibrated cost model whose estimate
// fits budget+deadline; uncalibrated, session 1 is
// bubble-only and later sessions draw one capped band slice
// to calibrate. An unknown deadline refuses the menu
// (fail-closed) but not the bubble, whose pending>=1 queue
// slot plus the 0.5ms budget is the labeled mitigation.
static inline PneOverlayDrawDecision pne_overlay_decide(
    const PneOverlayDrawInput* in) {
  PneOverlayDrawDecision d;
  d.draw_bubble = 0;
  d.draw_menu = 0;
  d.menu_opaque_degraded = 0;
  d.bubble_blocker = "overlay_input_missing";
  d.menu_blocker = "overlay_input_missing";
  d.bubble_est_us = 0;
  d.menu_est_us = 0;
  d.menu_slice_est_us = 0;
  d.menu_slice_px = 0;
  if (!in) return d;
  d.bubble_est_us = pne_overlay_estimate_us(
      in->bubble_cost, in->bubble_alpha_px, in->bubble_opaque_px,
      in->bubble_spans);
  d.menu_est_us = pne_overlay_estimate_us(
      in->menu_cost, in->menu_alpha_px, in->menu_opaque_px,
      in->menu_spans);
  {
    const uint64_t menu_px =
        in->menu_alpha_px + in->menu_opaque_px;
    const uint64_t slice_px =
        menu_px < PNE_OVERLAY_MENU_SLICE_PX
            ? menu_px
            : PNE_OVERLAY_MENU_SLICE_PX;
    const uint64_t slice_alpha =
        menu_px ? in->menu_alpha_px * slice_px / menu_px : 0;
    d.menu_slice_est_us = pne_overlay_estimate_us(
        in->menu_cost, slice_alpha, slice_px - slice_alpha,
        in->menu_spans < slice_px ? in->menu_spans : slice_px);
  }
  // 0.28: estimates/budget/deadline/pending are DIAGNOSTIC
  // only and can never refuse a draw. Device 0.27: a cost
  // model calibrated from the 906ms 0.24 blit estimated
  // menu_est_us=311398 vs budget 16384, so budget+deadline
  // refused every flip and the latch disabled the session
  // (drawn=1 written=0 forever). Cache-ready draws, period.
  if (!in->bubble_cache_ready)
    d.bubble_blocker = "bubble_cache_unbuilt";
  else {
    d.draw_bubble = 1;
    d.bubble_blocker = "none";
  }
  // 0.27: menu draws on the FIRST session. The 0.26
  // calibration/session/slice gates meant a first Up+X
  // could never show the whole menu, and with the stale
  // gate upstream nothing drew at all. Only real limits
  // refuse: no queued target (pending<1, never scanout),
  // cache absent (caller now builds inline on miss), the
  // session latch after a measured blown blit, or an
  // estimate that cannot fit before scanout.
  // Degrade-never-disable (item 4, merged with 0.28): a
  // calibrated estimate over budget/deadline -- including
  // a poisoned 311 ms model (0.27 written=0) -- sizes the
  // pacing band from half the MEASURED frame interval and
  // degrades the WHOLE menu to opaque stores; it never
  // refuses, slices-only, or latches off. The measured
  // whole blit recalibrates the model, so a poisoned
  // estimate self-heals. Only closed/cache-absent refuse;
  // pending, deadline and the legacy latch are diagnostic.
  uint64_t degrade_budget_us = PNE_OVERLAY_DRAW_BUDGET_US;
  {
    if (in->frame_interval_us &&
        in->frame_interval_us / 2 < degrade_budget_us)
      degrade_budget_us = in->frame_interval_us / 2;
    if (in->deadline_us && in->now_us &&
        in->deadline_us > in->now_us + PNE_OVERLAY_DEADLINE_GUARD_US) {
      const uint64_t to_deadline = in->deadline_us - in->now_us -
                                   PNE_OVERLAY_DEADLINE_GUARD_US;
      if (to_deadline < degrade_budget_us)
        degrade_budget_us = to_deadline;
    }
    const uint64_t menu_px = in->menu_alpha_px + in->menu_opaque_px;
    if (menu_px && d.menu_est_us > degrade_budget_us &&
        degrade_budget_us) {
      uint64_t slice_px = menu_px * degrade_budget_us /
                          (d.menu_est_us ? d.menu_est_us : 1);
      if (slice_px > PNE_OVERLAY_MENU_SLICE_PX)
        slice_px = PNE_OVERLAY_MENU_SLICE_PX;
      if (!slice_px) slice_px = 1;
      d.menu_slice_px = slice_px;
      const uint64_t slice_alpha =
          in->menu_alpha_px * slice_px / menu_px;
      d.menu_slice_est_us = pne_overlay_estimate_us(
          in->menu_cost, slice_alpha, slice_px - slice_alpha,
          in->menu_spans < slice_px ? in->menu_spans : slice_px);
    }
  }
  if (!in->menu_open)
    d.menu_blocker = "menu_closed";
  else if (!in->menu_cache_ready)
    d.menu_blocker = "menu_cache_unbuilt";
  else {
    d.draw_menu = 1;
    d.menu_blocker = "none";
    // Budget/pacing is degradation, never disable and
    // never slice-only (0.28+0.29): a calibrated estimate
    // over the measured-frame degrade budget (half the
    // frame interval, capped by draw budget/deadline
    // headroom, item 4) draws the WHOLE panel opaque
    // (paired stores, no volatile read-blend) this flip.
    // Pending/deadline/latch/estimate never refuse.
    d.menu_opaque_degraded =
        d.menu_est_us > degrade_budget_us &&
        in->menu_cost && in->menu_cost->calibrated;
  }
  return d;
}

// A measured menu blit that blew the whole-draw budget or ran
// past its target scanout deadline is the degrade signal
// (item 4): the caller recalibrates the cost model from the
// measured blit, so the next decision draws a pacing-sized
// opaque pacing instead of repeating the alpha RMW blit
// (0.24 starvation) -- never disabling/slicing the menu.
static inline int pne_overlay_menu_budget_blown(
    uint64_t measured_menu_us, uint64_t finish_us,
    uint64_t deadline_us) {
  // Signal only (0.28+0.29): caller recalibrates from the
  // measured whole blit and the next decision degrades to
  // opaque pacing. It must never latch-disable drawing --
  // refusing all later draws is the 0.27 failure.
  if (measured_menu_us + PNE_OVERLAY_BUBBLE_BUDGET_US >
      PNE_OVERLAY_DRAW_BUDGET_US)
    return 1;
  return deadline_us != 0 && finish_us > deadline_us;
}
#ifdef __cplusplus
}
#endif
