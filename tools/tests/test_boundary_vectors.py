import hashlib
import io
import json
import struct
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

from tools.boundary_vectors import (
    AUDITED_STAGE_SHA256,
    TRANSITION_CHANNELS,
    BoundaryVectorError,
    build_pnebv,
    inventory_manifest,
    main,
    parse_pnebv,
    probe_manifest,
    transition_segments,
)
from tools.validate_model_manifest import reference_layout_sizes


def synthetic_dump():
    # Synthetic fixture: proves encoder/parser mechanics only, never
    # model semantics (docs/NEURAL_EVIDENCE_GATES.md rule). The
    # source_kind string is part of the schema being exercised.
    return {
        "format": "pne-boundary-reference-dump-v1",
        "source_kind": "real_model_execution",
        "source_description": "synthetic unit-test fixture",
        "export_sha256": AUDITED_STAGE_SHA256,
        "tolerance_milli": 2,
        "records": [
            {
                "block": block,
                "in_h": 8, "in_w": 8, "out_h": 16, "out_w": 16,
                "layout": "NHWC", "dtype": "fp32",
                "samples": [[1.0 + i / 1000, 0.999 + i / 1000]
                            for i in range(16)],
            }
            for block in sorted(TRANSITION_CHANNELS)
        ],
    }


class SegmentTests(unittest.TestCase):
    def test_segments_partition_reference_record_sizes(self):
        reference = reference_layout_sizes()
        for block, c in TRANSITION_CHANNELS.items():
            segments = transition_segments(c)
            total = sum(s["byte_length"] for s in segments)
            self.assertEqual(total, reference[f"block{block}.layer0.layer"])
            offset = 0
            for segment in segments:
                self.assertEqual(segment["offset"], offset)
                offset += segment["byte_length"]
            projection = next(
                s for s in segments
                if s["name"] == "transition_projection_bytes")
            self.assertEqual(projection["byte_length"], 2 * c * c)

    def test_known_record_sizes(self):
        reference = reference_layout_sizes()
        self.assertEqual(reference["block48.layer0.layer"], 820784)
        self.assertEqual(reference["block56.layer0.layer"], 230176)
        self.assertEqual(reference["block62.layer0.layer"], 70048)
        self.assertEqual(reference["block66.layer0.layer"], 22784)


class PnebvTests(unittest.TestCase):
    def test_roundtrip_is_unpinned_not_proof(self):
        encoded = build_pnebv(synthetic_dump())
        parsed = parse_pnebv(encoded)
        self.assertEqual(parsed["blocker"], "boundary_vectors_unpinned")
        self.assertEqual(parsed["blocks"], 4)
        self.assertEqual(parsed["min_samples"], 16)
        self.assertEqual(parsed["max_abs_err_milli"], 1)
        self.assertEqual(parsed["tolerance_milli"], 2)
        self.assertEqual([r["block"] for r in parsed["records"]],
                         [48, 56, 62, 66])
        self.assertEqual(parsed["file_sha256"],
                         hashlib.sha256(encoded).hexdigest())

    def test_tampering_fails_closed(self):
        encoded = build_pnebv(synthetic_dump())
        self.assertEqual(parse_pnebv(b"")["blocker"],
                         "boundary_vectors_missing")
        self.assertEqual(parse_pnebv(encoded + b"\0")["blocker"],
                         "boundary_vectors_malformed")
        wrong_export = bytearray(encoded)
        wrong_export[20] ^= 1
        self.assertEqual(parse_pnebv(bytes(wrong_export))["blocker"],
                         "boundary_vectors_export_mismatch")
        wrong_channels = bytearray(encoded)
        wrong_channels[52 + 4] ^= 1
        self.assertEqual(parse_pnebv(bytes(wrong_channels))["blocker"],
                         "boundary_vectors_malformed")

    def test_dump_schema_rejections(self):
        dump = synthetic_dump()
        dump["source_kind"] = "synthetic"
        with self.assertRaises(BoundaryVectorError):
            build_pnebv(dump)
        dump = synthetic_dump()
        dump["records"] = dump["records"][:3]
        with self.assertRaises(BoundaryVectorError):
            build_pnebv(dump)
        dump = synthetic_dump()
        dump["records"][0]["samples"] = dump["records"][0]["samples"][:15]
        with self.assertRaises(BoundaryVectorError):
            build_pnebv(dump)
        dump = synthetic_dump()
        dump["records"][0]["samples"][0] = [float("nan"), 0.0]
        with self.assertRaises(BoundaryVectorError):
            build_pnebv(dump)
        dump = synthetic_dump()
        dump["export_sha256"] = "0" * 64
        with self.assertRaises(BoundaryVectorError):
            build_pnebv(dump)


class ManifestFixture(unittest.TestCase):
    """Synthetic 71-block packed-v1 manifest; transition records use
    the real reference sizes, other blocks are 16-byte stubs. This is
    NOT the audited export (wrong stage size/SHA, 71 tensors)."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        (self.root / "model" / "stages").mkdir(parents=True)
        reference = reference_layout_sizes()
        tensors = []
        payload = bytearray()
        for block in range(71):
            name = f"block{block}.layer0.layer"
            size = (reference[name] if block in TRANSITION_CHANNELS
                    else 16)
            tensors.append({
                "name": name, "block": block, "layer": 0,
                "parameter": "layer", "stage": "s00",
                "stageOffset": len(payload), "byteLength": size,
            })
            payload += bytes([block % 251]) * size
        self.payload = bytes(payload)
        (self.root / "model" / "stages" / "s00.bin").write_bytes(
            self.payload)
        self.manifest = self.root / "manifest.json"
        self.manifest.write_text(json.dumps({
            "format": "PNE-exported-DLSSNR-packed-v1",
            "totals": {"blockCount": 71},
            "stages": [{
                "id": "s00", "file": "stages/s00.bin",
                "packedByteLength": len(self.payload),
                "sha256": hashlib.sha256(self.payload).hexdigest(),
            }],
            "tensors": tensors,
        }))

    def tearDown(self):
        self.tmp.cleanup()

    def test_inventory_transition_records_not_audited(self):
        result = inventory_manifest(self.manifest)
        self.assertFalse(result["audited_export"]["verified"])
        self.assertEqual(result["transition_blocks_present"],
                         [48, 56, 62, 66])
        for record in result["transition_records"]:
            self.assertTrue(record["reference_size_match"])
            self.assertEqual(record["segments_total_bytes"],
                             record["byte_length"])
            start = record["stage_offset"]
            slice_bytes = self.payload[start:start + record["byte_length"]]
            self.assertEqual(record["slice_sha256"],
                             hashlib.sha256(slice_bytes).hexdigest())

    def test_probe_manifest_fields_only(self):
        probe = probe_manifest(self.manifest)
        self.assertTrue(probe["is_packed_v1"])
        self.assertEqual(probe["totals"], {"blockCount": 71})
        self.assertEqual(probe["tensor_count"], 71)
        self.assertNotIn("tensors", probe)

    def test_generate_fails_closed_without_audited_export(self):
        out = self.root / "vectors.bin"
        dump = self.root / "dump.json"
        dump.write_text(json.dumps(synthetic_dump()))
        for argv in (
            ["generate", "--manifest", str(self.manifest),
             "--out", str(out)],
            ["generate", "--manifest", str(self.manifest),
             "--reference-dump", str(dump), "--out", str(out)],
        ):
            with redirect_stdout(io.StringIO()), \
                    redirect_stderr(io.StringIO()) as err:
                self.assertEqual(main(argv), 2)
            self.assertIn("FAIL_CLOSED", err.getvalue())
            self.assertFalse(out.exists())

    def test_generate_refuses_overwrite(self):
        out = self.root / "vectors.bin"
        out.write_bytes(b"keep me")
        with redirect_stdout(io.StringIO()), \
                redirect_stderr(io.StringIO()):
            self.assertEqual(
                main(["generate", "--manifest", str(self.manifest),
                      "--out", str(out)]), 2)
        self.assertEqual(out.read_bytes(), b"keep me")

    def test_check_vectors_cli(self):
        vectors = self.root / "vectors.bin"
        vectors.write_bytes(build_pnebv(synthetic_dump()))
        with redirect_stdout(io.StringIO()) as stdout:
            self.assertEqual(main(["check-vectors", str(vectors)]), 0)
        self.assertEqual(json.loads(stdout.getvalue())["blocker"],
                         "boundary_vectors_unpinned")
        vectors.write_bytes(struct.pack("<8s", b"PNEBV001"))
        with redirect_stdout(io.StringIO()):
            self.assertEqual(main(["check-vectors", str(vectors)]), 2)


if __name__ == "__main__":
    unittest.main()


class MilliToleranceTests(unittest.TestCase):
    def test_generate_enforces_tolerance_in_milli_not_float(self):
        # Float error 0.001 == tolerance 1 milli, but rounding each
        # side (0.0015 -> 2, 0.0005 -> 0) makes the stored milli
        # error 2 > 1: build/generate must refuse, not emit a file
        # that fails its own declared tolerance on device.
        dump = synthetic_dump()
        dump["tolerance_milli"] = 1
        for record in dump["records"]:
            record["samples"] = [[0.0015, 0.0005]] * 16
        with self.assertRaises(BoundaryVectorError) as cm:
            build_pnebv(dump)
        self.assertIn("milli error 2 exceeds tolerance_milli=1",
                      str(cm.exception))

    def test_parse_reports_tolerance_exceeded_not_unpinned(self):
        dump = synthetic_dump()  # tolerance 2, milli error 1
        encoded = bytearray(build_pnebv(dump))
        # Rewrite header tolerance to 0 is malformed; instead craft
        # via a dump whose samples pass tol=2 then patch tolerance
        # field (offset 16) down to... error is 1, so use samples
        # with milli error 2 under tol 2, patch tol to 1.
        dump["records"] = [
            {**r, "samples": [[0.002, 0.0]] * 16}
            for r in dump["records"]]
        encoded = bytearray(build_pnebv(dump))
        struct.pack_into("<I", encoded, 16, 1)
        parsed = parse_pnebv(bytes(encoded))
        self.assertEqual(parsed["max_abs_err_milli"], 2)
        self.assertEqual(parsed["blocker"],
                         "boundary_vectors_tolerance_exceeded")

    def test_tolerance_out_of_range_rejected(self):
        dump = synthetic_dump()
        dump["tolerance_milli"] = 2**32
        with self.assertRaises(BoundaryVectorError):
            build_pnebv(dump)
