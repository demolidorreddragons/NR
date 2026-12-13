from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]
QA = (ROOT / ".github" / "workflows" / "ps4-base-pkg-qa-006.yml").read_text(encoding="utf-8")
STAGE = (ROOT / ".github" / "workflows" / "ps4-stage-full-installer-006.yml").read_text(encoding="utf-8")


class QaStageRunIdentityTests(unittest.TestCase):
    def test_qa_report_binds_to_triggering_build_run(self):
        self.assertIn("BUILD_RUN_ID: ${{ github.event.workflow_run.id }}", QA)
        self.assertIn('"BUILD_RUN_ID=$env:BUILD_RUN_ID"', QA)

    def test_stage_downloads_build_artifact_from_qa_report_run_id(self):
        self.assertIn("run-id: ${{ github.event.workflow_run.id }}", STAGE)
        self.assertIn("run-id: ${{ steps.source.outputs.build_run_id }}", STAGE)
        self.assertIn(r"(?m)^BUILD_RUN_ID=(\d+)\r?$", STAGE)
        self.assertNotIn("44662999645", STAGE)
        self.assertNotIn("44663222188", STAGE)
        self.assertNotIn("STAGING_SKIPPED_NEWER_RELEASE_PRESENT", STAGE)
        self.assertNotIn("[int]$m.Groups[1].Value -gt 6", STAGE)

    def test_stage_only_runs_after_successful_qa_workflow(self):
        self.assertIn('workflows: ["PS4 Base PKG Independent QA"]', STAGE)
        self.assertIn("github.event.workflow_run.conclusion == 'success'", STAGE)
        self.assertNotIn("  push:", STAGE)
        self.assertNotIn("workflow_dispatch", STAGE)


class QaCurrentPackageIdentityTests(unittest.TestCase):
    def test_qa_derives_package_identity_from_exact_source(self):
        self.assertIn("ref: ${{ github.event.workflow_run.head_sha }}", QA)
        self.assertIn("NR-src/PKG_BUILD_NUMBER", QA)
        self.assertIn("NR-src/tools/build_pkg.sh", QA)
        self.assertIn('$pkgFileName = "DLSZIKA-experimental-$expVersion.pkg"', QA)
        self.assertIn("build-artifact/pkg/$pkgFileName", QA)
        self.assertIn("PKG_FILE=$pkgFileName", QA)
        self.assertNotIn("PS4-Neural-Engine-$pkgNumber.pkg", QA)
        self.assertNotIn("PS4-Neural-Engine-006.pkg", QA)
        self.assertNotIn("APP_VER = 01.02", QA)

    def test_stage_stages_current_qa_package_without_installing(self):
        self.assertIn(r"(?m)^PKG_NUMBER=(\d{3})\r?$", STAGE)
        self.assertIn("pkg_number=$pkgNumber", STAGE)
        self.assertIn("PKG_NUMBER: ${{ steps.source.outputs.pkg_number }}", STAGE)
        self.assertIn('$pkgFileName = "DLSZIKA-experimental-$expVersion.pkg"', STAGE)
        self.assertIn("build-artifact/pkg/$pkgFileName", STAGE)
        self.assertIn("PKG_FILE=$pkgFileName", STAGE)
        self.assertIn("$name = $pkgFileName", STAGE)
        self.assertNotIn("PS4-Neural-Engine-$pkgNumber", STAGE)
        self.assertIn("STAGING_AND_READBACK_SUCCESS=true", STAGE)
        self.assertIn("PKG_PATH=/data/pkg/$name", STAGE)
        self.assertIn("QA_APPROVED_PKG_UPLOAD_READBACK_VERIFIED", STAGE)
        self.assertNotIn("STAGING_SKIPPED_QA_PACKAGE_NOT_006=$pkgNumber", STAGE)
        self.assertNotIn("stage_006", STAGE)
        self.assertNotIn("PS4-Neural-Engine-006.pkg", STAGE)


if __name__ == "__main__":
    unittest.main()
