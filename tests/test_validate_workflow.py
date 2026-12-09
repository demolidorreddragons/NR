#!/usr/bin/env python3
"""validate_workflow.py must fail closed, not just print WARN."""
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "validate_workflow.py"


def run(cwd):
    return subprocess.run([sys.executable, str(SCRIPT)], cwd=cwd,
                          capture_output=True, text=True)


def main():
    good = run(ROOT)
    assert good.returncode == 0, good.stdout + good.stderr
    with tempfile.TemporaryDirectory() as tmp:
        wf = pathlib.Path(tmp) / ".github" / "workflows"
        wf.mkdir(parents=True)
        (wf / "build-gcn8-compute-shaders.yml").write_text("name: empty\n")
        bad = run(tmp)
        assert bad.returncode == 1, bad.stdout + bad.stderr
        assert "FAILED" in bad.stdout
    print("test_validate_workflow: PASS")


if __name__ == "__main__":
    main()
