# NR plan, stages 2-9 (stage 1 green on PR #74, HEAD 3511ad2)

Nothing here installs/activates anything on the PS4. Device
steps are read-only checklists until Deniz confirms activation.

## 2. PRX build in CI + hashes — done in tree, pending CI run
`ps4-prx.yml` now also triggers on `pull_request` for plugin
paths (before: push-to-main/dispatch only, so PR #74 never
built the PRX) and emits `dist/hashes/SHA256SUMS.txt`
(PRX/ELF/PKG/ZIP) in the artifact. OpenOrbis v0.5.4 and
GoldHEN SDK stay pinned with verified toolchain hash.
Remaining: the CI run itself after push (workflow files need
Deniz's local push; the GitHub App has no `workflows` perm).

## 3. Installed PRX identity — device checklist (read-only)
Unresolved conflict (GET 317,216 B `1481214d…` vs LIST
224,128 B vs manifest `54e85951…`). Resolve only via the
Windows bridge runner preflight: fresh LIST/GETSIZE/GET of
active PRX, manifest, `.pne-tmp`, backups, `plugins.ini`,
installer log; preserve everything, no overwrite/delete.
Gate: build = installed-GET = manifest SHA-256, sizes agree.

## 4. Firmware/GoldHEN identity — device checklist (read-only)
14.02 / GoldHEN 2.4b18.14 are user-reported only. Qualify
from device-sourced evidence via the bridge runner; published
distribution hashes do not qualify. Confirm PluginLoader
enabled from allowlisted config booleans only.

## 5. Controller constants — wired, device validation pending
`ORBIS_PAD_BUTTON_RIGHT | ORBIS_PAD_BUTTON_OPTIONS` from
OpenOrbis `orbis/Pad.h` (same header as existing chords) now
feeds `pne_nr_runtime_combo_sample` in `main.c` (plain press,
fail-closed, notification on change). Pending: CI compile
against pinned Pad.h and on-device conflict check vs God of
War Ragnarök bindings (Options opens in-game menus).

## 6. Bubble/menu draw path — host raster done, blit pending
`fps_bubble_raster` draws the round top-left badge + FPS
digits and `render_menu_rasterize` draws the per-title menu
panel (17 rows, selection, pending value bars) into the same
RGBA8 CPU staging buffer (host-tested), now with a 3x5
bitmap font: menu rows carry text labels and the bubble an
FPS label when large enough. No evidenced device raster path
exists in the plugin (only `NotifyStatic`); blitting staging
into the title frame depends on stage 8's qualified adapter.
`gnm_device_layer` now plans the blit itself: row-wise
DMA_DATA CopyMemory packets (7 dwords per <=0x1ffffc-byte
chunk, CP_SYNC) into a linear frame; tiled/checkerboard
frames are rejected until stage 8 qualifies their layout.

## 7. GNM backend — register construction done host-side
`gnm_cs_backend` (host, fail-closed, tested) parses each
embedded `.sb` register block (rsrc1/2, threadgroup, slot
table) and builds the exact `GnmCsStageRegisters` dword image
for `sceGnmSetCsShader` (pgmlo = addr>>8, hi must be 0),
the user-data write for the indirect resource table
(PTR_INDIRECTRESOURCETABLE slot, startregister 2 ->
COMPUTE_USER_DATA_2, 32-bit address) and the
`sceGnmDispatchDirect` thread counts + cmdbuf budget
(38 dwords/stage: SetCsShader 25 + user-data 4 +
DispatchDirect 9). Evidence: pinned opengnm headers +
driver_generic.c + drawcommandbuffer.c; validated against
all 19 real `.sb` blobs. DispatchDirect is firmware-exact
9 dwords, not the generic backend's 12: device 2026-12-10/11
proved size 12 returns dispatch=-1 (set=0) while the Sony
ABI (shadPS4 HLE gnmdriver.cpp) requires size == 9. `gnm_device_layer` (host,
fail-closed, tested) adds the evidenced device plan: one
WC_GARLIC direct-memory arena (cmdbuf/code/table/staging/
fence, 2 MiB alignment, mapped VA as GPU address per the
OpenGNM hardware smoke test), CS_DONE EOP fence label the
CPU polls (6 dwords, data64), WaitMem/ACQUIRE budgets
(7 dwords), whole-frame submission budget for
sceGnmSubmitCommandBuffers + sceGnmSubmitDone, and the
DMA blit plan above. Scratch is resolved for the current
set: all 19 embedded `.sb` parse with `scratch_bytes == 0`
and SCRATCH_EN (RSRC2 bit 0) clear, and Mesa's pinned sources
state SCRATCH_EN=0 shaders allocate no scratch; there is no
scratch-base register before GFX11 and COMPUTE_TMPRING_SIZE
is size-only, so a future scratch-using shader stays blocked
(`gnm_submit_gate` sizes it, never programs it). The same
gate names the hook-submission blockers (reentrancy/thread
ownership, flip ordering, queue-full fallback, submits
allowed) with a single-flight guard and the invariant that
the title's buffers/flip args stay untouched; default is
observe-only. Still blocked: those device proofs and title
framebuffer identity/tiling. No dispatch is issued yet.
All of it is now linked into the PRX behind
`nr_runtime_bridge` (Makefile objects + embedded `.sb`
registry): `plugin_load` calls `pne_nr_runtime_prepare()`
(parse 19 register blocks, assess scratch, plan arena +
submission) and every flip records pacing observe-only;
menu state, overlay raster, blit plan, calibration samples
and the submit gate are reachable through the C ABI, all
fail-closed until device evidence sets arena base / submit
proofs / calibration. Behaviour on console is unchanged:
observe-only plain flip.

## 8. God of War Ragnarök adapter — device checklist
Per `docs/TITLE_PROFILE_GOD_OF_WAR_RAGNAROK.md`: observe
title ID, install/version, Pro mode, internal/output
geometry, dynamic-resolution range, checkerboard state/phase,
frame pacing. Then render-target identification, GPU->CPU
readback + fence + coherency, staging copy into the
framebuffer contract. GPU addresses are never CPU pointers.
Host side ready: `flip_pacing_calibration` derives pacing
p50/p95/max + buffer rotation from the hook's evidenced
timestamp/display-index metadata (fail-closed on short,
non-monotonic or stalled sessions), feeding the title
profile without assuming any framebuffer layout.

## 9. Calibration — device checklist
Measure scheduler cost per budget unit and tile budget on
the Pro with the observe-only build; zero calibration keeps
plain flip. Host side ready: `calibrate_cost` qualifies
fence-measured samples (>=8, per-unit spread <=4x,
conservative ceil) and `budget_units_for_frame` converts
p95-minus-reserve into scheduler units; unqualified stays
zero. Only then stage 10 (Deniz confirmation) and
stage 11 (in-game observe-only, then neural via toggle).
