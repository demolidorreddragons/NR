# DLSZIKA experimental 0.27 — menu/bubble draw fix

## Device evidence (0.26, klog run 49419387392)
Toggle/hook worked (pad_suppressed rising), bubble_gate
ready, layout locked (winner=1), prebuild rising to 8437,
raster runs frozen at 22 — yet 62 overlay_diag lines with
drawn=0, attempts frozen at 5, skipped_stale rising to
13508, event_age_us 68-101ms, queue_depth 2-3.

## Root cause
The 0.25 freshness gate compared submit->now age against
half the cadence interval. A flip is submitted `pending`
intervals before display, so at pending=2/30fps its age is
inherently ~66ms > 16.6ms: EVERY event was "stale",
target_count was always 0, and draw_overlay was never
called again after the first 5 attempts. The
menu_cache_unbuilt/bubble_cache_unbuilt blockers were a
stale snapshot from those first attempts; prebuild had
long since built the caches (raster frozen, prebuild
short-circuiting on valid caches).

Secondary gates would still have hidden the menu on a
first Up+X: 0.26 made session 1 bubble-only, session 2 a
calibration slice, required pending>=2 and a known
deadline, and latched menu_cpu_disabled until calibrated.

## Fix (simplify, fail-visible)
- Stale age no longer gates drawing. Targets are computed
  from GetFlipStatus.currentBuffer read at processing
  time, so a late event draws into currently-queued
  buffers. skipped_stale now counts only delay beyond
  pending+2 intervals (diag only).
- Menu draws whole on the first session, pending>=1,
  unknown deadline allowed; only a measured blown blit
  latches the session, and the latch resets every session.
- Cache miss builds inline in the same flip (measured
  raster ~1.2ms + span build ~5.9ms once per state
  change), retry-throttled to 1/s per key on failure.
  Prebuild remains as the fast path, not a dependency.
- Whole-draw budget 8ms -> 16ms (uncalibrated estimate
  for the 960x1440 panel is ~11.8ms; deadline at
  pending=2 is ~66ms).

## Expected on screen (0.27)
Game opens, Up+X: menu panel left + FPS bubble top-right
on the FIRST press, navigation moves selection, game
does not slow, Exit restores control. Log: attempts and
drawn rising, menu_drawn/bubble_drawn lines, written>0,
blockers "none". Temperature still "--" (no qualified
sensor).
