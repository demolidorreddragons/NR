import shutil, sys, tempfile, unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.check_fg_app_gate import CHECKS, main

ROOT = Path(__file__).resolve().parents[2]


def copy_tree(dst):
    for rel in CHECKS:
        target = dst / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / rel, target)


class FgGate(unittest.TestCase):
    def test_real_tree_wired(self):
        self.assertEqual(main(), 0)

    def test_build_pkg_invokes_gate(self):
        text = (ROOT / "tools/build_pkg.sh").read_text()
        self.assertIn("check_fg_app_gate.py", text)

    def test_comment_only_wiring_fails(self):
        # Bare tokens in comments used to satisfy the gate
        # after the actual wiring was deleted.
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            copy_tree(root)
            main_c = root / "platform/ps4/goldhen/plugin/main.c"
            main_c.write_text(
                "// pne_fg_opt_ins_resolve( fg_refresh_opt_ins( "
                "fg_opt_ins source=config "
                "pne_nr_runtime_fg_calibrate_cost( "
                "pne_nr_runtime_fg_synthesize( "
                "fg.synthesized && fg.may_present_generated "
                "content_synthesized = 1 "
                "pne_fg_substitute_may_present_generated(\n")
            self.assertEqual(main(root), 1)

    def test_neural_failure_removed_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            copy_tree(root)
            bridge = (root / "platform/ps4/goldhen/plugin/"
                      "nr_runtime_bridge.cpp")
            bridge.write_text(
                bridge.read_text().replace(
                    "fg_own_neural_failed", "fg_neural_ok"))
            self.assertEqual(main(root), 1)


if __name__ == "__main__":
    unittest.main()
