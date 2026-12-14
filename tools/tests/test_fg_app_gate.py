import sys, unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.check_fg_app_gate import main
class FgGate(unittest.TestCase):
    def test_real_tree_wired(self):
        self.assertEqual(main(), 0)
    def test_build_pkg_invokes_gate(self):
        text = (Path(__file__).resolve().parents[2] /
                "tools/build_pkg.sh").read_text()
        self.assertIn("check_fg_app_gate.py", text)
if __name__ == "__main__":
    unittest.main()
