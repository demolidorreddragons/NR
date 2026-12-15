# NR 4 items — adapter / verify_deploy / GNM smoke / pacing (2026-12-15)

Rule (Deniz): every change requires a documentation update in
git, same PR. Ask Deniz before every transfer/deploy/install;
nothing here was merged, installed or transferred.

## 1. adapter_qualified gate/log
- `pne_adapter_qualified`/`pne_adapter_blocker`
  (`flip_status_probe.h`, pure, host-tested): qualified only
  for a stored coherent `sceVideoOutRegisterBuffers`
  registration with an implemented format (A2R10G10B10
  `0x88000000` / A8R8G8B8 `0x80000000`), tiling 0 (pitch a
  multiple of 128) or 1, bounded geometry, index range inside
  the retained table. Named blockers, fail-closed.
- Hook feeds it: `display_registration ... adapter_qualified=%d
  adapter_blocker=%s`, replay line likewise,
  `component_status ... adapter_qualified=%d ... build=%s`.
- Gate: `gpu_display_stage` stages display dispatch only when
  `g_adapter_qualified` (cleared on `disp_clear`).
- Device-pending: no console run yet; evidenced shape
  (3840x2160 pitch 3840 tiling 0) qualifies on host tests.

## 2. verify_deploy (klog build hash, fail-closed)
- `tools/automation/nr_cycle.py verify-deploy --klog FILE
  --expect HASH`: parses every `build=git-<hex>` line
  (`PNE_BUILD_ID`, now also in `component_status`). Passes
  only with >=1 build line and every logged id matching the
  expected commit. Missing line, mismatch, stale+mixed
  capture, or malformed expected hash all exit non-zero.
- Tests: `tools/tests/test_nr_cycle.py` (match full/short,
  mismatch, mixed stale, no line, bad expected, file exits).

## 3. GNM smoke opt-in (reuses the real probe)
- Audit: the existing sequence is real — garlic arena
  alloc/map + CPU pattern readback, fence DCB from
  `gnm_gpu_probe` (`build_gpu_probe_fence_dcb`), post-flip
  hook submit, EOP label poll, enhance self-test dispatch
  (SetCsShader + DispatchDirect + EOP fence) with CPU
  readback verify. No new GPU work was added.
- New exact-token opt-in `/data/GoldHEN/
  ps4_neural_engine_gnm_smoke.txt` (`PNE_GNM_SMOKE_V1`,
  `gnm_smoke.h`) authorizes the dispatch/readback stage
  (previously only the gpu_display opt-in did). It never
  authorizes display-buffer dispatch.
- Verdict log `gnm_smoke qualified=%d blocker=%s opt_in=%d
  alloc=%d map=%d cpu_rw=%d dispatch_submit=%d fence_label=%d
  readback_mismatches=%u pixels=%u`; opt-in-absent and fence
  timeout also log `qualified=0` with the named blocker.
- Device-pending: smoke has not run on console.

## 4. Pacing: measured-frame degrade, never disable
- Merged with 0.28 (#205) in 0.29: the two conflicted --
  0.28 draws the WHOLE cache-ready menu+bubble this flip
  (estimates/pending/deadline/latch diagnostic, opaque
  degrade, no retry gate); item 4 originally drew a
  pacing-sized slice only. Slice-only would regress the
  0.28 first-Up+X whole-menu fix, so 0.29 keeps whole
  draw and pacing sizes the DEGRADE budget: half the
  measured frame interval (`frame_interval_us`), capped
  by the 16 ms draw budget and deadline headroom. A
  calibrated estimate over that budget -- including a
  poisoned 311 ms model -- draws the whole panel opaque
  (paired stores); `menu_slice_px`/`menu_slice_est_us`
  remain pacing evidence of the band that would fit.
- `pne_overlay_menu_budget_blown` is a signal only: the
  measured whole blit recalibrates the cost model (poison
  self-heals) and the next decision degrades opaque.
  It never latches `menu_cpu_disabled`, never slices.
- Regression tests (`tests/test_overlay_budget.cpp`):
  poisoned estimate + pending=0 + blown deadline + latch
  still draws whole+opaque; pacing threshold at a 20 ms
  measured frame degrades where 33.3 ms does not;
  recalibration clears the degrade.
- Device-pending: menu/bubble on-screen proof still Deniz's.

## Proven vs pending
Proven on host: unit/contract tests + CI for this PR.
Pending on device: adapter_qualified=1 in klog, gnm_smoke
qualified=1, whole menu/bubble draw on screen, verify_deploy
against a real capture of the deployed build.
