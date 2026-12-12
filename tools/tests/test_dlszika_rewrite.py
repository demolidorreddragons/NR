"""DLSZIKA rewrite/inputs/quant host test (synthetic fixtures only).

Compiles and runs tests/test_dlszika_rewrite.cpp so the existing
host-tests CI (unittest discover in tools/tests) proves the C++
equivalence and measured-quantization checks without a CMake edit.
"""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


class DlszikaRewriteTest(unittest.TestCase):
    def test_cpp_equivalence_and_measured_quant(self):
        cxx = shutil.which("g++") or shutil.which("c++")
        self.assertIsNotNone(cxx, "C++ compiler required, not optional")
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "test_dlszika_rewrite"
            build = subprocess.run(
                [cxx, "-std=c++17", "-O2", "-Wall", "-Wextra",
                 "-I", str(ROOT / "platform/ps4/gcn8/host"),
                 str(ROOT / "tests/test_dlszika_rewrite.cpp"),
                 str(ROOT / "platform/ps4/gcn8/host/dlszika_rewrite.cpp"),
                 "-o", str(exe)],
                capture_output=True, text=True, timeout=300)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(exe)], capture_output=True,
                                 text=True, timeout=300)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            self.assertIn("ALL OK", run.stdout)
            # Measured (synthetic) quantization error must be reported.
            self.assertIn("quant synthetic", run.stdout)
            self.assertIn("attention tile=", run.stdout)


if __name__ == "__main__":
    unittest.main()
