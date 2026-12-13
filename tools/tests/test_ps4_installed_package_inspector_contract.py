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
            self.assertTrue(f'Write-FailureReport "{reason}"' in SCRIPT or f'Fail-Inspection "{reason}"' in SCRIPT, reason)
        self.assertIn('status="fail"', SCRIPT)
        self.assertIn("installed-package-inspection.json", SCRIPT)
        # Fail-closed: the required throws remain.
        self.assertIn("Required installed package evidence is unavailable", SCRIPT)
        self.assertIn("snapshot is not size-stable (collector_result=", SCRIPT)

    def test_early_and_optional_failures_leave_report(self):
        # Inspection #264 still failed without a usable verdict: early
        # validation threw before the output dir existed, and optional
        # targets/PRX/plugins.ini identity errors threw away the whole
        # report. Reporter must be defined before validation, early
        # failures must report, optional failures must be recorded.
        self.assertLess(SCRIPT.index("function Write-FailureReport"),
                        SCRIPT.index("EVIDENCE_DIR is missing"))
        for reason in ("evidence_dir_missing", "pkgtool_missing",
                       "evidence_manifest_missing", "evidence_schema_unexpected",
                       "evidence_run_mismatch", "collector_commit_mismatch",
                       "param_sfo_parser_failed"):
            self.assertIn(f'Fail-Inspection "{reason}"', SCRIPT)
        for status in ('status="evidence_file_missing"',
                       'status="evidence_identity_mismatch"',
                       'status="param_sfo_parser_failed"'):
            self.assertIn(status, SCRIPT)
        # No bare throw may remain outside Fail-Inspection and the
        # required-target paths that already wrote the report.
        for line in SCRIPT.splitlines():
            if "throw " in line and "Write-FailureReport" not in line and not line.strip().startswith("#"):
                self.assertTrue(
                    "throw $detail" in line
                    or "Required installed package evidence" in line,
                    line)


if __name__ == "__main__":
    unittest.main()
