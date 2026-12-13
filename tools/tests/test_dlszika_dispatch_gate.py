import sys, unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.dlszika_dispatch_gate import main
class LegacyGate(unittest.TestCase):
    def test_delegates_to_own_neural(self):
        self.assertEqual(main(), 0)
if __name__ == "__main__":
    unittest.main()
