# Hardware qualification plan (prepared, not executed)

Nothing here installs, replaces or activates anything on the PS4.
Every step stays observe-only/flip puro until its gate is proven
with device evidence and Deniz confirms activation. Evidence
manifests are checked by `tools/validate_hardware_evidence.py`
(fail-closed; test: `tests/test_hardware_evidence.py`).

## Evidence already in the repo (2026-11-23 snapshots)

- Firmware 14.02 / GoldHEN 2.4b18.14 (GamerHack distribution):
  user-reported only; installed payload hash never read from the
  device. Published distribution hashes are not device readback
  (`docs/PS4_CONTROL_PLANE_AUTOMATION.md`).
- PRX identity conflict, unresolved: active-path FTP GET
  317,216 B / `1481214d…`, FTP LIST 224,128 B, release manifest
  expects `54e85951…` (= `.pne-tmp`/`.pne-backup.001`), PKG015
  embedded PRX `1e453171…`, PKG006/`.pne-backup` `7561da3d…`.
  Installer log has historical errno=17/78 entries; cause unknown.
- `plugins.ini` registers the PRX under `[default]` and
  PluginLoader is enabled — registration text only, not proof of
  load/execution. Current PRX is a diagnostics/capture scaffold:
  flip hook records timing/display-buffer metadata, no GNM
  backend, no title adapter, no framebuffer access
  (`platform/ps4/goldhen/plugin/main.c`, README).
- Read-only route exists: Windows bridge runner
  `[self-hosted, Windows, X64, ps4-lan]`, FTP LIST/GETSIZE/GET on
  allowlisted NR paths (`docs/PS4_WINDOWS_BRIDGE.md`). No
  BinLoader probe, no invented restart/activation command.

## Qualification sequence (each gate blocks the next)

1. **PRX identity (read-only).** Fresh preflight snapshot via the
   bridge runner: GET + GETSIZE + LIST for active PRX, manifest,
   `.pne-tmp`, backups, `plugins.ini`, installer log. Resolve why
   LIST size != GET size and which binary the loader would load.
   Preserve all files; no overwrite/restore/delete. Gate: build,
   installed-GET and manifest SHA-256 identical and sizes agree
   (`prx_identity_conflict`/`prx_size_conflict` clear).
2. **Loader/firmware identity (read-only).** Device-sourced
   firmware version and GoldHEN payload identity; user-reported
   or host-page values do not qualify. Confirm PluginLoader
   enabled from config fingerprint (allowlisted booleans only).
3. **Load observation.** Only after 1–2 and Deniz's explicit
   confirmation: observe whether the qualified PRX loads
   (notification/log/klog evidence), scaffold in observe-only.
   Rollback = restore prior registration/file byte-for-byte from
   the preserved snapshot; never same-version FULL BASE PKG.
4. **GNM backend.** Does not exist. Requires evidenced GNM
   compute submission path (headers/ABI from pinned sources, not
   invented): descriptor setup for the 19 embedded `.sb`, fence
   semantics, scratch/LDS limits from the manifest. Host contract
   already fail-closed (`plugin_runtime_contract`); backend plugs
   in behind it, calibrated costs only after measured timings.
5. **Per-title adapter.** One title at a time. First title,
   selected by Deniz (2026-12-08): God of War Ragnarök —
   profile and read-only observation checklist (title ID,
   install/version, Pro mode, internal/output geometry,
   dynamic-resolution range, checkerboard state/phase, frame
   pacing in gameplay) in
   `docs/TITLE_PROFILE_GOD_OF_WAR_RAGNAROK.md`; nothing about
   the title is asserted before device observation, and the
   evidence validator blocks on `title_profile_unqualified`
   until the profile is qualified. Then: render-target
   identification, GPU->CPU readback + fence + cache coherency
   qualified on that title, staging copy described to the
   framebuffer adapter contract. No generic framebuffer claim;
   GPU addresses never dereferenced as CPU pointers. Neural
   on/off is a controller-combo toggle (D-pad Right + Options,
   plain press, chosen by Deniz; validate against the title's
   bindings on device): OFF/observe-only at boot, press-to-enable only
   with all gates green, immediate OFF = plain flip +
   temporal-cache flush (`neural_toggle` host contract).
6. **Activation.** Only with gates 1–5 green in the evidence
   validator (`neural_allowed`) plus Deniz's explicit
   confirmation; any regression returns to flip puro.

## First title (answered)

Deniz chose God of War Ragnarök (2026-12-08). Installed state
on the Pro is still to be confirmed by device inventory, not
assumed; see the title profile doc above.
