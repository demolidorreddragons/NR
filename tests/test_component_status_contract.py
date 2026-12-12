import pathlib, unittest
ROOT = pathlib.Path(__file__).resolve().parents[1]
class ComponentStatus(unittest.TestCase):
    def test_every_component_logs_at_load(self):
        s = (ROOT/"platform/ps4/goldhen/plugin/main.c").read_text()
        self.assertIn("component_status", s)
        for name in ["bubble=","pixels=","shader_gpu=","dlszika=",
                     "fg=","export=","menu=","flicker=","deploy=","pm4="]:
            self.assertIn(name, s)
    def test_audit_doc_lists_components(self):
        d = (ROOT/"docs/NEXT_VERSION_AUDIT.md").read_text()
        for name in ["Bubble","Pixels","GPU shader","DLSZIKA","FG",
                     "Export","Deploy","Menu","Flicker","PM4"]:
            self.assertIn(name, d)
if __name__ == "__main__":
    unittest.main()
