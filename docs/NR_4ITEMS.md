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
- `overlay_budget.h`: a calibrated estimate over budget/
  deadline degrades the menu to a band slice sized to half
  the measured frame interval (`frame_interval_us` from the
  flip's measured frame time, capped by the 16 ms draw
  budget, deadline headroom and the slice pixel cap) with
  blocker `menu_degraded_slice_pacing`. The legacy
  `menu_cpu_disabled` latch is ignored and a blown measured
  blit no longer sets it: the measured slice recalibrates
  the cost model, so a poisoned estimate self-heals.
- Regression test: poisoned ~311 ms estimate at measured
  33.3 ms pacing draws a slice inside half the frame (even
  with the latch set), and recalibration restores whole menu.
- Device-pending: menu/bubble on-screen proof still Deniz's.

## Proven vs pending
Proven on host: unit/contract tests + CI for this PR.
Pending on device: adapter_qualified=1 in klog, gnm_smoke
qualified=1, menu slice/whole draw on screen, verify_deploy
against a real capture of the deployed build.
