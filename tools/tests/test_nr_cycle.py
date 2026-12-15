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

if __name__ == "__main__":
    unittest.main()
