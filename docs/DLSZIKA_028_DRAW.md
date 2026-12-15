# DLSZIKA experimental 0.28 — draw unconditionally

Device 0.27 (klog run 49430532311): drawn=1 written=0,
bubble/menu written 0, menu_cpu_disabled_session +
bubble_budget_exceeded alternating cache_busy,
menu_est_us=311398 vs budget 16384. A cost model
calibrated from the 906ms 0.24 blit poisoned every
estimate; budget/deadline refused every flip and the
session latch disabled the menu.

0.28 removes the class: estimates/budget/deadline/
pending are diagnostic only; cache-ready menu+bubble
draw on first Up+X; budget-blown never latches;
cache lock blocks instead of cache_busy skip; inline
cache build has no retry gate. Only real absence
(cache unbuilt after inline build, menu closed,
unqualified surface/identity) refuses.

Concept fix (Deniz): not just gate removal.
- Why est=311ms: calibration extrapolated a 131kpx slice
  sample to the 1.38Mpx alpha panel, added +25% margin on
  every recalibration, and bubble calibration passed pixel
  count as span count. Estimate poisoned itself.
- Cost model now: measured cost for same shape, no margin
  compounding, capped 2us/px, bubble spans=0.
- Budget = degradation: calibrated alpha-RMW over budget
  draws panel opaque (paired stores, no volatile RMW)
  this flip instead of refusing/disabling.
- Cache contention: flip draw blocks on finite prebuild;
  prebuild try-locks and yields to draw.
- drawn honesty: drawn_frames/reason only when written>0
  this call (menu or bubble).
