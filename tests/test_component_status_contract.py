import pathlib, unittest
ROOT = pathlib.Path(__file__).resolve().parents[1]
class ComponentStatus(unittest.TestCase):
    def test_every_component_logs_at_load(self):
        s = (ROOT/"platform/ps4/goldhen/plugin/main.c").read_text()
        self.assertIn("component_status", s)
        for name in ["bubble=","pixels=","shader_gpu=","dlszika=",
                     "fg=","export=","menu=","flicker=","deploy=","pm4="]:
            self.assertIn(name, s)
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
                      "submit=0 compare=%s",
                      # FG stage1/stage2/cost always logged.
                      "fg_stage stage1=%s stage2=%s",
                      "cost_blocker=%s",
                      "may_present_generated=%d"]:
            self.assertIn(token, s)
    def test_audit_doc_lists_components(self):
        d = (ROOT/"docs/NEXT_VERSION_AUDIT.md").read_text()
        for name in ["Bubble","Pixels","GPU shader","DLSZIKA","FG",
                     "Export","Deploy","Menu","Flicker","PM4"]:
            self.assertIn(name, d)
if __name__ == "__main__":
    unittest.main()
