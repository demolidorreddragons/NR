# Next version audit — component checklist

Transfer rule (Deniz, 2026-12-12/13): nothing is transferred
to the console without asking Deniz first, and only after
every component is present in the transferred version and
every component logs in the test. The plugin is independent
of the GoldHEN overlay option (unchecked in Deniz's
settings); no proof below may rely on that overlay.
Base audited here: main `8fe2090` (PR #181) plus the
shader/FG coherence-proof change, including
bubble readable size (#171), shader DCB/CRC/PM4 compare
(#169/#172), FG presentation deep (#170/#174), menu/config
fingerprint (#173), QA/installed inspection (#175/#176) and
DLSZIKA evidence derivation (#177). Deep host audit
2026-12-13 on `8fe2090`: full suite 63/63 plus 16 Python
contract tests green; the same suite under ASan/UBSan found
one real defect — the DLSZIKA attention reference test
fixture was undersized for `[seq][c]=[2][2]` (q/out had 2
floats, not 4), an out-of-bounds read/write plain host-green
could not see. Fixed with both output rows checked;
dispatch remains gated and no device claim changes.
`component_status` is logged at plugin load, on every toggle
change and throttled from the flip thread after the draw
(`source=load|toggle|flip`), with `flicker_guard` after the
load line: a load-only line predates every klog capture
(device 2026-12-12: no `component_status` in a 30 s capture).
Host-green is not device proof: the right column is what
still needs the console. Status tokens must say exactly
that — proven, unproven, or gated — never more.

| Component | State in code (honest) | Expected log | Missing before transfer |
|---|---|---|---|
| Bubble | round proven on device build `77532b8`, but small/illegible (d=77 at 2160p); readable default size merged (#171, d=155 at 2160p, larger font), not yet screen-proven; sorted blit into queued pending buffers | `component_status bubble=round_proven_77532b8_small_readable_default_size_unproven_screen`, `bubble_gate ready`, `bubble_drawn ... diameter_px= frame_height_px= draw_delay_us= draw_us=`, `overlay_diag` | screen proof of the larger bubble: round, legible FPS+temperature, `diameter_px=155` at 2160p (77 at 1080p), `draw_us` < 1000 |
| Pixels | probe proven on device (`cur_ok=1 prev_ok=1`) | `pixels_probe cur_ok=1 prev_ok=1` | nothing (re-log in the transfer test) |
| GPU shader | encode/DCB-stream/CRC/PM4-compare hardened on host (#169/#172) plus final-register DCB validation (last-write NUM_THREAD/PGM/RSRC/USER_DATA equality, predicated packets and SH-window escapes refused); PM4 submit stays off; descriptor/hook_submit blockers are evidence-fed (exact self-test report clears them, plan can reach ready=1) and the display dispatch is wired (per-buffer staged DCB slots, queued-target post-flip submit, once-per-cycle, single-flight) behind its exact-token opt-in; no device self-test verdict yet | `gpu_enhance ready=0 blocker_names=... visible=0_display_submit_order_unproven_opt_in_only`, `gpu_display_enhance staged=1 ... blocker=display_submit_order_unproven_opt_in_only`, `gpu_display_enhance label=1 submitted= label_seen= skipped_in_flight=`, `gpu_enhance_encode ... dcb_valid=1 dcb_blocker=none`, `gpu_enhance_selftest ... label=1 pixels=4096 mismatches=0`, `descriptor_proof qualified=1 blocker=none`, `pm4_direct ... submit=0 compare= driver_extra=` | device run showing `dcb_valid=1`, `mismatches=0`, `qualified=1`, `gpu_enhance ready=1 blocker_names=none`, then opt-in display proof (`gpu_display_enhance staged=1`, `label=1`, visible enhance without flicker/compounding) before the opt-in is dropped; if `compare=pm4_compare_driver_extra_packet`, the logged `disp=` packet must be reproduced before any PM4 submit |
| DLSZIKA | graph106 wiring + framing/block70/transition derivation on host (#177); staged pair `verified=1` on console; dispatch gated off | `dlszika=graph106_wiring_gated_dispatch_off`, live `packed_export_verified=/packed_export_state=/descriptor_qualified=/gpu_fence_proven=/fg_opt_ins=` in `component_status`, `neural_executor=absent_authorized_log_only` (authorized verdict has no executor consumer), `neural_fg_gate ... dispatch_evaluated=0 reason=bubble_not_ready_no_fg_opt_in` on the default path, `neural_fg_dispatch authorized=0 blocker=export_verify_pending` while hashing, `dlszika_wiring blocks=106 resolved=311 unresolved=0 weight_refs=153 block_refs=1 dispatch=0 host_pinned_manifest=1 source=toggle|flip` (host-derived, not a device measurement), `dlszika_export done verified=1 blocks=106`, `dlszika_export status`, `neural_fg_gate` | graph op/order proof before dispatch is ever enabled; re-log `verified=1` with dispatch still off |
| FG | stage-1 substitute + stage-2 synthesis pipeline (#170/#174): submit-history pair, de-tile/re-tile, layout/decision evidence, queued-pair coherence proof (`fg_pair_coherence.h`: pair still queued pending>=2, gpu_pending=0, presented probe coherent, tile checksums stable across synthesis; previously pixels_coherent was hardcoded 0, a dead gate), opt-ins from menu x2/auto or exact-token files (Off disarms, incl. a published arm; midpoint synthesis is circular on the one-shot proof attempt and logs `fg_synthesis_own_flip_unproven` with raw-copy proof content instead of latching); no generated frame has presented | `component_status ... fg=stage1_substitute_submit_history_pair_stage2_detile_layout_decision_cost_queued_pair_coherence_no_present_unproven`, `fg_stage stage1= stage2= layout= decision= pair= pixels_coherent= coherence= pending= gpu_pending=`, `fg_cost_calibration calibrated=`, `fg_substitute_submit ... may_present_generated=` | device run where the queued-pair proof closes (`pixels_coherent=1 coherence=none pending>=2 gpu_pending=0`; otherwise `pixels_coherent=0` with the exact `coherence=fg_pair_coherence_*` blocker and synthesis blocked as `fg_synthesis_pixels_unproven`), calibration within half-interval budget at 4K, then stage-1 DONE and a presented generated frame; raw copy never counts as generated/FPS |
| Export | verify thread at load: packed stage + DLSZIKA pair, separate verdicts | `export=verify_thread_packed_and_dlszika`, `export_verify begin/done verified=`, `dlszika_export begin/done/status verified=` | packed stage verdict on console; DLSZIKA pair `verified=1` re-logged |
| Menu | config app in installer eboot (#173): install-once marker, configure-only repair, later launches menu-only (never overwrites a newer deployed PRX), failed save blocks closing, each row shows its value as text (mode/FG/FPS names, percents) with resolution-scaled font; not proven as this PKG on console | menu log `/data/GoldHEN/ps4_neural_engine_menu.log`: `menu entered`, `menu config ...`, `menu exit code=`; second launch logs `menu only` | PKG install + visual proof (opens on menu only, second launch leaves PRX untouched) |
| Config | shared FNV-1a 64 fingerprint (#173); plugin reads store on toggle ON and logs `fnv=` matching the menu save; absent/corrupt/oversize resets to universal default (no stale profile); menu saves with `.pne-bak` backup, read-back verify, rollback on mismatch | klog `config loaded entries= bytes= fnv= path=` / `config absent, universal default entries=0`; menu log `menu config saved entries= bytes= fnv= backup=` | save in menu, then `config loaded` in game with the same `entries=` and `fnv=` |
| Toggle | D-pad Up + Cross, plain press | `toggle=up_cross`, `overlay_toggle held= flags=` | retest on new build |
| Flicker | no load toast; registration-only hook; input dormant until registration; flip thread + config IO deferred | `flicker=no_load_toast_input_dormant`, `flicker_guard load_toast=0 hooks=registration_only input=dormant_until_registration flip_thread=deferred config_io=deferred`, `plugin_load entered` | visual retest on new build (pre-menu, HDR transition) |
| Own-flip | gated, not executed as presentation | `own_flip=gated` | own-flip execution + pacing proof |
| Adaptive SR | host planning/scheduler only | `adaptive_sr=host_planning_only` | device execution behind qualified adapter |
| Installer | PKG 021, APP_VER 01.16, file `DLSZIKA-experimental-0.21.pkg` (strictly newer than PKG 020 01.15; build refuses downgrade/same-version); PRX copy byte/hash-verified with `.pne-bak` rollback; plugins.ini planned before PRX copy, `[settings] show_load_notification=true` guaranteed | `installer=pkg021_appver0116_newer_unproven`, install log `menu only; this PKG PRX was already installed` on later launches; install log `OK: PRX copied...` + `menu exit code=` | install proof + PRX hash readback vs artifact SHA256SUMS |
| Deploy | head-pinned artifact only; QA/installed inspection derive the package from the exact build revision (#175/#176) | `deploy=head_pinned`, workflow `BUILD_HEAD_SHA == MAIN_HEAD_SHA` | nothing (do not deploy/transfer until Deniz approves) |
| PM4 | candidate encoder/validator + driver comparison, submit off | `component_status ... pm4=encoder_validator_driver_compare_submit_off`, `pm4_direct candidate_dwords= submit=0 compare= regs= user_data_exact= fence_exact= driver_extra=` | device comparison verdict + scratch submit proof (submit still gated) |

## Transfer-test checklist (one console run, after Deniz approves)

- [ ] `plugin_load entered` + `component_status` with every
      token above (`source=toggle`/`flip` in capture) +
      `flicker_guard` line. No GoldHEN overlay involved.
- [ ] Bubble: `bubble_gate ready`, `bubble_drawn` with
      `diameter_px=155 frame_height_px=2160` (or 77/1080),
      `draw_delay_us=`/`draw_us=`, and Deniz sees a round,
      legible bubble with FPS and temperature (or `--`).
- [ ] Pixels: `pixels_probe cur_ok=1 prev_ok=1` in the same
      capture (already proven once; must re-log).
- [ ] Shader: `dcb_valid=1`, `gpu_enhance_selftest ...
      mismatches=0`, `descriptor_proof qualified=1
      blocker=none`, `pm4_direct ... submit=0 compare=`
      with `driver_extra=` named if nonzero.
- [ ] DLSZIKA/export: `dlszika_export done/status
      verified=1 blocks=106`, dispatch still off; packed
      `export_verify` verdict named separately.
- [ ] FG: `fg_stage` with `layout= decision= pair=
      pixels_coherent= coherence= pending= gpu_pending=`
      and the exact stage-2 blocker (`pixels_coherent=1
      coherence=none` only when the queued-pair proof
      closes on device; otherwise the named
      `fg_pair_coherence_*` blocker),
      `fg_cost_calibration` verdict, and
      `may_present_generated` only ever 1 for a real
      generated presentation, never for raw copy.
- [ ] Menu/config: menu log shows entered/config/exit, a
      save logs `fnv=` + `backup=`, in game the toggle logs
      `config loaded entries=` + the same `fnv=`; second
      app launch logs `menu only` and leaves the PRX
      untouched.
- [ ] Flicker: no pre-menu flicker on the new build.

## DLSZIKA experimental 0.22 (PKG 022, APP_VER 01.17) — host audit

Device 0.21 log (`menu_drawn written=941124 draw_us~6.8ms`,
bubble gate `index_identity_unproven window=27/30`, config
saved 73 B then `config corrupt` same FNV, DLSZIKA
`dispatch=0`, FG `authorized=0`, shader `ready=0`) fixes:

- Pad: `scePadRead`/`scePadReadState` detours suppress the
  title's input while the menu is open (neutral sample latch
  on close; Up+X stripped from the title); poll 8 ms,
  auto-repeat, lock-free menu-open mirror. Fail-closed to
  0.21 observe-only if hooks do not resolve; log
  `pad_hooks read= read_state=`, `pad_suppressed=` counter.
- Menu+bubble together: Carbon Pro panel left (960x1440 at
  2160p, font scale 3), simple bubble top-right same flip;
  redraw only on change per buffer (`redraw_skips=` log);
  identity match accepts exact or 1-buffer lag inside the
  registration (>=95% of 30, >=2 indices, zero failures
  unchanged; out-of-registration never matches).
- Config: in-game save no longer writes the trailing NUL
  (72 B); parser accepts exactly one trailing NUL, recovering
  the 73 B file already on the console. Tray app: Default +
  Per-game tabs (L1/R1), same Carbon Pro panel, per-title-id
  profiles (base-36 packed title_key, store V9, <=64);
  in-game plugin still uses the universal key until a
  title-id source is evidenced on device.
- Multiplier = neural relevance (Deniz): 1x applies neural
  at native scale with weight 1:1 vs base, 2x doubles
  relevance (2:1) ... 10x is 10:1;
  `out=(base+m*neural)/(1+m)`, neural share 500/667/909
  permille at 1x/2x/10x. `SrScale::x1` added; cost factor
  1 at 1x. Effective multiplier above saved still fails
  closed to plain flip.
- FG opt-ins now wired to the menu: Frame Gen x2/auto arms
  synthesis+substitute (x2 also own-flip), exact-token files
  remain a test override; cadence/surface/calibrated-cost/
  coherence gates still decide presentation. 4K synthesis
  cost must still calibrate on console within budget.
  Gate-closure audit (host): effective opt-ins recompute
  every refresh so menu Off disarms (a published substitute
  arm is cancelled at the hook, not presented); calibration
  burns a bounded attempt only when it measured
  (pre-measurement layout/scratch/clock blockers retry --
  layout scoring every 15th flip previously burned all 8
  attempts first); FG evidence (cost/layout/attempts)
  resets per registration generation and a stale generated
  surface re-preps (bounded) instead of latching FG for the
  load, with stage-1 re-arm in the new generation; the
  midpoint attempt no longer synthesizes on hardcoded-zero
  evidence and latches under menu x2 -- it submits the
  labelled raw-copy proof and logs the exact circular
  blocker `fg_synthesis_own_flip_unproven`. Remaining FG
  blockers are device evidence only: stage-1 DONE,
  queued-pair coherence (`pending>=2 gpu_pending=0`),
  console-calibrated cost within half interval (expected
  over budget for CPU synthesis at 3840x2160), then a
  presented synthesized frame. App generation stays gated
  on this audit: no PKG is generated from a tree with a
  dead FG gate.
- DLSZIKA CPU executor kernels landed
  (`dlszika_executor`: Conv/Linear/LayerNorm/Attention/leaky-ReLU/
  add/relevance blend, host-tested). Dispatch of the ceded
  graph remains gated: boundary vectors missing, attrs empty
  106/106 — activating would invent semantics. Derivation
  audit (manifest/weights/framing only) proves topo/ops/IO/
  framing arithmetic but no executor call: exact blockers in
  `ceded_dispatch_blocker_names()` (activation wiring/shapes,
  attrs, weight internal order, record framing payload,
  pre/post, boundary vectors). Per Deniz's gate rule,
  `tools/build_pkg.sh` now runs
  `tools/dlszika_dispatch_gate.py` before staging and refuses
  PKG generation naming every blocker, no bypass, until the
  semantics are evidenced and cleared in `ceded_neural.cpp`.
  GPU enhance descriptor/hook_submit blockers are
  evidence-fed and the self-test -> display path is wired
  host-side (raw-surface descriptor/user-data/groups,
  simulator bit-exact over pitch x padded height, queued
  target, once-per-cycle, single-flight); exact remaining
  blocker `display_submit_order_unproven` keeps the
  display submit opt-in only, and
  `tools/check_shader_visible_gate.py` in `build_pkg.sh`
  refuses app generation if the path regresses to a
  structural dead-end or claims visibility unproven.
  `component_status` logs live gate inputs/blocker names.
  NOT ready to claim neural/FG/shader visible on console
  until device proof (dispatch, presented generated frame,
  mismatches=0) is captured.
- Host proof: targeted suites green (render_config_menu,
  adaptive_sr_scheduler, neural_dispatch_plan,
  stage_sequence, nr_runtime_bridge, pad_suppress,
  fps_bubble_raster, display_overlay, flip_status_probe,
  menu_input), tools/tests 102 OK, component-status and
  eboot-allowlist contracts PASS. Full build stops only at
  pre-existing missing `orbis/libkernel.h` targets; built
  ctest executables pass. PRX/device proof pending CI +
  Deniz authorization before any transfer.
- Semantics discovery without boundary vectors/audited export:
  `tools/dlszika_semantics_discovery.py` + manual read-only runner
  workflow derive only structural evidence (payload shift via
  exact zero pads, f16 finiteness, E4M3 NaN rate, framing-gap
  names, DLL keyword string counts; DLL never loaded, no weights
  uploaded). It cannot clear activation wiring/shapes, attrs,
  internal order, pre/post or boundary vectors, so dispatch and
  app generation stay gated. Not yet run on the runner; no merge,
  no transfer. Tracked `.pyc` artifacts removed from the index.
- FG app gate: `tools/check_fg_app_gate.py` is invoked by `build_pkg.sh`; while the audit records no presented generated frame it refuses app generation naming stage-1/coherence/cost/presentation blockers.

### Own DLSZIKA neural pivot (ceded graph optional)

- Ceded semantics remain unproven (7 blockers) and are no
  longer a dependency or app-generation gate. The visible
  path is the project's own fixed-weight residual MLP
  (`dlszika_own_neural`: 3 -> 6 integer leaky-ReLU -> 3), mirrored
  bit-exact in CPU reference, host simulator, and
  `image_enhance.comp`; multiplier relevance is
  `(base+m*neural)/(1+m)` (500/667/909 permille at
  1x/2x/10x), packed into push-constant bits without
  changing the evidenced DCB/USER_SGPR shape.
- GPU display dispatch is default-on with EFFECTS (queued
  buffer behind scanout, once per cycle, single-flight,
  descriptor/hook evidence still required same load).
  `component_status` logs
  `neural_executor=own_mlp_gpu_display_default`,
  `ceded_graph=optional_unproven_not_dependency`, and
  `enhance_visible=device_proof_pending` — no console
  visibility claim before the authorized device run.
- FG synthesized/calibration frames run the same own MLP
  before re-tile/presentation; failure blocks synthesis by
  name (`fg_own_neural_failed`). Menu remains Carbon Pro
  partial transparency (panel alpha 210, selected 235),
  left in-game panel, bubble top-right, Default/Per-game
  tray tabs.
- App gates now check implementation completeness
  (`check_own_neural_gate.py`, shader/FG gates); device
  proof (self-test mismatches=0, display label/submitted,
  presented generated frame, menu/bubble on screen) is the
  next step only after Deniz authorizes merge/transfer.
