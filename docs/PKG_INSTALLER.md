# PS4 PKG installer

PKG 006 is a full base-application installer (not a patch) intended for a jailbroken PS4. It carries APP_VER/VERSION 01.02 and a freshly built eboot containing the corrected byte-stream PRX copier. This is deliberate: the audited console installation was an older `CATEGORY=gd`, `APP_VER=1.00` base, not the `gde` PKG 002 that patch 003 targeted. Install it through GoldHEN/Debug Package Installer, then launch **PS4 Neural Engine Installer** once.

The installer:
1. Copies `/app0/ps4_neural_engine.prx` to `/data/GoldHEN/plugins/ps4_neural_engine.prx` using a temporary file.
2. Verifies the copied PRX by reading both files back and comparing every byte; it does not trust PS4 `stat`/`fstat` size metadata. Interrupted reads (`EINTR`) are retried, and short reads are accumulated independently on each stream before byte comparison.
3. Creates or updates `/data/GoldHEN/plugins.ini`, preserving existing content and adding the PRX path under the exact `[default]` section.
4. Writes `/data/GoldHEN/ps4_neural_engine_install.log` with the result for FTP diagnostics. This file can distinguish a successful installer exit from a failure before the PRX copy or loader registration.

After a successful install, restart GoldHEN or reboot so the loader can attempt to load the PRX. The GoldHEN Plugin Loader option must be enabled in GoldHEN settings.

This package currently installs the diagnostics/capture scaffold only. It does not provide a neural inference runtime or a generic game framebuffer adapter. A successful package build or file copy is not proof that the PRX loads or that neural rendering works on hardware.


For troubleshooting, the installer log records the failing operation and the platform `errno` value (for example, source lookup/open, temporary destination creation, write, verification, or final rename). Capture the log after the latest launch attempt; older log contents do not describe a newer attempt.

## Current console identity correction — 2026-11-23

The opening paragraph above is historical and no longer describes the installed console state. A read-only FTP audit and pinned OrbisPkgTool inspection now prove:
- Installed PNEU00001 app.pkg is 6,619,136 bytes, SHA-256 2fcaf679766fefbed4bc60cc31beb0227b8bfefd4eb8070160f65a402be747e9.
- The app.json-referenced /user/data/pkg/PS4-Neural-Engine-015.pkg is byte-identical to the installed app.pkg.
- Independent SFO: TITLE_ID PNEU00001, APP_VER/VERSION 01.10, CATEGORY gde, CONTENT_ID IV0000-PNEU00001_00-PS4NEURALENG0000; package validation PASS.
- The staged candidate /data/pkg/PS4-Neural-Engine-015-7609b5d2b536.pkg is a different FULL BASE package with the same APP_VER 01.10, SHA-256 7609b5d2b53628bd0a22c85c31ac72df2ae36d9047c9a4908ad24ff2f8fc5548. It is not a patch or version upgrade.
- PKG006 is FULL BASE APP_VER 01.02 and is older than the installed 01.10 app. Do not install PKG006 or the same-version PKG015 candidate over the existing app; either operation risks replacing existing app data.

The packaged PRX hash 1e4531711a0768cfeb29f1d6f66b9541cf087b141eda7a05fed755d12507866c differs from the current GoldHEN plugin PRX readback hash 1481214d21aa5c826f9d51ae8cd55759e625c2b9ca7159dd9578ea632661d8e7. The PRX FTP LIST/GET size mismatch and installer errno=78 identity conflict remain unresolved. Do not replace or activate the plugin until the file identity and loader lifecycle are qualified.

RPI TCP 12800 refused the read-only probe. BGFT/AppInstUtil remains unqualified because pinned source headers disagree on 32-bit versus 64-bit size/progress fields. No remote GoldHEN restart API is qualified. The instruction above to restart GoldHEN or reboot is not a remote protocol or proof of automation; do not invent a command.

Until a genuine associated patch with a higher APP_VER is built and independently validated, preserve the installed 01.10 app and do not install another full-base package.
## Menu PKG qualification — 2026-12-12 (host only, not deployed)

The menu app (`installer/menu_app.cpp`) ships inside the same
installer eboot: launching the app installs/verifies the PRX,
then opens only the configuration menu. Host qualification
added on top of the identity correction above:

- `tools/build_pkg.sh` now defaults to APP_VER/VERSION 01.11
  and PKG number 016, and refuses to build APP_VERSION <= 01.10
  (the audited installed app), so the menu PKG can never be a
  downgrade or same-version full-base overwrite. CI
  (`ps4-prx.yml`) hashes PRX/PKG into `SHA256SUMS.txt`; compare
  the console readback hash against that file after install.
- PRX install keeps the existing verified copy: byte-for-byte
  read-back, FNV fingerprint, previous PRX kept as `.pne-bak`
  and restored on installed-hash mismatch; result in
  `/data/GoldHEN/ps4_neural_engine_install.log`, now including
  the appended `menu exit code=` line.
- Menu runs append to `/data/GoldHEN/ps4_neural_engine_menu.log`
  (`menu entered`, `menu config absent/loaded/corrupt...`,
  `menu config saved entries= bytes= fnv= backup=`,
  `menu exit code=`). Config save is tmp+fsync+rename, keeps
  the previous config as `ps4_neural_engine_config.txt.pne-bak`,
  read-back-verifies the FNV fingerprint, and rolls back to
  the backup on rename/verify failure.
- The plugin proves the other half in klog on toggle ON:
  `config loaded entries= bytes= path=` (or `config absent,
  universal default` / `config corrupt...`).

Still unproven: this PKG has not been installed on the console
and the menu has no visual proof. Per Deniz (2026-12-12),
nothing is deployed until every component is present and
logging and he is notified; he tests after that.

## Menu-first PKG 017 — 2026-12-13 (host only, not deployed)

PKG 016/APP_VER 01.11 was never installed, but its version is
claimed by those bytes: PKG 017 defaults to APP_VER/VERSION
01.12 and the build refuses APP_VERSION <= 01.11. The app is
now menu-first: a successful install writes
`/data/GoldHEN/ps4_neural_engine_pkg_installed.txt` (bundled
PRX fingerprint); later launches with that marker, the PRX
present and the loader registered open only the configuration
menu and never overwrite the installed PRX (a newer
FTP-deployed PRX survives a menu visit). A copy/registration
failure still opens the menu and keeps the failure in the
install log/exit code. Every menu exit logs
`menu exit code=<n> stage=<stage>`. On toggle ON the plugin
logs `config loaded entries= bytes= fnv=` with the same
fingerprint the menu logged on save; absent/corrupt/oversize
config resets to the universal default instead of keeping a
stale earlier profile. Still unproven on console: no install,
no visual menu proof, no transfer without Deniz asking first.

## Menu/config deep fix PKG 018 — 2026-12-13 (host only, not deployed)

PKG 017/APP_VER 01.12 was never installed, but its version is
claimed by those bytes: PKG 018 defaults to APP_VER/VERSION
01.13 and the build refuses APP_VERSION <= 01.12. Fixes over
017, all host-tested, none proven on console yet:

- One shared FNV-1a 64 fingerprint (`installer/fnv1a64.h`)
  for the install marker, the menu config save log and the
  plugin config read log, with the published offset basis
  (the pre-018 truncated offset made every fingerprint
  nonstandard). Old markers intentionally stop matching, so
  the first 018 launch reinstalls once and rewrites the
  marker; compare menu `fnv=` vs klog `config loaded fnv=`
  to prove the plugin read the exact saved bytes.
- `plugins.ini` is planned before the PRX copy
  (`installer/plugins_ini.h`): an unreadable/oversize ini
  fails with the installed PRX untouched instead of after a
  downgrade copy. The plan guarantees the `[default]` PRX
  entry AND `[settings] show_load_notification=true`
  (without it GoldHEN shows no load notification), preserves
  every other byte, handles duplicate sections/comments/
  CRLF/long lines, keeps the previous ini as `.pne-bak`, and
  read-back-verifies with rollback.
- Marker + PRX present but ini incomplete now repairs the
  ini only (`configure only` in the install log) instead of
  recopying the bundled PRX over a possibly newer deployed
  one. Installed-PRX presence is an existence check, so an
  unreadable-but-present PRX is never treated as missing.
  Marker write failure is surfaced (exit 5), not silent.
- Menu: a failed config save restores the last persisted
  store and blocks closing until a save lands; an existing
  but unreadable config is never overwritten without a
  backup, and a failed backup rename aborts the save. Reset
  removes the saved entry instead of persisting a copy of
  the universal default. The flip loop paces on the flip
  event (bounded wait), a stale pad handle is reopened, an
  implausible resolution fails closed, and repeated
  submit-flip failures exit 19 instead of hanging.
- Still unproven on console: no install, no visual menu
  proof, no transfer without Deniz asking first. The plugin
  stays independent of the GoldHEN overlay option (which
  Deniz keeps unchecked); nothing here depends on it.


## DLSZIKA experimental 0.18 (PKG 018) eboot import fix — host only

The installed PKG 018 / APP_VER 01.13 crashed before main on
the console (CE-34878-0; klog exception 0xa0020101
PRX_NOT_RESOLVED_FUNCTION; PNEU00001; no [PNE] log line).
Dumping the built `installer.elf` imports against a pre-menu
eboot (the last shape that launched) showed exactly 14 new
direct imports: `scePad*` x4, `sceUserService*` x2, libkernel
direct-memory/equeue x6, and
`sceKernelLoadStartModule`+`sceKernelDlsym`, plus DT_NEEDED
`libScePad.so`/`libSceUserService.so`. Static `-lc++` added
no new undefined symbols. The menu now resolves
Pad/UserService/direct-memory/equeue at runtime through the
two bootstrap calls (the existing VideoOut pattern), failing
closed with `menu exit code=9 stage=runtime_resolve` in the
menu log instead of crashing. `tools/build_pkg.sh` runs
`tools/check_eboot_imports.py` on the linked eboot and fails
the build on any direct import or DT_NEEDED module outside
the allowlist (pre-menu set + the two bootstrap calls).

User-facing name is now **DLSZIKA experimental 0.18**, tied
to PKG 018; the internal APP_VER/VERSION stays 01.13. Not
transferred or installed: console proof still requires
Deniz's go-ahead, then a launch showing the menu log's
`menu entered DLSZIKA experimental 0.18` line (or the
stage=9 resolve failure) instead of CE-34878-0.

## DLSZIKA experimental 0.19 (PKG 019) — host only

PKG 018 / APP_VER 01.13 is installed and crashed before main;
its version is claimed by those bytes. PKG 019 defaults to
APP_VER/VERSION 01.14, user-facing **DLSZIKA experimental
0.19**, and the build refuses APP_VERSION <= 01.13. It carries
the eboot unresolved-import fix from PR #186. Not transferred
or installed; proof expected after owner authorization:
app opens the menu without CE-34878-0 and logs
`menu entered DLSZIKA experimental 0.19 (PKG 019, APP_VER 01.14)`.

## DLSZIKA experimental 0.20 (PKG 020) — host only

PKG 019 / APP_VER 01.14 is claimed by its bytes, so the
package-file rename ships as a fresh bump: PKG 020 defaults
to APP_VER/VERSION 01.15, user-facing **DLSZIKA experimental
0.20**, and the build refuses APP_VERSION <= 01.14. The
package file is exactly `DLSZIKA-experimental-0.20.pkg`,
derived from PKG_BUILD_NUMBER in `tools/build_pkg.sh`; the
independent QA and staging workflows derive the same name
(QA report `PKG_FILE=`) and staging uses it verbatim in
`/data/pkg/`, failing closed if a different file already
holds that name. Not transferred or installed; proof
expected after owner authorization: app opens the menu
without CE-34878-0 and logs
`menu entered DLSZIKA experimental 0.20 (PKG 020, APP_VER 01.15)`.

## Exit crash fix + Carbon Pro themes — 2026-12-13 (host only)

PKG 019 opened the menu on console, but exiting crashed:
klog run 49156006239 shows signal 12 (SIGSYS),
ExceptionCode 12, reason 0xc, rip in libkernel_sys after
the menu ran. Returning from `main` reaches musl `_exit`,
which Orbis rejects with SIGSYS + coredump. The installer
now leaves through `sceSystemServiceLoadExec("exit", NULL)`
(resolved at runtime, no new direct eboot import; every
`main` return goes through `exit_app`, which logs
`app exit code=<n> via LoadExec exit` and waits for the
system to close the process instead of falling through to
`_exit`). Menu teardown also unregisters VideoOut buffers
before deleting the flip equeue and releases pad/direct
memory on close. Not yet proven on console.

Same change: menu themes. The THEMES row opens a submenu
with the 10 themes in Deniz's exact order (1 Apple Glass,
2 PS5 Clean, 3 Neon Jelly, 4 Carbon Pro -- the default,
5 Aurora, 6 Minimal White, 7 Cyber HUD, 8 Sunset,
9 Deep Lens, 10 GoldHEN Dark), live preview on up/down,
confirm saves, back discards. The theme persists in the
config store (format V8; V1-V6 configs open in Carbon Pro
and V7 theme values migrate to the nearest theme) and the
menu log records `menu theme=<n>` on entry (3 = Carbon
Pro). See docs/RENDER_CONFIG_MENU.md.

## Menu render + plugin load fix — 2026-12-13 (host only)

Device evidence (0.20): menu photo stretched full-screen,
washed checker background, misaligned values; in game
`ps4_neural_engine.prx VOP_ACCESS 0x8002000d`, Loaded 0
plugins, so Up+X/bubble/effects did nothing. Causes and
fixes, host-tested only, not transferred:

- Plugin PRX was copied `0644` (no +x); GoldHEN module load
  fails `VOP_ACCESS` EACCES. Installer now copies `0755`
  (runtime-resolved `fchmod`, umask-proof;
  no new direct eboot import) and repairs an already-installed
  PRX lacking +x on app open.
- Menu app registered the VideoOut full size instead of
  `paneWidth/paneHeight`, so the shell stretched the pane
  anisotropically; background alpha was 16, washing the
  panel. App now uses the pane size (logged
  `menu video full= pane= buffer=`) and an opaque backdrop.
- Menu is now the left-side dark opaque Carbon Pro card
  (header, EFFECTS master switch first row, label/value on
  one baseline, bars only on numeric rows, footer), bold
  bitmap font; config V9 persists `effects_enabled`
  (V8 loads ON). Effects OFF gates the enhance pass;
  menu/bubble keep working.
- Up+X in game opens the menu (bridge), D-pad/X/O navigate
  edge-triggered with post-combo latch, X saves through
  tmp+rename+readback FNV (`menu config saved ... 
  source=ingame`), O/CLOSE returns to the bubble, which
  now draws top-right. Panel blits through cached sorted
  spans into pending buffers only (`menu_drawn` log);
  buttons still reach the game (pad cannot be consumed).

## DLSZIKA experimental 0.21 (PKG 021) — host only

PKG 020 / APP_VER 01.15 is claimed by its bytes, so the
display/plugin fixes ship as a fresh bump: PKG 021 defaults
to APP_VER/VERSION 01.16, user-facing **DLSZIKA experimental
0.21**, and the build refuses APP_VERSION <= 01.15. The
package file is exactly `DLSZIKA-experimental-0.21.pkg`,
derived from PKG_BUILD_NUMBER; QA/staging derive the same
name. Not transferred or installed; proof expected only
after owner authorization: `Loaded 1 plug-in`, Up+X opens
the left dark opaque menu, bubble top-right, app menu not
stretched, Exit without CE-34878-0, and log
`menu entered DLSZIKA experimental 0.21 (PKG 021, APP_VER 01.16)`.
