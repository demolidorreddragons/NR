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
        load = s[s.index("plugin_load("):s.index("plugin_unload(")]
        for name in TOKENS:
            self.assertIn(name, load)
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
        self.assertIn("config loaded entries=%u bytes=%u", s)
        self.assertIn("config absent, universal default", s)
    def test_audit_doc_lists_components(self):
        d = (ROOT/"docs/NEXT_VERSION_AUDIT.md").read_text()
        for name in DOC_NAMES:
            self.assertIn(name, d)
if __name__ == "__main__":
    unittest.main()
