# First title profile: God of War Ragnarök (observe-only)

Deniz selected God of War Ragnarök as the first adapter test
title (2026-12-08). Selection is the only fact recorded here.
Title ID, installed state on the Pro, app version, Pro
display/performance modes, internal/output resolution,
dynamic-resolution behaviour, checkerboard use/phase and frame
pacing are **unknown** until observed on the console; no values
are asserted from external sources. Host contract:
`platform/ps4/gcn8/host/title_adapter_profile.{h,cpp}` (test:
`tests/test_title_adapter_profile.cpp`); evidence gate:
`title_profile_unqualified` in
`tools/validate_hardware_evidence.py`.

## What must be observed on the device (read-only first)

In order, per display/performance mode actually used:

1. Exact title ID and app version from device inventory, and
   that the title is installed on the Pro (not user report).
2. The mode in use, recorded as reported by title/console
   (opaque observer ID in the contract; each mode is a separate
   profile and changing mode/output geometry re-opens
   observation).
3. Output (scanout) geometry and internal render geometry.
4. Resolution behaviour: fixed, or dynamic with the observed
   internal-geometry range (min/max per axis) over gameplay.
5. Checkerboard: positively absent, or used with per-frame
   phase observable, or used with phase unknown — the last
   qualifies the profile but earns **no** temporal-cache reuse
   credit (framebuffer adapter already refuses unknown phase).
6. Frame pacing measured on device in representative gameplay
   (not only menus/loading): sample count and frame-time
   p50/p95/max. The contract checks presence/ordering only; it
   assumes no target frame rate.
7. Only after the profile: render-target identification and
   GPU->CPU readback + fence + cache-coherency qualification
   for this title (existing gate 5), then backend and explicit
   activation confirmation. Profile qualification alone never
   enables neural dispatch.

Any missing/inconsistent item keeps the verdict observe-only
(plain flip). User-reported values never qualify.

## Controller toggle (neural on/off)

Host contract: `platform/ps4/gcn8/host/neural_toggle.{h,cpp}`
(test: `tests/test_neural_toggle.cpp`). No input ABI is claimed:
a future device layer reports only whether the chosen combo is
held, with a monotonic timestamp. Chosen combo (Deniz):
D-pad Right + Options, a plain press (no hold). It must still be validated
on the console against the title's own bindings before use; if
it conflicts, another combo feeds the same contract.

Behaviour, fail-closed:

- Boot state OFF / observe-only (plain flip), always.
- A combo press toggles; turning ON requires every external gate green
  (profile qualified, plugin preflight, readback/backend,
  user activation). A blocked attempt does not latch.
- Turning OFF is immediate on the debounced combo press edge;
  losing any gate while ON also forces OFF at once. OFF means
  plain flip from the next frame plus temporal-cache flush
  (`fb_temporal_cache_flush`), so no stale enhancement shows.
- Bounce inside the debounce window (default 150 ms) is
  ignored; one hold toggles at most once; non-monotonic
  timestamps fail closed to OFF.
