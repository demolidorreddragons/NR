from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = (ROOT / "tools" / "inspect_ps4_installed_packages.ps1").read_text(encoding="utf-8")


class InstalledPackageInspectorFailureReportTests(unittest.TestCase):
    def test_required_failures_write_report_before_throw(self):
        # A bare throw before any output file exists uploads no artifact
        # (inspection #247: Artifacts: -), losing the collector verdict.
        # Every required failure must write the failure report first and
        # still throw: diagnosis improves, the gate stays fail-closed.
        self.assertIn("function Write-FailureReport", SCRIPT)
        for reason in (
            "required_evidence_unavailable",
            "evidence_file_missing",
            "evidence_identity_mismatch",
            "snapshot_not_size_stable",
            "pkg_validation_failed",
            "pkg_extract_failed",
            "param_sfo_missing",
            "sfo_semantic_mismatch",
        ):
            self.assertIn(f'Write-FailureReport "{reason}"', SCRIPT)
        self.assertIn('status="fail"', SCRIPT)
        self.assertIn("installed-package-inspection.json", SCRIPT)
        # Fail-closed: the required throws remain.
        self.assertIn("Required installed package evidence is unavailable", SCRIPT)
        self.assertIn("snapshot is not size-stable (collector_result=", SCRIPT)


if __name__ == "__main__":
    unittest.main()
