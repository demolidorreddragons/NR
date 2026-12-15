# NR automation pipeline (2026-12-15)

Rule (Deniz): every change requires a documentation update in git, same PR.
Rule: ask Deniz before every transfer/deploy/install; a yes covers one action.

## Done / proven
- RPI NextGen transferred to `/data/pkg/remote_pkg_installer.pkg` (readback
  SHA b5056590…), installed by Deniz, foreground, port 12800 answered
  `POST /api/is_exists` 200 (probe run 49536299096). No install by automation yet.
- klog capture workflow `nr-klog-read.yml` (TCP 3232, read-only, artifact).
- Stage transfer with FTP readback for DLSZIKA pkgs (existing chain).

## Built in this change
- `tools/automation/nr_cycle.py`: probe / install / uninstall / klog.
  Dry-run by default; mutating steps need `--execute` AND
  `NR_AUTOMATION_CONFIRM=install|uninstall`. Install serves exactly one pkg
  over a Range-capable HTTP server, POSTs `/api/install`, polls
  `/api/get_task_progress`, verifies with `/api/is_exists`.
  Uninstall POSTs `/api/uninstall_game` title PNEU00001, then verifies.
  API: legacy flatz endpoints, NextGen-compatible (legacy /api/install).
- `tools/tests/test_nr_cycle.py`: dry-run + confirm-gate tests.
- `.github/workflows/nr-dev-cycle.yml` (prepared; workflow files are uploaded
  via authenticated browser — connector lacks `workflows` permission):
  one dispatch = probe -> optional uninstall -> install exact pkg path ->
  verify is_exists -> klog capture -> artifact. Inputs default to dry-run;
  `confirm` input must literally be `install` to mutate.

## Remote input (researched, not installed)
Control4Free: GoldHEN payload, virtual DS4 via scePadVirtualDevice*,
TCP/UDP 4264, works on home + in game; needs GoldHEN >= v2.4b18.10,
PayLoader 9090 or AutoRun `/data/payloads/control4free.elf`.
Tested firmwares listed up to 13.52 — 14.02 unproven. Installing it is a
new third-party payload: only with Deniz authorization. Until then the
cycle stops before gameplay input; Deniz presses Up+X / screen proof.

## Screenshot (plan)
Internal plugin capture first: framebuffer already mapped; dump BMP/PNG to
/data and FTP-fetch in the cycle (no new homebrew). Not implemented yet —
needs plugin change + version bump, separate PR. Alternatives: Remote Play
(chiaki), HDMI capture card.

## Runner service (instructions, Deniz present)
Runner currently runs interactively (`C:\actions-runner\run.cmd`).
As service: admin PowerShell in C:\actions-runner:
`.\config.cmd --runasservice` (needs fresh registration token from
GitHub Settings > Actions > Runners; run as Deniz account, not SYSTEM,
so LAN/FTP paths keep working). Verify service Automatic + Listening.
Do not change while a cycle is queued.

## Blockers
- Workflow upload needs authenticated browser (connector 403 on workflows).
- Control4Free on FW 14.02 unproven; payload install needs authorization.
- Screenshot internal capture not implemented.
- Merge queue (#205 0.28, #206, #209, #210) waits Deniz; automation first.

## 4 items (2026-12-15, PR pending Deniz)
Adapter-qualified gate/log, verify_deploy klog build-hash
(fail-closed), GNM smoke opt-in reusing the real probe, and
measured-frame pacing degrade-never-disable: see
`docs/NR_4ITEMS.md`. Host-proven only; no merge/install/
transfer without Deniz.
