import subprocess, sys, unittest
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import check_final_objectives_gate as gate

class Gate(unittest.TestCase):
    def test_parse_blockers(self):
        src = 'kCededDispatchBlockerNames[] = {"a_b", "c_d"};'
        self.assertEqual(gate.ceded_blockers(src), ["a_b", "c_d"])
    def test_unparseable_fails_closed(self):
        self.assertIsNone(gate.ceded_blockers("nothing"))
    def test_current_state_fails(self):
        # Ceded blockers open + no device evidence: must not pass.
        r = subprocess.run([sys.executable, str(ROOT/"tools/check_final_objectives_gate.py")],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 1)
        self.assertIn("FINAL_OBJECTIVES_GATE FAIL", r.stdout)
if __name__ == "__main__":
    unittest.main()
