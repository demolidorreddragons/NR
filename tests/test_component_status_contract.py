import pathlib, unittest
ROOT = pathlib.Path(__file__).resolve().parents[1]
# Every component must name itself once at plugin load with an
# honest state (Deniz: all components present and logging).
TOKENS = ["bubble=","pixels=","shader_gpu=","dlszika=","fg=",
          "export=","menu=","config=","toggle=","flicker=",
          "own_flip=","adaptive_sr=","installer=","deploy=","pm4="]
DOC_NAMES = ["Bubble","Pixels","GPU shader","DLSZIKA","FG",
             "Export","Menu","Config","Toggle","Flicker",
             "Own-flip","Adaptive SR","Installer","Deploy","PM4"]
class ComponentStatus(unittest.TestCase):
    def test_every_component_logs_at_load(self):
        s = (ROOT/"platform/ps4/goldhen/plugin/main.c").read_text()
        # Exactly one component_status line: a duplicate broke
        # the PRX build once (a3e1760); never again.
        self.assertEqual(s.count("component_status bubble="), 1)
        for name in TOKENS:
            self.assertIn(name, s)
        # Re-logged beyond load: a load-only line predates
        # every klog capture (device 2026-12-12 capture had
        # no component_status at all).
        for source in ['log_component_status("load")',
                       'log_component_status("toggle")',
                       'log_component_status("flip")']:
            self.assertIn(source, s)
        # DLSZIKA staged-pair verdict is its own log, never
        # conflated with the packed export_verify.
        for token in ["dlszika_export begin blocks=%u",
                      "dlszika_export done verified=%d",
                      "dlszika_export status state=2",
                      "dlszika_export_verified=%d"]:
            self.assertIn(token, s)
    def test_flicker_guard_logs_at_load(self):
        s = (ROOT/"platform/ps4/goldhen/plugin/main.c").read_text()
        load = s[s.index("plugin_load("):s.index("plugin_unload(")]
        self.assertIn("flicker_guard load_toast=0", load)
        self.assertIn("hooks=registration_only", load)
        self.assertIn("input=dormant_until_registration", load)
        # Only failure toasts may exist in plugin_load.
        for line in load.splitlines():
            if "NotifyStatic" in line:
                self.assertIn("load failed", line)
    def test_config_proof_log(self):
        s = (ROOT/"platform/ps4/goldhen/plugin/main.c").read_text()
        self.assertIn("config loaded entries=%u bytes=%u fnv=%016llx", s)
        self.assertIn("config absent, universal default entries=0", s)
        # Absent/corrupt resets to universal default; a stale
        # earlier profile must not survive the config file.
        self.assertIn("pne_nr_runtime_reset_config()", s)
        self.assertNotIn("keeping current profile", s)
    def test_proof_paths_log_exact_blockers(self):
        s = (ROOT/"platform/ps4/goldhen/plugin/main.c").read_text()
        # Shader self-test: prepare/encode/descriptor blockers
        # named in klog, never a bare skipped/qualified=0.
        for token in ["gpu_enhance_selftest skipped=gate",
                      "blocker=%s arena_hi=",
                      "gpu_selftest_arena_not_low",
                      "pne_gpu_enhance_encode_blocker",
                      "descriptor_proof qualified=%d blocker=%s",
                      # PM4 candidate compared vs driver DCB on
                      # every arm, submit stays 0.
                      "pm4_direct_compare_log(dcb)",
                      "dcb_valid=%d",
                      "dcb_blocker=%s",
                      "driver_extra=%u",
                      "submit=0 compare=%s",
                      # FG stage1/stage2/cost always logged.
                      "fg_stage stage1=%s stage2=%s",
                      "cost_blocker=%s",
                      "may_present_generated=%d"]:
            self.assertIn(token, s)
    def test_fg_evaluation_decoupled_from_bubble_and_export(self):
        s = (ROOT/"platform/ps4/goldhen/plugin/main.c").read_text()
        # FG opt-ins are read in the bubble-not-ready branch and
        # an opted-in FG stage falls through instead of the old
        # unconditional continue that made the arm unreachable.
        not_ready = s[s.index("if (!ready) {"):]
        not_ready = not_ready[:not_ready.index("Draw into the queued")]
        self.assertIn("fg_refresh_opt_ins(", not_ready)
        self.assertIn("fg_stage stage1=unproven", not_ready)
        self.assertIn("pne_fg_evaluation_allowed(", not_ready)
        # The FG block is not gated on the export verdict; only
        # boundary load + neural dispatch wait for it.
        self.assertNotIn("if (atomic_load(&g_export_state) == 2) {\n   // Terminal", s)
        self.assertIn("const int export_done =", s)
        self.assertIn("if (export_done && boundary_state == 0)", s)
        self.assertIn("fg_cost_calibration calibrated=%d", s)
        self.assertIn("presented=0", s)
        # Pair identity from submit history, layout/decision
        # evidence named in fg_stage.
        self.assertIn("pne_fg_submit_history_pair(", s)
        self.assertIn("pne_nr_runtime_fg_layout_probe(", s)
        self.assertIn("pne_fg_decision_blocker(", s)
        self.assertIn("decision=%s pair=%s", s)
        # Opt-ins resolve per refresh (menu Off disarms, no
        # latch), a published arm is cancelled on opt-out at
        # the hook, calibration burns attempts only when it
        # measured, FG evidence resets per generation, a
        # stale surface re-preps instead of latching, and the
        # midpoint attempt logs its exact circular blocker
        # instead of synthesizing on hardcoded-zero evidence
        # and latching (menu x2 arms synthesis+own-flip).
        self.assertIn("pne_fg_opt_ins_resolve(", s)
        self.assertIn("fg_substitute_opt_in_missing", s)
        self.assertIn("pne_fg_calibration_attempt_counts(", s)
        self.assertIn("fg_evidence_generation != disp.generation", s)
        self.assertIn("own_flip_surface stale_generation", s)
        self.assertIn("fg_synthesis_own_flip_unproven", s)
        self.assertNotIn("own_flip abort reason=fg_synthesis_blocked", s)
    def test_component_status_states_are_current_and_honest(self):
        s = (ROOT/"platform/ps4/goldhen/plugin/main.c").read_text()
        # Bubble: round was proven on device (77532b8) but
        # small/illegible; the readable default size (PR
        # #171) is NOT screen-proven yet. Neither the old
        # blanket "unproven_screen" nor a readable claim.
        self.assertIn("bubble=round_proven_77532b8_", s)
        self.assertIn("readable_default_size_unproven_screen", s)
        self.assertNotIn("simple_pending_buffer_", s)
        # Shader: DCB-stream/CRC/PM4-compare hardening
        # (#169/#172) is host proof; mismatches=0 and
        # descriptor qualified still need the console.
        self.assertIn("mismatches_qualified_unproven_device", s)
        # FG: queued-pair coherence is the evidence path
        # (not a hardcoded pixels_coherent=0), and no
        # generated frame has presented.
        self.assertIn("queued_pair_coherence_", s)
        self.assertIn("pne_fg_pair_coherence_blocker(", s)
        self.assertIn("fg_synthesis_pair_changed_during_synthesis", s)
        self.assertNotIn("pixels_coherent stays 0", s)
        self.assertIn("no_present_unproven", s)
        # DLSZIKA dispatch stays off in the status line.
        self.assertIn("dlszika=own_mlp_visible_path_ceded_optional", s)
        # Wiring numbers are host-derived from the pinned
        # manifest, never a device measurement, and re-logged
        # with component_status (load/toggle/flip): exactly
        # one definition, inside log_component_status, labeled
        # host_pinned_manifest=1 with the source. A load-only
        # line predates every klog capture.
        self.assertEqual(s.count("dlszika_wiring blocks=106"), 1)
        self.assertIn("host_pinned_manifest=1", s)
        fn = s[s.index("static void log_component_status"):]
        fn = fn[:fn.index("\n}\n")]
        self.assertIn("dlszika_wiring blocks=106", fn)
        self.assertIn("source=%s", fn)
        # Live gate inputs in component_status: packed
        # export (the actual neural gate input) is named
        # separately from the DLSZIKA pair, descriptor/fence
        # are live atomics, FG opt-ins are mirrored, and
        # the absent executor / invisible enhance say so.
        for token in ["packed_export_verified=%d",
                      "packed_export_state=%d",
                      "descriptor_qualified=%d",
                      "gpu_fence_proven=%d",
                      "neural_executor=own_mlp_gpu_display_default",
                      "enhance_visible=device_proof_pending",
                      "fg_opt_ins=own_flip:%d,synthesis:%d,substitute:%d",
                      "atomic_store(&g_fg_substitute_opt_in"]:
            self.assertIn(token, s)
        # Neural blocker is named even on the default
        # bubble-not-ready/no-opt-in path (previously the
        # continue skipped dispatch evaluation silently),
        # and while the export hash is still pending.
        self.assertIn("dispatch_evaluated=0", s)
        self.assertIn("reason=bubble_not_ready_no_fg_opt_in", s)
        self.assertIn("blocker=export_verify_pending", s)
        self.assertIn("executor=absent_log_only", s)
        # Semantics log is the proof verdict, not the raw
        # boundary-file blocker (which can print "none"
        # while semantics is still incomplete).
        self.assertIn("pne_semantics_proof_blocker(&sproof)", s)
        # gpu_enhance blockers are named, not a bare number;
        # descriptor+hook_submit are evidence-fed and the
        # display submit exact blocker stays named.
        self.assertIn("blocker_names=%s", s)
        self.assertIn('"display_descriptor"', s)
        self.assertIn('"hook_submit"', s)
        self.assertIn("display_submit_order_unproven", s)
        self.assertIn("gpu_display_submit_after_flip(", s)
        self.assertIn(
            "pne_nr_runtime_gpu_enhance_selftest_report(", s)
        self.assertNotIn("visible=0_selftest_own_surface_only", s)
        # Menu/config remain unproven on console. The pad
        # detours crashed the title on 0.22 (thunk prologues);
        # 0.23 uses a menu-scoped GOT-slot hook (active only
        # while the menu is open, fail-closed to poll-only),
        # still unproven on device: no suppression claimed.
        self.assertIn("menu=in_game_left_panel_", s)
        self.assertIn(
            "pad_got_hook_menu_scoped_unproven_device", s)
        self.assertIn("pad_hooks active=0 menu_closed", s)
        self.assertIn("pad_hooks active=1 slots=", s)
        self.assertIn("game_sees_all_input", s)
        self.assertIn("config=read_on_toggle_fnv1a64_reset_default_unproven", s)
    def test_audit_doc_lists_components(self):
        d = (ROOT/"docs/NEXT_VERSION_AUDIT.md").read_text()
        for name in DOC_NAMES:
            self.assertIn(name, d)
        # Audit must not go stale again: no old base, no
        # blanket bubble-unproven, and the transfer
        # checklist names every remaining device proof.
        self.assertNotIn("6ca9299", d)
        self.assertNotIn("simple_pending_buffer_unproven_screen", d)
        for token in ["diameter_px=155", "mismatches=0",
                      "qualified=1", "dcb_valid=1",
                      "pixels_coherent=", "coherence=",
                      "fg_synthesis_pixels_unproven",
                      "may_present_generated",
                      "verified=1", "dispatch",
                      "fnv=", "menu only",
                      "GoldHEN overlay"]:
            self.assertIn(token, d)
if __name__ == "__main__":
    unittest.main()
