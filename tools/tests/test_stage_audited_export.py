"""Tests for tools/stage_audited_export.py.

Covers locate/verify (exact size + streaming SHA-256 against the pin)
and the FTP staging protocol (temp upload -> readback hash -> rename
only on match; idempotent no-op; backup + rollback) against an
in-memory fake FTP server. No real weights, no network, no PS4: the
fixtures are small synthetic files and the expected pin is injected,
so the audited 147,683,778-byte pin itself is only exercised by the
constant check, never by copying model data.
"""

import hashlib
import io
import json
import tempfile
import unittest
from pathlib import Path

from tools import stage_audited_export as stage
from tools.boundary_vectors import (
    AUDITED_STAGE_BYTES,
    AUDITED_STAGE_SHA256,
)


def _fixture(tmp: Path, data: bytes, name: str = "stage.bin") -> Path:
    p = tmp / name
    p.write_bytes(data)
    return p


def _pin(data: bytes) -> tuple[int, str]:
    return len(data), hashlib.sha256(data).hexdigest()


class FakeFTP:
    """Minimal in-memory FTP surface used by stage_to_console."""

    def __init__(self, files=None, corrupt_readback=False,
                 refuse_size=(), corrupt_names=(), fail_rename_srcs=(),
                 fail_nlst=False, fail_retr_names=(), fail_stor=False):
        self.files = dict(files or {})  # name -> bytes
        self.cwd_dir = None
        self.stor_calls = []
        self.corrupt_readback = corrupt_readback
        self.refuse_size = set(refuse_size)
        self.corrupt_names = set(corrupt_names)
        self.fail_rename_srcs = set(fail_rename_srcs)
        self.deleted = []
        self.fail_nlst = fail_nlst
        self.fail_retr_names = set(fail_retr_names)
        self.fail_stor = fail_stor

    def cwd(self, path):
        self.cwd_dir = path

    def size(self, name):
        if name in self.refuse_size:
            raise Exception(f"550 {name}: SIZE refused.")
        if name not in self.files:
            raise Exception(f"550 {name}: No such file.")
        return len(self.files[name])

    def nlst(self):
        if self.fail_nlst:
            raise Exception("550 NLST refused.")
        return list(self.files.keys())

    def storbinary(self, cmd, fp):
        name = cmd.split(" ", 1)[1]
        self.stor_calls.append(name)
        if self.fail_stor:
            self.files[name] = fp.read(8)  # partial temp left behind
            raise Exception("426 transfer aborted.")
        self.files[name] = fp.read()

    def retrbinary(self, cmd, callback):
        name = cmd.split(" ", 1)[1]
        if name in self.fail_retr_names:
            raise Exception(f"550 {name}: RETR refused.")
        data = self.files[name]
        if self.corrupt_readback or name in self.corrupt_names:
            data = bytes([data[0] ^ 0xFF]) + data[1:] if data else data
        for i in range(0, len(data), 65536):
            callback(data[i:i + 65536])

    def rename(self, src, dst):
        if src in self.fail_rename_srcs:
            raise Exception(f"550 {src}: rename refused.")
        self.files[dst] = self.files.pop(src)

    def delete(self, name):
        self.deleted.append(name)
        self.files.pop(name, None)


class VerifyTests(unittest.TestCase):
    def test_audited_pin_constants(self):
        self.assertEqual(AUDITED_STAGE_BYTES, 147683778)
        self.assertEqual(
            AUDITED_STAGE_SHA256,
            "37a293b5b781b9351a8b4b5fbeb2ff68fbd8a84891378950812ff3b99d161116")

    def test_verify_accepts_exact_pin(self):
        with tempfile.TemporaryDirectory() as d:
            data = b"pne-synthetic-stage" * 64
            p = _fixture(Path(d), data)
            n, h = _pin(data)
            v = stage.verify_stage_file(p, n, h)
            self.assertEqual(v["bytes"], n)
            self.assertEqual(v["sha256"], h)
            self.assertEqual(v["kind"], "audited_packed_stage")

    def test_verify_rejects_wrong_size(self):
        with tempfile.TemporaryDirectory() as d:
            p = _fixture(Path(d), b"short")
            with self.assertRaises(stage.StageError) as cm:
                stage.verify_stage_file(p, 100, "0" * 64)
            self.assertIn("stage_size_mismatch", str(cm.exception))

    def test_verify_rejects_wrong_sha(self):
        with tempfile.TemporaryDirectory() as d:
            data = b"exact-size-but-wrong-hash"
            p = _fixture(Path(d), data)
            with self.assertRaises(stage.StageError) as cm:
                stage.verify_stage_file(p, len(data), "0" * 64)
            self.assertIn("stage_sha256_mismatch", str(cm.exception))

    def test_verify_rejects_missing_file(self):
        with self.assertRaises(stage.StageError) as cm:
            stage.verify_stage_file(Path("/nonexistent/stage.bin"), 1, "0" * 64)
        self.assertIn("stage_not_found", str(cm.exception))

    def test_locate_resolves_manifest_model_layout(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            data = b"manifest-stage-bytes" * 32
            model_dir = root / "model"
            model_dir.mkdir()
            stage_path = model_dir / "packed.bin"
            stage_path.write_bytes(data)
            manifest = {
                "format": "PNE-exported-DLSSNR-packed-v1",
                "totals": {"blockCount": 71, "tensorCount": 153},
                "stages": [{"id": 0, "file": "packed.bin",
                            "packedByteLength": len(data),
                            "sha256": hashlib.sha256(data).hexdigest()}],
                "tensors": [],
            }
            manifest_path = root / "manifest.json"
            manifest_path.write_text(json.dumps(manifest))
            n, h = _pin(data)
            v = stage.locate_and_verify(manifest_path, None, n, h)
            self.assertEqual(v["path"], str(stage_path))
            self.assertEqual(v["manifest"], str(manifest_path))

    def test_locate_rejects_non_packed_manifest(self):
        with tempfile.TemporaryDirectory() as d:
            manifest_path = Path(d) / "manifest.json"
            manifest_path.write_text(json.dumps(
                {"format": "something-else", "stages": [], "tensors": []}))
            with self.assertRaises(stage.StageError) as cm:
                stage.locate_and_verify(manifest_path, None, 1, "0" * 64)
            self.assertIn("manifest_not_packed_v1", str(cm.exception))

    def test_locate_rejects_both_sources(self):
        with tempfile.TemporaryDirectory() as d:
            p = _fixture(Path(d), b"x")
            with self.assertRaises(stage.StageError):
                stage.locate_and_verify(p, p)


class TransferTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.data = b"audited-stage-content" * 128
        self.local = _fixture(self.root, self.data)
        self.n, self.h = _pin(self.data)

    def tearDown(self):
        self.tmp.cleanup()

    def _stage(self, ftp, **kw):
        return stage.stage_to_console(
            ftp, self.local, run_id="test-run", expected_bytes=self.n,
            expected_sha256=self.h, **kw)

    def test_happy_path_uploads_temp_then_renames_on_readback_match(self):
        ftp = FakeFTP()
        v = self._stage(ftp)
        self.assertEqual(v["status"], "staged")
        self.assertEqual(v["remote_bytes"], self.n)
        self.assertEqual(v["remote_sha256"], self.h)
        self.assertEqual(ftp.files[stage.DEVICE_NAME], self.data)
        self.assertNotIn(f"{stage.DEVICE_NAME}.tmp-test-run", ftp.files)
        self.assertEqual(ftp.cwd_dir, stage.DEVICE_DIR)

    def test_already_present_is_noop_without_upload(self):
        ftp = FakeFTP({stage.DEVICE_NAME: self.data})
        v = self._stage(ftp)
        self.assertEqual(v["status"], "already_present")
        self.assertEqual(ftp.stor_calls, [])

    def test_wrong_existing_file_is_backed_up_then_replaced(self):
        old = b"stale-wrong-stage" * 8
        ftp = FakeFTP({stage.DEVICE_NAME: old})
        v = self._stage(ftp)
        self.assertEqual(v["status"], "staged")
        self.assertEqual(ftp.files[stage.DEVICE_NAME], self.data)
        self.assertEqual(
            ftp.files[f"{stage.DEVICE_NAME}.pre-stage-test-run.bak"], old)

    def test_readback_mismatch_never_renames_and_removes_temp(self):
        ftp = FakeFTP(corrupt_readback=True)
        with self.assertRaises(stage.StageError) as cm:
            self._stage(ftp)
        self.assertIn("readback_mismatch", str(cm.exception))
        self.assertNotIn(stage.DEVICE_NAME, ftp.files)
        self.assertIn(f"{stage.DEVICE_NAME}.tmp-test-run", ftp.deleted)

    def test_refused_temp_size_still_stages_on_readback_match(self):
        # Failure #139 class: a refused SIZE probe on the temp file
        # must not discard it -- the streaming readback hash is the
        # authoritative check.
        temp = f"{stage.DEVICE_NAME}.tmp-test-run"
        ftp = FakeFTP(refuse_size={temp})
        v = self._stage(ftp)
        self.assertEqual(v["status"], "staged")
        self.assertEqual(ftp.files[stage.DEVICE_NAME], self.data)

    def test_refused_size_for_existing_wrong_file_still_backs_up(self):
        # A refused SIZE probe must never be read as "no file there":
        # the listing proves the wrong file exists, so it is backed
        # up instead of overwritten without a backup.
        old = b"stale-wrong-stage" * 8
        ftp = FakeFTP({stage.DEVICE_NAME: old},
                      refuse_size={stage.DEVICE_NAME})
        v = self._stage(ftp)
        self.assertEqual(v["status"], "staged")
        self.assertEqual(ftp.files[stage.DEVICE_NAME], self.data)
        self.assertEqual(
            ftp.files[f"{stage.DEVICE_NAME}.pre-stage-test-run.bak"], old)
        self.assertEqual(
            v["backup"], f"{stage.DEVICE_NAME}.pre-stage-test-run.bak")

    def test_refused_size_for_existing_correct_file_stages_not_noop(self):
        # With SIZE refused the no-op cannot be proven, so the run
        # uploads and replaces -- but the identical previous file is
        # still preserved as a backup, never silently overwritten.
        ftp = FakeFTP({stage.DEVICE_NAME: self.data},
                      refuse_size={stage.DEVICE_NAME})
        v = self._stage(ftp)
        self.assertEqual(v["status"], "staged")
        self.assertEqual(ftp.files[stage.DEVICE_NAME], self.data)
        self.assertEqual(
            ftp.files[f"{stage.DEVICE_NAME}.pre-stage-test-run.bak"],
            self.data)

    def test_final_readback_mismatch_restores_backup_and_reports_it(self):
        # Temp readback is clean, final readback is corrupt: the
        # backup must come back, the restore must be reported as
        # proven, and the bad device file must not remain.
        old = b"stale-wrong-stage" * 8
        ftp = FakeFTP({stage.DEVICE_NAME: old},
                      corrupt_names={stage.DEVICE_NAME})
        with self.assertRaises(stage.StageError) as cm:
            self._stage(ftp)
        self.assertIn("stage_final_readback_mismatch", str(cm.exception))
        self.assertIn("backup_restore=restored", str(cm.exception))
        self.assertEqual(ftp.files[stage.DEVICE_NAME], old)
        # Temp was renamed onto the final path, then the bad final
        # was deleted and the backup restored: no temp remains.
        self.assertNotIn(f"{stage.DEVICE_NAME}.tmp-test-run", ftp.files)

    def test_rename_failure_restores_backup_and_reports_it(self):
        # The temp->final rename fails after the backup: the restore
        # must not raise a raw error masking the original failure,
        # and the previous device file must come back.
        old = b"stale-wrong-stage" * 8
        temp = f"{stage.DEVICE_NAME}.tmp-test-run"
        ftp = FakeFTP({stage.DEVICE_NAME: old},
                      fail_rename_srcs={temp})
        with self.assertRaises(stage.StageError) as cm:
            self._stage(ftp)
        self.assertIn("stage_rename_failed", str(cm.exception))
        self.assertIn("backup_restore=restored", str(cm.exception))
        self.assertEqual(ftp.files[stage.DEVICE_NAME], old)
        self.assertIn(temp, ftp.deleted)

    def test_local_verify_failure_uploads_nothing(self):
        bad = _fixture(self.root, b"not-the-stage", "bad.bin")
        ftp = FakeFTP()
        with self.assertRaises(stage.StageError):
            stage.stage_to_console(ftp, bad, run_id="test-run",
                                   expected_bytes=self.n,
                                   expected_sha256=self.h)
        self.assertEqual(ftp.stor_calls, [])
        self.assertEqual(ftp.files, {})

    def test_cli_dry_run_verifies_without_ftp(self):
        out = self.root / "verdict.json"
        # CLI uses the audited pin, so a synthetic file fails there;
        # dry-run reachability is proven by the locate path instead:
        # --stage with the audited constants is covered by verify
        # tests above. Here assert the CLI fails closed (exit 2)
        # and writes a metadata-only verdict for a wrong file.
        rc = stage.main(["verify", "--stage", str(self.local),
                         "--out", str(out)])
        self.assertEqual(rc, 2)
        verdict = json.loads(out.read_text())
        self.assertEqual(verdict["status"], "failed")
        self.assertIn("stage_size_mismatch", verdict["blocker"])


if __name__ == "__main__":
    unittest.main()


class AuditRegressionTests(unittest.TestCase):
    """Deep-audit regressions: FTP fail-open, incomplete rollback,
    verdict on non-StageError, path/symlink escapes, auto-locate,
    home redaction."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.data = b"audited-stage-content" * 128
        self.local = _fixture(self.root, self.data)
        self.n, self.h = _pin(self.data)

    def tearDown(self):
        self.tmp.cleanup()

    def _stage(self, ftp, **kw):
        return stage.stage_to_console(
            ftp, self.local, run_id="test-run", expected_bytes=self.n,
            expected_sha256=self.h, **kw)

    def _manifest(self, stage_file, make_stage=True):
        root = self.root / "export"
        (root / "model").mkdir(parents=True, exist_ok=True)
        if make_stage:
            target = root / "model" / "packed.bin"
            target.write_bytes(self.data)
        manifest = {
            "format": "PNE-exported-DLSSNR-packed-v1",
            "totals": {"blockCount": 71, "tensorCount": 153},
            "stages": [{"id": 0, "file": stage_file,
                        "packedByteLength": self.n, "sha256": self.h}],
            "tensors": [],
        }
        path = root / "manifest.json"
        path.write_text(json.dumps(manifest))
        return path

    # --- FTP fail-open / rollback completeness ---
    def test_listing_failure_aborts_before_upload_no_overwrite(self):
        old = b"stale-wrong-stage" * 8
        ftp = FakeFTP({stage.DEVICE_NAME: old}, fail_nlst=True,
                      refuse_size={stage.DEVICE_NAME})
        with self.assertRaises(stage.StageError) as cm:
            self._stage(ftp)
        self.assertIn("existence_unknown", str(cm.exception))
        self.assertEqual(ftp.stor_calls, [])
        self.assertEqual(ftp.files, {stage.DEVICE_NAME: old})

    def test_stale_temp_or_backup_collision_fails_closed(self):
        for stale in (f"{stage.DEVICE_NAME}.tmp-test-run",
                      f"{stage.DEVICE_NAME}.pre-stage-test-run.bak"):
            ftp = FakeFTP({stale: b"stale"})
            with self.assertRaises(stage.StageError) as cm:
                self._stage(ftp)
            self.assertIn("name_collision", str(cm.exception))
            self.assertEqual(ftp.files[stale], b"stale")
            self.assertEqual(ftp.stor_calls, [])

    def test_raw_ftp_exception_on_final_readback_restores_backup(self):
        old = b"stale-wrong-stage" * 8
        ftp = FakeFTP({stage.DEVICE_NAME: old},
                      fail_retr_names={stage.DEVICE_NAME})
        with self.assertRaises(stage.StageError) as cm:
            self._stage(ftp)
        self.assertIn("stage_ftp_failed", str(cm.exception))
        self.assertIn("backup_restore=restored", str(cm.exception))
        self.assertEqual(ftp.files[stage.DEVICE_NAME], old)

    def test_raw_ftp_exception_on_temp_readback_deletes_temp(self):
        temp = f"{stage.DEVICE_NAME}.tmp-test-run"
        ftp = FakeFTP(fail_retr_names={temp})
        with self.assertRaises(stage.StageError) as cm:
            self._stage(ftp)
        self.assertIn("backup_restore=restore_not_needed",
                      str(cm.exception))
        self.assertNotIn(temp, ftp.files)
        self.assertNotIn(stage.DEVICE_NAME, ftp.files)

    def test_failed_upload_removes_partial_temp(self):
        ftp = FakeFTP(fail_stor=True)
        with self.assertRaises(stage.StageError):
            self._stage(ftp)
        self.assertEqual(ftp.files, {})

    def test_backup_rename_raw_failure_keeps_original(self):
        old = b"stale-wrong-stage" * 8
        ftp = FakeFTP({stage.DEVICE_NAME: old},
                      fail_rename_srcs={stage.DEVICE_NAME})
        with self.assertRaises(stage.StageError) as cm:
            self._stage(ftp)
        self.assertIn("backup_restore=restore_not_needed",
                      str(cm.exception))
        self.assertEqual(ftp.files[stage.DEVICE_NAME], old)
        self.assertNotIn(f"{stage.DEVICE_NAME}.tmp-test-run", ftp.files)

    def test_unsafe_run_id_and_ip_rejected(self):
        with self.assertRaises(stage.StageError):
            stage.stage_to_console(
                FakeFTP(), self.local, run_id="../evil",
                expected_bytes=self.n, expected_sha256=self.h)
        with self.assertRaises(stage.StageError):
            stage.connect_ftp("192.168.0.17\r\nDELE x")
        with self.assertRaises(stage.StageError):
            stage.connect_ftp("not-an-ip")

    # --- resolve_stage_path protections ---
    def test_manifest_stage_path_escapes_rejected(self):
        outside = self.root / "outside.bin"
        outside.write_bytes(self.data)
        for evil in ("../../outside.bin", "/etc/passwd",
                     "..\\..\\outside.bin", "C:/outside.bin",
                     "stages/../../outside.bin", "./packed.bin"):
            manifest = self._manifest(evil)
            with self.assertRaises(stage.StageError, msg=evil):
                stage.resolve_stage_path(manifest)

    def test_manifest_stage_symlink_rejected(self):
        manifest = self._manifest("packed.bin", make_stage=False)
        target = self.root / "elsewhere.bin"
        target.write_bytes(self.data)
        try:
            (self.root / "export" / "model" / "packed.bin").symlink_to(
                target)
        except (OSError, NotImplementedError):
            self.skipTest("symlinks unavailable")
        with self.assertRaises(stage.StageError):
            stage.resolve_stage_path(manifest)

    def test_unreadable_manifest_is_stage_error_not_raw(self):
        bad = self.root / "manifest.json"
        bad.write_text("{not json")
        with self.assertRaises(stage.StageError):
            stage.resolve_stage_path(bad)

    # --- auto-locate ---
    def test_auto_locate_finds_manifest_stage(self):
        self._manifest("packed.bin")
        verdict = stage.locate_and_verify(
            None, None, self.n, self.h, search_roots=[self.root / 'export'])
        self.assertEqual(verdict["sha256"], self.h)
        self.assertIn("manifest", verdict["discovered_via"])
        self.assertFalse(
            verdict["auto_locate"]["scan_truncated_at_cap"])

    def test_auto_locate_finds_bare_stage_by_size_and_hash(self):
        bare_root = self.root / "bare"
        bare_root.mkdir()
        (bare_root / "whatever.bin").write_bytes(self.data)
        (bare_root / "weights.bin").write_bytes(b"x" * self.n)
        verdict = stage.auto_locate_stage(
            [bare_root], self.n, self.h)
        self.assertTrue(verdict["path"].endswith("whatever.bin"))

    def test_auto_locate_ambiguous_and_missing_fail_closed(self):
        for name in ("a", "b"):
            d = self.root / name
            d.mkdir()
            (d / "stage.bin").write_bytes(self.data)
        with self.assertRaises(stage.StageError) as cm:
            stage.auto_locate_stage([self.root], self.n, self.h)
        self.assertIn("ambiguous", str(cm.exception))
        empty = self.root / "empty"
        empty.mkdir()
        with self.assertRaises(stage.StageError) as cm:
            stage.auto_locate_stage(
                [empty, self.root / "missing"], self.n, self.h)
        self.assertIn("auto_locate_failed", str(cm.exception))
        self.assertIn("absence is NOT proven", str(cm.exception))

    # --- verdict always written + home redacted ---
    def test_cli_non_stage_error_writes_redacted_verdict(self):
        out = self.root / "verdict.json"
        bad_manifest = self.root / "manifest.json"
        bad_manifest.write_text("{not json")
        rc = stage.main(["verify", "--manifest", str(bad_manifest),
                         "--out", str(out)])
        self.assertEqual(rc, 2)
        verdict = json.loads(out.read_text())
        self.assertEqual(verdict["status"], "failed")
        self.assertIn("manifest_unreadable", verdict["blocker"])

    def test_redact_home_both_slashes_and_case(self):
        import os
        from unittest import mock
        with mock.patch.dict(os.environ,
                             {"USERPROFILE": r"C:\Users\Deniz"}):
            redacted = stage.redact_home({
                "a": r"C:\Users\Deniz\Desktop\NR\manifest.json",
                "b": "c:/users/deniz/Desktop/NR/manifest.json",
                "c": "C:/Users/Deniz/Desktop/NR/models"})
        self.assertNotIn("Deniz", json.dumps(redacted))
        self.assertIn("%USERPROFILE%", redacted["a"])
        self.assertIn("%USERPROFILE%", redacted["b"])


def _ceded_fixture(root: Path, weights: bytes = b"W" * 64,
                   mutate=None):
    """Synthetic DLSZIKA pair: 2 blocks / 3 tensors, injected pin."""
    d = root / "models" / "test"
    d.mkdir(parents=True)
    (d / "weights.bin").write_bytes(weights)
    sha = hashlib.sha256(weights).hexdigest()
    manifest = {
        "blocks": [
            {"attrs": [], "block_id": 0, "inputs": [],
             "name": "input_block", "op_type": "Input",
             "outputs": ["in"]},
            {"attrs": [], "block_id": 1, "inputs": ["w0"],
             "name": "output_block", "op_type": "Output",
             "outputs": ["out"]},
        ],
        "max_dispatch_threads": 1, "max_intermediate_size": 1,
        "model_name": "nr", "source_commit": "synthetic",
        "tensors": [
            {"block_id": -1, "dtype": "float16", "is_input": True,
             "is_intermediate": False, "is_output": False,
             "is_weight": False, "layout": "nchw", "name": "in",
             "offset": 0, "shape": [1, 3, 4, 4], "size": 96},
            {"block_id": 0, "dtype": "float16", "is_input": False,
             "is_intermediate": False, "is_output": False,
             "is_weight": True, "layout": "nchw", "name": "w0",
             "offset": 0, "shape": [16], "size": 32},
            {"block_id": 71, "dtype": "float16", "is_input": False,
             "is_intermediate": False, "is_output": True,
             "is_weight": False, "layout": "nchw", "name": "out",
             "offset": 0, "shape": [1, 3, 8, 8], "size": 384},
        ],
        "topo_order": [0, 1], "total_weights_size": 32,
        "version_major": 1, "version_minor": 0, "version_patch": 0,
        "weights_sha256": [int(sha[i:i+16], 16) for i in range(0, 64, 16)],
    }
    if mutate:
        mutate(manifest)
    (d / "manifest.json").write_text(json.dumps(manifest))
    return d, len(weights), sha


class CededPairTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def _locate(self, roots):
        return stage.locate_ceded_pair(
            roots, expected_bytes=self.n, expected_sha256=self.h,
            block_count=2, tensor_count=3)

    def test_locate_real_layout_missing_roots_ok(self):
        d, self.n, self.h = _ceded_fixture(self.root)
        verdict = self._locate(
            [self.root / "models", self.root / "original",
             self.root / "originals", self.root])
        self.assertEqual(verdict["kind"], "dlszika_ceded_pair")
        self.assertEqual(verdict["weights"]["sha256"], self.h)
        self.assertEqual(len(verdict["search"]["roots_missing"]), 2)

    def test_decode_weights_sha256_real_declared_words(self):
        # Staging run 49037045959: declared words are the pin
        # as four big-endian uint64.
        self.assertEqual(
            stage.decode_weights_sha256(
                [9470863707722273509, 11221265459380296724,
                 3717437229125737629, 14411098613450361076]),
            stage.CEDED_WEIGHTS_SHA256)
        for bad in ("836f445d" * 8, [0, 0, 0], [0, 0, 0, 0, 0],
                    [0, 0, 0, -1], [0, 0, 0, 1 << 64],
                    [0, 0, 0, True], [0, 0, 0, 1.5], None):
            self.assertIsNone(stage.decode_weights_sha256(bad), bad)

    def test_real_profile_is_106_blocks(self):
        # Discovery proved 106 blocks; staging run 49048535140
        # failed expecting the stale 67.
        self.assertEqual(stage.CEDED_BLOCK_COUNT, 106)
        self.assertEqual(stage.CEDED_TENSOR_COUNT, 157)

    def test_old_block_schema_and_signed_block_id_fail_closed(self):
        for mutate in (
                lambda m: m.update(blocks=[{"id": 0}, {"id": 1}]),
                lambda m: m["tensors"][0].update(block_id=-2),
                lambda m: m["tensors"][0].update(block_id=True)):
            d, self.n, self.h = _ceded_fixture(self.root, mutate=mutate)
            with self.assertRaises(stage.StageError):
                self._locate([self.root / "models"])
            import shutil
            shutil.rmtree(self.root / "models")

    def test_absent_pair_returns_none(self):
        self.assertIsNone(stage.locate_ceded_pair([self.root]))

    def test_invalid_pair_fails_closed(self):
        d, self.n, self.h = _ceded_fixture(
            self.root,
            mutate=lambda m: m.update(weights_sha256=[0, 0, 0, 0]))
        with self.assertRaises(stage.StageError) as cm:
            self._locate([self.root / "models"])
        self.assertIn("weights_sha256_mismatch", str(cm.exception))

    def test_stage_pair_and_idempotent_and_rollback(self):
        d, self.n, self.h = _ceded_fixture(self.root)
        pair = self._locate([self.root / "models"])
        ftp = FakeFTP()
        verdict = stage.stage_pair_to_console(ftp, pair, run_id="t1")
        self.assertEqual(verdict["status"], "staged")
        self.assertEqual(
            ftp.files[stage.CEDED_WEIGHTS_DEVICE_NAME], b"W" * 64)
        self.assertIn(stage.CEDED_MANIFEST_DEVICE_NAME, ftp.files)
        again = stage.stage_pair_to_console(ftp, pair, run_id="t2")
        self.assertEqual(again["status"], "already_present")
        # Corrupt manifest readback on a fresh console with old
        # finals: both old files must be restored.
        old = {stage.CEDED_WEIGHTS_DEVICE_NAME: b"old-weights",
               stage.CEDED_MANIFEST_DEVICE_NAME: b"old-manifest"}
        ftp2 = FakeFTP(files=dict(old),
                       corrupt_names={stage.CEDED_MANIFEST_DEVICE_NAME})
        with self.assertRaises(stage.StageError) as cm:
            stage.stage_pair_to_console(ftp2, pair, run_id="t3")
        self.assertIn("backup_restore=", str(cm.exception))
        self.assertEqual(ftp2.files[stage.CEDED_WEIGHTS_DEVICE_NAME],
                         b"old-weights")
        self.assertEqual(ftp2.files[stage.CEDED_MANIFEST_DEVICE_NAME],
                         b"old-manifest")
