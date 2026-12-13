import sys, unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.check_own_neural_gate import main
class OwnNeuralGate(unittest.TestCase):
    def test_real_tree_wired(self):
        self.assertEqual(main(), 0)
    def test_build_pkg_invokes_gate_without_ceded_dependency(self):
        text = (Path(__file__).resolve().parents[2] /
                "tools/build_pkg.sh").read_text()
        self.assertIn("check_own_neural_gate.py", text)
        self.assertNotIn("dlszika_dispatch_gate.py", text)
if __name__ == "__main__":
    unittest.main()
