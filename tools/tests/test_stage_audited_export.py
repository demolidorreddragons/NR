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

    def __init__(self, files=None, corrupt_readback=False):
        self.files = dict(files or {})  # name -> bytes
        self.cwd_dir = None
        self.stor_calls = []
        self.corrupt_readback = corrupt_readback
        self.deleted = []

    def cwd(self, path):
        self.cwd_dir = path

    def size(self, name):
        if name not in self.files:
            raise Exception(f"550 {name}: No such file.")
        return len(self.files[name])

    def storbinary(self, cmd, fp):
        name = cmd.split(" ", 1)[1]
        self.stor_calls.append(name)
        self.files[name] = fp.read()

    def retrbinary(self, cmd, callback):
        name = cmd.split(" ", 1)[1]
        data = self.files[name]
        if self.corrupt_readback:
            data = bytes([data[0] ^ 0xFF]) + data[1:] if data else data
        for i in range(0, len(data), 65536):
            callback(data[i:i + 65536])

    def rename(self, src, dst):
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

    def test_locate_requires_exactly_one_source(self):
        with self.assertRaises(stage.StageError):
            stage.locate_and_verify(None, None)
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
