# Next version audit — component checklist

Transfer rule (Deniz, 2026-12-12): every component present in
the transferred version, and every component logs in the test.

| Component | In main f9cda8c | Expected klog | Missing before transfer |
|---|---|---|---|
| Bubble (simple) | yes, PR #138/#141 | `bubble_gate ready`, `bubble_drawn ... draw_delay_us= draw_us=`, `overlay_diag` | screen proof round/not deformed |
| Pixels | yes, proven on device | `pixels_probe cur_ok=1 prev_ok=1` | nothing |
| GPU shader | yes, PR #133/#139 | `gpu_enhance_encode_probe`, `gpu_enhance_selftest ... mismatches=0`, `descriptor_proof qualified=1` | device self-test |
| DLSZIKA | loader+transition, PR #144/#145 | `component_status ... dlszika=loader_only_dispatch_off`, `neural_fg_gate`, `boundary_vectors` | graph op/order proof, dispatch, export on console |
| FG | substitute+synthesis pipeline, PR #140/#148, opt-ins off | `component_status ... fg=substitute_synthesis_opt_in_off_raw_copy_proof_only`, `fg_substitute_opt_in=`, `fg_synthesis`, `fg_substitute_submit`, `fg_pending_phase` | real synthesis within budget on console, presentation proof; raw copy never counts as generated/FPS |
| Export | verify thread + staging | `export_verify ... verified=` | staged file on console (staging roots fix) |
| Deploy | head-pinned, PR #143 | workflow `BUILD_HEAD_SHA == MAIN_HEAD_SHA` | nothing |
| Menu/config | config read in plugin; menu pkg separate | `config loaded entries=` / `config absent` | menu installed + visual proof |
| Flicker | no load toast | `component_status ... flicker=no_load_toast`, `plugin_load entered` | visual retest on new build |

`component_status` is logged at every plugin load so no
component can be silently absent from a klog capture.
| PM4 | candidate encoder/validator, submit off | `component_status ... pm4=encoder_validator_gated_submit_off`, `pm4_direct candidate_dwords=` | driver-encode comparison + scratch submit proof |
