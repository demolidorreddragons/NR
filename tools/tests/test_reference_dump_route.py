import hashlib
import json
import struct
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from tools import reference_dump_route as route
from tools.boundary_vectors import AUDITED_STAGE_SHA256, TRANSITION_CHANNELS


def synthetic_pe(exports, imports):
    """Minimal PE32+ fixture: proves name parsing only, never loaded."""
    data = bytearray(0x800)
    data[0:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, 0x80)
    data[0x80:0x84] = b"PE\0\0"
    struct.pack_into("<HH", data, 0x84, 0x8664, 1)       # machine, sections
    struct.pack_into("<H", data, 0x80 + 20, 240)          # optional size
    opt = 0x80 + 24
    struct.pack_into("<H", data, opt, 0x20B)              # PE32+
    struct.pack_into("<II", data, opt + 112, 0x1000, 40)  # export dir
    struct.pack_into("<II", data, opt + 120, 0x1100, 40)  # import dir
    sec = opt + 240
    data[sec:sec + 6] = b".rdata"
    struct.pack_into("<IIII", data, sec + 8, 0x600, 0x1000, 0x600, 0x200)
    # Export directory at file 0x200 (RVA 0x1000).
    struct.pack_into("<I", data, 0x200 + 24, len(exports))
    struct.pack_into("<I", data, 0x200 + 32, 0x1040)
    cursor = 0x260  # RVA 0x1060
    for i, name in enumerate(exports):
        struct.pack_into("<I", data, 0x240 + i * 4, 0x1000 + (cursor - 0x200))
        encoded = name.encode() + b"\0"
        data[cursor:cursor + len(encoded)] = encoded
        cursor += len(encoded)
    # Import descriptor at file 0x300 (RVA 0x1100), then terminator.
    for i, name in enumerate(imports):
        struct.pack_into("<I", data, 0x300 + i * 20 + 12,
                         0x1000 + (cursor - 0x200))
        encoded = name.encode() + b"\0"
        data[cursor:cursor + len(encoded)] = encoded
        cursor += len(encoded)
    return bytes(data)


class PeTests(unittest.TestCase):
    def test_export_import_names_parsed_without_loading(self):
        pe = route.parse_pe_names(synthetic_pe(
            ["NVSDK_NGX_CreateFeature", "NVSDK_NGX_EvaluateFeature"],
            ["nvcuda.dll", "KERNEL32.dll"]))
        self.assertIsNone(pe["error"])
        self.assertEqual(pe["machine"], "0x8664")
        self.assertIn("NVSDK_NGX_EvaluateFeature", pe["exports"])
        self.assertEqual(pe["imports"], ["KERNEL32.dll", "nvcuda.dll"])

    def test_malformed_pe_fails_soft(self):
        self.assertIsNotNone(route.parse_pe_names(b"nope")["error"])
        self.assertIsNotNone(route.parse_pe_names(b"")["error"])


class SemanticsProbeTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def _manifest(self, extra):
        tensors = [{
            "name": f"block{b}.layer0.layer", "block": b, "layer": 0,
            "parameter": "layer", "stage": "s00", "stageOffset": 0,
            "byteLength": 16, **extra,
        } for b in sorted(TRANSITION_CHANNELS)]
        path = self.root / "manifest.json"
        path.write_text(json.dumps({
            "format": "PNE-exported-DLSSNR-packed-v1",
            "totals": {"blockCount": 71},
            "stages": [{"id": "s00", "file": "stages/s00.bin",
                        "packedByteLength": 64, "sha256": "0" * 64}],
            "tensors": tensors}))
        return path

    def test_container_only_manifest_evidences_no_semantics(self):
        result = route.semantics_probe(self._manifest({}))
        self.assertFalse(result["intra_record_semantics_evidenced"])
        self.assertEqual(result["extra_tensor_keys"], {})
        self.assertEqual(len(result["transition_records"]), 4)
        self.assertIn("NOT", result["verdict"])

    def test_semantic_fields_are_surfaced_verbatim(self):
        result = route.semantics_probe(self._manifest(
            {"dtype": "e4m3", "shape": [2, 3], "scale": 0.5}))
        self.assertTrue(result["intra_record_semantics_evidenced"])
        self.assertEqual(result["semantic_field_values"]["dtype"],
                         ['"e4m3"'])
        self.assertEqual(
            result["transition_records"][0]["shape"], [2, 3])


class DiscoverTests(unittest.TestCase):
    def test_discovery_names_every_blocker_and_never_dumps(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "models" / "test").mkdir(parents=True)
            (root / "models" / "original").mkdir(parents=True)
            (root / "models" / "test" / "manifest.json").write_text(
                json.dumps({"format": "something-else", "tensors": []}))
            (root / "models" / "test" / "weights.bin").write_bytes(b"w" * 8)
            (root / "models" / "original" / "nvngx_dlssnr.dll").write_bytes(
                synthetic_pe(["NVSDK_NGX_EvaluateFeature"], ["nvcuda.dll"]))
            result = route.discover(
                [root / "models", root / "missing"],
                gpu={"nvidia_gpu_evidenced": False, "gpus": []})
            self.assertFalse(result["dump_possible_now"])
            self.assertFalse(result["audited_export_located"])
            self.assertTrue(result["nvngx_dlssnr_located"])
            self.assertEqual(result["boundary_export_hints"], [])
            joined = "\n".join(result["blockers"])
            for needle in ("audited packed export not located",
                           "intra-record tensor semantics not evidenced",
                           "no NVIDIA GPU evidenced",
                           "NGX boundary capture unavailable",
                           "no instrumented reference implementation"):
                self.assertIn(needle, joined)
            dll = next(d for d in result["dlls"]
                       if d["kind"] == "ngx_dll")
            self.assertEqual(dll["pe"]["imports"], ["nvcuda.dll"])
            self.assertTrue(result["next_steps"])


class GpuProbeTests(unittest.TestCase):
    def test_system32_and_smi_evidence(self):
        with tempfile.TemporaryDirectory() as tmp:
            system32 = Path(tmp)
            (system32 / "nvcuda.dll").write_bytes(b"x")
            (system32 / "nvngx_dlss.dll").write_bytes(b"x")

            class Proc:
                returncode = 0
                stdout = "NVIDIA GeForce RTX 4070, 560.94\n"
                stderr = ""

            with mock.patch.object(route.shutil, "which",
                                   return_value="nvidia-smi"):
                result = route.gpu_probe(system32=system32,
                                         run=lambda *a, **k: Proc())
            self.assertTrue(result["nvidia_gpu_evidenced"])
            self.assertTrue(result["system32_nvcuda"])
            self.assertEqual(result["system32_nvngx_dlls"],
                             ["nvngx_dlss.dll"])


class AssembleDumpTests(unittest.TestCase):
    """Synthetic captures: prove assembler mechanics/refusals only."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        records = []
        for block, c in sorted(TRANSITION_CHANNELS.items()):
            count = c * 4 * 4
            expected = [i / 1000 for i in range(count)]
            candidate = [v + 0.001 for v in expected]
            (self.root / f"b{block}_expected.f32").write_bytes(
                struct.pack(f"<{count}f", *expected))
            (self.root / f"b{block}_candidate.f32").write_bytes(
                struct.pack(f"<{count}f", *candidate))
            records.append({
                "block": block, "in_h": 4, "in_w": 4,
                "out_h": 4, "out_w": 4, "layout": "NHWC",
                "dtype": "fp32", "capture_format": "f32le",
                "expected_file": f"b{block}_expected.f32",
                "candidate_file": f"b{block}_candidate.f32"})
        self.capture = {
            "format": "pne-boundary-capture-v1",
            "source_kind": "real_model_execution",
            "source_description": "synthetic unit-test fixture",
            "export_sha256": AUDITED_STAGE_SHA256,
            "tolerance_milli": 2,
            "records": records}
        self.capture_path = self.root / "capture.json"
        self.manifest = self.root / "manifest.json"
        self.manifest.write_text("{}")
        self._write_capture()
        patcher = mock.patch.object(
            route, "inventory_manifest",
            return_value={"audited_export": {"verified": True,
                                             "reasons": []}})
        patcher.start()
        self.addCleanup(patcher.stop)

    def tearDown(self):
        self.tmp.cleanup()

    def _write_capture(self):
        self.capture_path.write_text(json.dumps(self.capture))

    def test_assembles_dump_with_provenance_hashes(self):
        dump, provenance = route.assemble_dump(
            self.capture_path, self.manifest, max_samples=64)
        self.assertEqual(dump["format"],
                         "pne-boundary-reference-dump-v1")
        self.assertEqual([r["block"] for r in dump["records"]],
                         [48, 56, 62, 66])
        self.assertTrue(all(len(r["samples"]) == 64
                            for r in dump["records"]))
        for record in provenance["records"]:
            self.assertNotEqual(record["expected_sha256"],
                                record["candidate_sha256"])
            self.assertGreater(record["max_abs_err"], 0)

    def test_refusals_fail_closed(self):
        # Synthetic source.
        self.capture["source_kind"] = "synthetic"
        self._write_capture()
        with self.assertRaises(route.RouteError):
            route.assemble_dump(self.capture_path, self.manifest)
        self.capture["source_kind"] = "real_model_execution"
        self._write_capture()
        # Identical expected/candidate (a copy is not proof).
        src = self.root / "b48_expected.f32"
        (self.root / "b48_candidate.f32").write_bytes(src.read_bytes())
        with self.assertRaises(route.RouteError):
            route.assemble_dump(self.capture_path, self.manifest)
        # Wrong element count.
        (self.root / "b48_candidate.f32").write_bytes(
            struct.pack("<16f", *([0.0] * 16)))
        with self.assertRaises(route.RouteError):
            route.assemble_dump(self.capture_path, self.manifest)
        # Capture path escape.
        self.capture["records"][0]["candidate_file"] = "../outside.f32"
        self._write_capture()
        with self.assertRaises(route.RouteError):
            route.assemble_dump(self.capture_path, self.manifest)

    def test_unaudited_manifest_refused(self):
        with mock.patch.object(
                route, "inventory_manifest",
                return_value={"audited_export": {
                    "verified": False, "reasons": ["stage mismatch"]}}):
            with self.assertRaises(route.RouteError):
                route.assemble_dump(self.capture_path, self.manifest)


if __name__ == "__main__":
    unittest.main()
