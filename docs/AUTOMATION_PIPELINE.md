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
- Screenshot/launch implemented in #214, host-proven only.
- #205/#206/#209/#210/#214 merged into main (2ed1986); PR #215
  (4 items) rebased onto it as 0.29, awaiting Deniz merge.

## 4 items (2026-12-15, PR #215 as 0.29, pending Deniz)
Adapter-qualified gate/log, verify_deploy klog build-hash
(fail-closed), GNM smoke opt-in reusing the real probe, and
measured-frame pacing degrade-never-disable: see
`docs/NR_4ITEMS.md`. Host-proven only; no merge/install/
transfer without Deniz.
## Launch game + internal screenshot (2026-12-15, this change)
- Launch (app route first, no third-party payload): `nr_cycle.py launch
  CUSA34384` dry-runs; `--execute` + `NR_AUTOMATION_CONFIRM=launch`
  FTP-writes `NR_LAUNCH_V1 <TITLE>` to
  `/data/GoldHEN/nr_launch_request.txt`. On open, before the menu, the
  NR app consumes (unlinks) the request and launches the title via
  runtime-resolved `sceSystemServiceLaunchApp` (fallback
  `sceLncUtilLaunchApp`) from libSceSystemService, 24-byte PS4
  `LncAppParam`, foreground user via libSceUserService. No new direct
  eboot import. Failure logs `launch title=… rc=…` to the install log
  and opens the menu (fail-closed). NOT device-proven: a sandboxed app
  may be refused by LNC IPC; first console proof reads that rc line.
  Someone still opens the NR app once (RPI installs, it cannot launch);
  Control4Free remains the remote-input reserve for Up+X.
- Screenshot (internal): `nr_cycle.py screenshot` dry-runs; execute +
  confirm FTP-writes `NR_SCREENSHOT_V1` to
  `/data/GoldHEN/nr_screenshot_request.txt`. Plugin input thread polls
  (~50 ms), consumes it, arms the flip thread (overlay stays off);
  flip thread copies the displayed surface raw once; writer thread
  dumps `/data/GoldHEN/nr_screenshot.raw` then `.meta` (meta last =
  whole dump). Host pulls both via FTP and de-tiles to BMP
  (`raw_to_bmp`, offset math mirrors `display_overlay.cpp`, base vs
  Neo by smoothness score, linear identity). `convert` does the same
  offline. Unqualified format/tiling/geometry captures nothing.
  NOT device-proven yet; proves what the plugin buffer holds, not the
  whole system screen.
- Tests: `tests/test_launch_screenshot.cpp` (request parse, param
  size, surface qualification) + `tools/tests/test_launch_screenshot.py`
  (dry-run gates, BMP roundtrip, offset origins, meta parse).

## RPI install HTTP 500 (2026-12-15) — diagnóstico e correção

Run nr-dev-cycle #2: transferência FTP/readback e uninstall OK;
`POST /api/install` respondeu HTTP 500 e o traceback descartou o
corpo. Payload conferido contra a doc do NextGen
(AldySan/ps4_remote_pkg_installer_nextgen docs/API.md): o formato
legacy `{"type":"direct","packages":[url]}` está correto; HTTP 500
= falha de validação/parâmetro com `{"status":"fail","error":...}`,
BGFT retorna 200 com error_code. Defeitos nossos encontrados:
(1) `post()` levantava HTTPError e perdia a mensagem do servidor;
(2) o servidor do pkg usava SimpleHTTPRequestHandler, que ignora
Range (sempre 200 corpo inteiro) apesar do comentário "Range-
capable" — BGFT/RPI buscam header/peças com Range. Correção:
servidor com Range 206/Content-Range/HEAD e log de requests
(mostra se o PS4 alcançou o runner — firewall vs payload),
preflight da URL servida (206 + magic \x7fCNT) antes do POST,
corpo do erro e `/api/v2/logs` impressos em falha. Sem repetir
install até esta correção mergear e o dry-run passar.

## RPI header download / disco cheio (2026-12-15, rodada 2)

Evidência: RPI "unable download header", nenhuma request chegou ao
servidor do runner, storage com 0B livres em /data, sceHttp
0x80431068. Duas causas: (1) disco cheio — pkgs DLSZIKA acumulados
em /data/pkg e /data/pkg/old; (2) PS4 não alcançou o servidor HTTP
do runner na porta 18080 (firewall de entrada do Windows / IP do
runner). Correção: comando `cleanup` (FTP, só pkgs NR superseded,
preserva terceiros e o pkg atual, dry-run por padrão) rodando no
ciclo antes da transferência; passo do workflow cria regra
NR-RPI-18080 (inbound TCP 18080, perfil Private; avisa se faltar
admin) e loga o IP do runner; falha de install sem nenhuma request
nomeia firewall/IP no hint. Sem retry de install até cleanup +
firewall provados no log do ciclo.
