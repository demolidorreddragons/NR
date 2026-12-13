import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
SCRIPT = (ROOT / "tools" / "ps4-remote-probe.ps1").read_text(encoding="utf-8")
WORKFLOW = (ROOT / ".github" / "workflows" / "ps4-remote-probe.yml").read_text(encoding="utf-8")


class RemoteProbeContract(unittest.TestCase):
    def test_manual_confirmation_gate(self):
        self.assertIn("PROBE-REMOTE", SCRIPT)
        self.assertIn("workflow_dispatch", WORKFLOW)
        self.assertNotIn("push:", WORKFLOW)
        self.assertNotIn("schedule:", WORKFLOW)

    def test_ftp_read_only(self):
        self.assertIn("ftp://", SCRIPT)
        self.assertIn(":2121", SCRIPT)
        for forbidden in ("--upload-file", " -T ", "STOR", "DELE", "Remove-Item"):
            self.assertNotIn(forbidden, SCRIPT)

    def test_never_touches_payload_loader_or_rpi(self):
        # An empty connection can disrupt the payload loader; the probe
        # must learn its state from config.ini only.
        for port in ("9090", "12800", "4264", "9021"):
            self.assertNotIn(port, SCRIPT)

    def test_allowlisted_redacted_output(self):
        self.assertIn("binloader|payloader", SCRIPT)
        self.assertIn("<redacted", SCRIPT)
        self.assertIn("mutation_performed = $false", SCRIPT)

    def test_runner_and_pinned_script(self):
        self.assertIn("ps4-lan", WORKFLOW)
        self.assertIn("contents/tools/ps4-remote-probe.ps1?ref=", WORKFLOW)
        self.assertIn("contents: read", WORKFLOW)


if __name__ == "__main__":
    unittest.main()
