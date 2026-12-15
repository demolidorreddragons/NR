import os, sys, tempfile, unittest
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "automation"))
import nr_cycle

class TestCycle(unittest.TestCase):
    def test_install_dry_run_never_posts(self):
        with tempfile.NamedTemporaryFile(suffix=".pkg", delete=False) as f:
            f.write(b"\x7fCNT" + b"\0" * 100); path = f.name
        r = nr_cycle.install(path, execute=False)
        self.assertTrue(r["dry_run"]); self.assertEqual(len(r["sha256"]), 64)
    def test_uninstall_dry_run(self):
        self.assertTrue(nr_cycle.uninstall(execute=False)["dry_run"])
    def test_confirm_gate(self):
        os.environ.pop("NR_AUTOMATION_CONFIRM", None)
        with self.assertRaises(SystemExit):
            nr_cycle.require_confirm("install")

class TestVerifyDeploy(unittest.TestCase):
    KLOG = ("plugin_load entered build=git-c169338abcd1\n"
            "component_status bubble=x build=git-c169338abcd1 source=load\n")
    def test_match_full_and_short(self):
        self.assertTrue(nr_cycle.verify_deploy(self.KLOG, "c169338abcd1" + "f"*28)[0])
        self.assertTrue(nr_cycle.verify_deploy(self.KLOG, "git-c169338abcd1")[0])
        self.assertTrue(nr_cycle.verify_deploy(self.KLOG, "c169338")[0])
    def test_mismatch_fails_closed(self):
        ok, reason, _ = nr_cycle.verify_deploy(self.KLOG, "deadbeefcafe")
        self.assertFalse(ok); self.assertIn("build_mismatch", reason)
    def test_stale_mixed_capture_fails_closed(self):
        mixed = self.KLOG + "plugin_load entered build=git-0123456789ab\n"
        self.assertFalse(nr_cycle.verify_deploy(mixed, "c169338abcd1")[0])
    def test_no_build_line_fails_closed(self):
        ok, reason, _ = nr_cycle.verify_deploy("overlay_diag written=0\n", "c169338abcd1")
        self.assertFalse(ok); self.assertEqual(reason, "no_build_line_in_klog")
    def test_bad_expected_fails_closed(self):
        for bad in ("", "xyz", "c16933", "git-"):
            self.assertFalse(nr_cycle.verify_deploy(self.KLOG, bad)[0], bad)
    def test_file_exit_codes(self):
        with tempfile.NamedTemporaryFile("w", suffix=".log", delete=False) as f:
            f.write(self.KLOG); path = f.name
        self.assertTrue(nr_cycle.verify_deploy_file(path, "c169338abcd1"))
        with self.assertRaises(SystemExit):
            nr_cycle.verify_deploy_file(path, "deadbeefcafe")

if __name__ == "__main__":
    unittest.main()
