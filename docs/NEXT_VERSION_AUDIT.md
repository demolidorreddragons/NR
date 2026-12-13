# Next version audit — component checklist

Transfer rule (Deniz, 2026-12-12): nothing is deployed until
every component is present in the transferred version and every
component logs in the test; Deniz tests only after that notice.
Base audited here: main `6ca9299` (PR #156) plus this branch.
`component_status` is logged once at every plugin load, with
`flicker_guard` right after it, so no component can be silently
absent from a klog capture. Host-green is not device proof:
the right column is what still needs the console.

| Component | State in code (honest) | Expected log | Missing before transfer |
|---|---|---|---|
| Bubble | simple bubble code, write gated by bubble gate | `component_status bubble=simple_code_unproven_screen`, `bubble_gate ready`, `bubble_drawn ... draw_delay_us= draw_us=`, `overlay_diag` | screen proof: round, not deformed, FPS+temperature |
| Pixels | probe proven on device (`cur_ok=1 prev_ok=1`) | `pixels_probe cur_ok=1 prev_ok=1` | nothing (re-log in the transfer test) |
| GPU shader | self-test gated (fence/arena/descriptor proofs) | `gpu_enhance_encode_probe`, `gpu_enhance_selftest ... mismatches=0`, `descriptor_proof qualified=1` | device self-test pass |
| DLSZIKA | graph106 plan proven on host, dispatch gated off | `dlszika=graph106_plan_gated_dispatch_off`, `neural_fg_gate`, `boundary_vectors` | graph op/order proof, dispatch, export on console |
| FG | substitute+synthesis pipeline, opt-ins off; raw copy is proof only, never generated/FPS | `fg=substitute_synthesis_opt_in_off_raw_copy_proof_only`, `fg_substitute_opt_in=`, `fg_synthesis`, `fg_substitute_submit`, `fg_pending_phase` | real synthesis within budget + presentation proof on console |
| Export | verify thread at load; staging roots fixed host-side | `export=verify_thread_staging_fixed_unproven_console`, `export_verify begin/done verified=` | staged file present + `verified=1` on console |
| Menu | config app in installer eboot; never installed/proven as this PKG | menu log `/data/GoldHEN/ps4_neural_engine_menu.log`: `menu entered`, `menu config ...`, `menu exit code=`; install log `menu exit code=` | PKG install + visual proof (opens on menu only) |
| Config | plugin reads store on toggle ON; menu saves atomically with `.pne-bak` backup, read-back FNV verify, rollback on mismatch | klog `config loaded entries= bytes= path=` / `config absent, universal default`; menu log `menu config saved entries= bytes= fnv= backup=` | save in menu, then `config loaded` with same entries in game |
| Toggle | D-pad Up + Cross, plain press | `toggle=up_cross`, `overlay_toggle held= flags=` | retest on new build |
| Flicker | no load toast; registration-only hook; input dormant until registration; flip thread + config IO deferred. Toast/pad suspects ruled out on device; input-absent build had no flicker | `flicker=no_load_toast_input_dormant`, `flicker_guard load_toast=0 hooks=registration_only input=dormant_until_registration flip_thread=deferred config_io=deferred`, `plugin_load entered` | visual retest on new build (pre-menu, HDR transition) |
| Own-flip | gated, not executed as presentation | `own_flip=gated` | own-flip execution + pacing proof |
| Adaptive SR | host planning/scheduler only | `adaptive_sr=host_planning_only` | device execution behind qualified adapter |
| Installer | PKG 016, APP_VER 01.11 (strictly newer than installed 01.10; build refuses downgrade/same-version); PRX copy byte/hash-verified with `.pne-bak` rollback; install + menu logs | `installer=pkg_newer_than_installed_unproven`; install log `OK: PRX copied...` + `menu exit code=` | install proof + PRX hash readback vs artifact SHA256SUMS |
| Deploy | head-pinned artifact only | `deploy=head_pinned`, workflow `BUILD_HEAD_SHA == MAIN_HEAD_SHA` | nothing (do not deploy until Deniz's notice) |
| PM4 | candidate encoder/validator, submit off | `pm4=encoder_validator_gated_submit_off`, `pm4_direct candidate_dwords=` | driver-encode comparison + scratch submit proof |

## Bubble / pixels / export checklist (transfer test)

- [ ] `plugin_load entered` + single `component_status` line
      with every token above + `flicker_guard` line.
- [ ] Bubble: `bubble_gate ready`, `bubble_drawn` with
      `draw_delay_us=`/`draw_us=`, and Deniz sees a round,
      undeformed bubble with FPS (temperature or `--`).
- [ ] Pixels: `pixels_probe cur_ok=1 prev_ok=1` in the same
      capture (already proven once; must re-log).
- [ ] Export: staged file on console, `export_verify done
      verified=1` (not `missing`/`failed`).
- [ ] Menu/config: menu log shows entered/config/exit, a save
      logs `fnv=` + `backup=`, and in game the toggle logs
      `config loaded entries=` matching the saved entries.
- [ ] Flicker: no pre-menu flicker on the new build.
