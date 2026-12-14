import sys, unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.dlszika_dispatch_gate import main
from tools.check_own_neural_gate import main as own_main
class LegacyGate(unittest.TestCase):
    def test_delegates_to_own_neural(self):
        # Delegation means identical verdict: while the
        # embedded image_enhance blob is the stale pre-MLP
        # shader both refuse app generation (gate rule);
        # after the CI artifact refresh both pass.
        self.assertEqual(main(), own_main())
if __name__ == "__main__":
    unittest.main()
