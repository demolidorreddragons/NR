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
RGBA8 CPU staging buffer (host-tested). No evidenced device
raster path exists in the plugin (only `NotifyStatic`);
blitting staging into the title frame depends on stage 8's
qualified adapter. Text labels need a device font path.

## 7. GNM backend — register construction done host-side
`gnm_cs_backend` (host, fail-closed, tested) parses each
embedded `.sb` register block (rsrc1/2, threadgroup, slot
table) and builds the exact `GnmCsStageRegisters` dword image
for `sceGnmSetCsShader` (pgmlo = addr>>8, hi must be 0),
the user-data write for the indirect resource table
(PTR_INDIRECTRESOURCETABLE slot, startregister 2 ->
COMPUTE_USER_DATA_2, 32-bit address) and the
`sceGnmDispatchDirect` thread counts + cmdbuf budget
(41 dwords/stage). Evidence: pinned opengnm headers +
driver_generic.c + drawcommandbuffer.c; validated against
all 19 real `.sb` blobs. Still blocked: fence/scratch
semantics, GPU allocation/coherency and command-buffer
submission from the plugin — no dispatch is issued yet.

## 8. God of War Ragnarök adapter — device checklist
Per `docs/TITLE_PROFILE_GOD_OF_WAR_RAGNAROK.md`: observe
title ID, install/version, Pro mode, internal/output
geometry, dynamic-resolution range, checkerboard state/phase,
frame pacing. Then render-target identification, GPU->CPU
readback + fence + coherency, staging copy into the
framebuffer contract. GPU addresses are never CPU pointers.

## 9. Calibration — device checklist
Measure scheduler cost per budget unit and tile budget on
the Pro with the observe-only build; zero calibration keeps
plain flip. Only then stage 10 (Deniz confirmation) and
stage 11 (in-game observe-only, then neural via toggle).
