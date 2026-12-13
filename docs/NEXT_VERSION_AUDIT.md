# Next version audit — component checklist

Transfer rule (Deniz, 2026-12-12): nothing is deployed until
every component is present in the transferred version and every
component logs in the test; Deniz tests only after that notice.
Base audited here: main `6ca9299` (PR #156) plus this branch.
`component_status` is logged at plugin load, on every toggle
change and throttled from the flip thread after the draw
(`source=load|toggle|flip`), with `flicker_guard` after the
load line: a load-only line predates every klog capture
(device 2026-12-12: no `component_status` in a 30 s capture). Host-green is not device proof:
the right column is what still needs the console.

| Component | State in code (honest) | Expected log | Missing before transfer |
|---|---|---|---|
| Bubble | simple bubble, sorted opaque-write blit into queued pending buffers (drawing currentBuffer tore against scanout: draw_us=85 yet deformed on a600648) | `component_status bubble=simple_pending_buffer_unproven_screen`, `bubble_gate ready`, `bubble_drawn ... draw_delay_us= draw_us=`, `overlay_diag` | screen proof: round, not deformed, FPS+temperature, `draw_us` < 1000 |
| Pixels | probe proven on device (`cur_ok=1 prev_ok=1`) | `pixels_probe cur_ok=1 prev_ok=1` | nothing (re-log in the transfer test) |
| GPU shader | yes, PR #133/#139 + exact-blocker path | `gpu_enhance_selftest ... blocker=`, `gpu_hook_submit arm_failed ... blocker=`, `gpu_enhance_set_encode_probe`, `gpu_enhance_encode_probe`, `gpu_enhance_selftest ... mismatches=0`, `descriptor_proof qualified=1 blocker=none` | device self-test mismatches=0 / descriptor qualified |
| DLSZIKA | graph106 wiring proven on host, dispatch gated off; staged pair verified in plugin | `dlszika=graph106_wiring_gated_dispatch_off`, `dlszika_export done verified=1 blocks=106`, `dlszika_export status`, `neural_fg_gate` | graph op/order proof, dispatch; staged-pair `verified=1` on console |
| FG | substitute+synthesis pipeline, PR #140/#148/#155, opt-ins off, stage/cost gate logged | `component_status ... fg=stage1_raw_copy_proof_stage2_synthesis_gated_cost_unproven`, `fg_stage stage1= stage2= cost_blocker=`, `fg_substitute_opt_in=`, `fg_synthesis`, `fg_substitute_submit`, `fg_pending_phase` | stage-1 executed proof, then stage-2 synthesis within half-interval budget on console (4K CPU over budget), presentation proof; raw copy never counts as generated/FPS |
| Export | verify thread at load: packed stage + DLSZIKA pair, separate verdicts | `export=verify_thread_packed_and_dlszika`, `export_verify begin/done verified=`, `dlszika_export begin/done/status verified=` | packed stage still missing on console; DLSZIKA pair `verified=1` |
| Menu | config app in installer eboot; install-once marker, later launches menu-only (never overwrites a newer deployed PRX), install failure still opens menu, every menu exit logs its stage; never installed/proven as this PKG | menu log `/data/GoldHEN/ps4_neural_engine_menu.log`: `menu entered`, `menu config ...`, `menu exit code=`; install log `menu exit code=` | PKG install + visual proof (opens on menu only) |
| Config | plugin reads store on toggle ON and logs `fnv=` matching the menu save; absent/corrupt/oversize resets to universal default (no stale profile); menu saves atomically with `.pne-bak` backup, read-back FNV verify, rollback on mismatch | klog `config loaded entries= bytes= fnv= path=` / `config absent, universal default entries=0`; menu log `menu config saved entries= bytes= fnv= backup=` | save in menu, then `config loaded` with same entries in game |
| Toggle | D-pad Up + Cross, plain press | `toggle=up_cross`, `overlay_toggle held= flags=` | retest on new build |
| Flicker | no load toast; registration-only hook; input dormant until registration; flip thread + config IO deferred. Toast/pad suspects ruled out on device; input-absent build had no flicker | `flicker=no_load_toast_input_dormant`, `flicker_guard load_toast=0 hooks=registration_only input=dormant_until_registration flip_thread=deferred config_io=deferred`, `plugin_load entered` | visual retest on new build (pre-menu, HDR transition) |
| Own-flip | gated, not executed as presentation | `own_flip=gated` | own-flip execution + pacing proof |
| Adaptive SR | host planning/scheduler only | `adaptive_sr=host_planning_only` | device execution behind qualified adapter |
| Installer | PKG 017, APP_VER 01.12 (strictly newer than installed 01.10 and PKG 016's claimed 01.11; build refuses downgrade/same-version); PRX copy byte/hash-verified with `.pne-bak` rollback; install + menu logs | `installer=pkg017_appver0112_newer_unproven`, install log `menu only; this PKG PRX was already installed` on later launches; install log `OK: PRX copied...` + `menu exit code=` | install proof + PRX hash readback vs artifact SHA256SUMS |
| Deploy | head-pinned artifact only | `deploy=head_pinned`, workflow `BUILD_HEAD_SHA == MAIN_HEAD_SHA` | nothing (do not deploy until Deniz's notice) |
| PM4 | candidate encoder/validator + driver comparison, submit off | `component_status ... pm4=encoder_validator_driver_compare_submit_off`, `pm4_direct candidate_dwords= submit=0 compare= regs= user_data_exact= fence_exact=` | device comparison verdict + scratch submit proof (submit still gated) |

## Bubble / pixels / export checklist (transfer test)

- [ ] `plugin_load entered` + `component_status` with every
      token above (`source=toggle`/`flip` in capture) +
      `flicker_guard` line.
- [ ] Bubble: `bubble_gate ready`, `bubble_drawn` with
      `draw_delay_us=`/`draw_us=`, and Deniz sees a round,
      undeformed bubble with FPS (temperature or `--`).
- [ ] Pixels: `pixels_probe cur_ok=1 prev_ok=1` in the same
      capture (already proven once; must re-log).
- [ ] Export: `dlszika_export done/status verified=1
      blocks=106` for the staged pair; packed
      `export_verify` verdict named separately.
- [ ] Menu/config: menu log shows entered/config/exit, a save
      logs `fnv=` + `backup=`, and in game the toggle logs
      `config loaded entries=` + the same `fnv=`; second app
      launch logs `menu only` and leaves the PRX untouched.
- [ ] Flicker: no pre-menu flicker on the new build.
