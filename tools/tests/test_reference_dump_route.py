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

    def _real_schema_manifest(self, topo=(5, 0), n_shapes=40):
        # Synthetic fixture in the REAL evidenced schema (discovery
        # 2026-12-12): 12 top-level keys, 11 tensor keys. Block
        # contents invented only to prove verbatim emission.
        tensors = [{
            "block_id": 0, "dtype": "float16", "is_input": False,
            "is_intermediate": False, "is_output": False,
            "is_weight": True, "layout": "nchw", "name": "w0",
            "offset": 0, "shape": [2, 2], "size": 8}]
        for i in range(n_shapes):
            tensors.append({
                "block_id": 5, "dtype": "float16", "is_input": True,
                "is_intermediate": True, "is_output": False,
                "is_weight": False, "layout": "nchw",
                "name": f"a{i}", "offset": i * 2,
                "shape": [1, i + 1, 1080, 1920], "size": 2})
        path = self.root / "manifest.json"
        path.write_text(json.dumps({
            "blocks": [
                {"id": 0, "op": "conv", "inputs": ["in"],
                 "outputs": ["a0"], "attrs": {"stride": 1}},
                {"id": 5, "type": "transition", "inputs": [0],
                 "outputs": ["out"]}],
            "max_dispatch_threads": 256,
            "max_intermediate_size": 4096,
            "model_name": "synthetic",
            "source_commit": "deadbeef",
            "tensors": tensors,
            "topo_order": list(topo),
            "total_weights_size": 16,
            "version_major": 1, "version_minor": 2,
            "version_patch": 3,
            "weights_sha256": [12297829382473034410] * 4}))
        return path

    def test_real_schema_graph_metadata_emitted_whole(self):
        result = route.semantics_probe(self._real_schema_manifest())
        graph = result["graph"]
        self.assertEqual(graph["model_name"], "synthetic")
        self.assertEqual(graph["source_commit"], "deadbeef")
        self.assertEqual(graph["version"], {
            "version_major": 1, "version_minor": 2,
            "version_patch": 3})
        self.assertEqual(graph["total_weights_size"], 16)
        self.assertEqual(graph["max_dispatch_threads"], 256)
        self.assertEqual(graph["max_intermediate_size"], 4096)
        self.assertEqual(graph["weights_sha256"], "a" * 64)
        self.assertEqual(graph["block_count"], 2)
        self.assertEqual(graph["blocks"][0]["op"], "conv")
        self.assertEqual(graph["blocks"][0]["attrs"], {"stride": 1})
        self.assertEqual(graph["blocks"][1]["type"], "transition")
        self.assertFalse(graph["blocks_truncated"])
        self.assertEqual(graph["topo_order"], [5, 0])
        self.assertTrue(
            graph["topo_order_is_permutation_of_block_ids"])
        self.assertEqual(graph["tensor_count"], 41)
        self.assertEqual(graph["tensors"][0], {
            "name": "w0", "block_id": 0, "shape": [2, 2],
            "offset": 0, "size": 8, "dtype": "float16",
            "layout": "nchw", "is_input": False,
            "is_intermediate": False, "is_output": False,
            "is_weight": True})
        self.assertFalse(graph["tensors_truncated"])
        # Shapes are no longer truncated to 16 distinct values.
        shapes = result["semantic_field_values"]["shape"]
        self.assertEqual(len(shapes), 41)
        self.assertFalse(
            result["semantic_field_values_truncated"]["shape"])
        self.assertIn("graph", result["verdict"])

    def test_topo_not_permutation_is_reported_not_hidden(self):
        result = route.semantics_probe(
            self._real_schema_manifest(topo=(0, 0)))
        self.assertFalse(
            result["graph"]["topo_order_is_permutation_of_block_ids"])

    def test_graph_caps_report_truncation(self):
        path = self.root / "manifest.json"
        path.write_text(json.dumps({
            "blocks": [{"id": i} for i in range(600)],
            "topo_order": list(range(600)),
            "tensors": []}))
        graph = route.semantics_probe(path)["graph"]
        self.assertEqual(graph["block_count"], 600)
        self.assertEqual(len(graph["blocks"]),
                         route.MAX_GRAPH_BLOCKS)
        self.assertTrue(graph["blocks_truncated"])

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
                           "no external GPU evidenced",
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


class GeometryPlanTests(unittest.TestCase):
    def test_geometry_matches_pinned_reference_examples(self):
        # docs/network.md examples at the pinned commit.
        geo = route.reference_geometry(512, 512)
        self.assertEqual((geo["field_width"], geo["field_height"]),
                         (576, 512))
        self.assertEqual(
            [(l["width"], l["height"]) for l in geo["levels"]],
            [(288, 256), (144, 128), (72, 64), (36, 32), (20, 16),
             (12, 8)])
        geo = route.reference_geometry(1920, 1080)
        self.assertEqual((geo["field_width"], geo["field_height"]),
                         (1920, 1152))
        self.assertEqual(geo["levels"][0],
                         {"width": 960, "height": 576})
        self.assertEqual(geo["levels"][5], {"width": 32, "height": 20})

    def test_geometry_refuses_sizes_reference_refuses(self):
        with self.assertRaises(route.RouteError):
            route.reference_geometry(16, 512)

    def test_capture_plan_transition_dims_and_skip_sources(self):
        plan = route.capture_plan(1920, 1080)
        by_block = {r["block"]: r for r in plan["records"]}
        self.assertEqual(
            {b: (r["in_w"], r["in_h"], r["out_w"], r["out_h"],
                 r["skip_source_block"])
             for b, r in by_block.items()},
            {48: (60, 36, 120, 72, 22), 56: (120, 72, 240, 144, 14),
             62: (240, 144, 480, 288, 8),
             66: (480, 288, 960, 576, 4)})
        for r in plan["records"]:
            self.assertEqual((r["layout"], r["dtype"]),
                             ("NHWC", "e4m3"))
            self.assertIn("NOT the transition",
                          r["stock_boundary_warning"])
            self.assertEqual(
                r["files"]["input_file"]["elements"],
                r["in_c"] * r["in_w"] * r["in_h"])


class AssembleDumpTests(unittest.TestCase):
    """Synthetic captures: prove assembler mechanics/refusals only.
    Values are on the E4M3 grid and dims follow the pinned
    geometry for valid 128x128, as a real capture must."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        plan = route.capture_plan(128, 128)
        records = []
        for spec in plan["records"]:
            block = spec["block"]
            for side in ("input", "skip", "expected", "candidate"):
                count = spec["files"][f"{side}_file"]["elements"]
                base = [0.5, -0.25, 1.0, 0.125]
                values = [base[i % 4] for i in range(count)]
                if side == "candidate":
                    values = [v + 0.001 for v in values]
                (self.root / f"b{block}_{side}.f32").write_bytes(
                    struct.pack(f"<{count}f", *values))
            records.append({
                "block": block, "in_h": spec["in_h"],
                "in_w": spec["in_w"], "out_h": spec["out_h"],
                "out_w": spec["out_w"], "layout": "NHWC",
                "dtype": "e4m3", "capture_format": "f32le",
                "input_file": f"b{block}_input.f32",
                "skip_file": f"b{block}_skip.f32",
                "expected_file": f"b{block}_expected.f32",
                "candidate_file": f"b{block}_candidate.f32"})
        self.capture = {
            "format": "pne-boundary-capture-v1",
            "source_kind": "real_model_execution",
            "source_description": "synthetic unit-test fixture",
            "export_sha256": AUDITED_STAGE_SHA256,
            "tolerance_milli": 2,
            "reference": {
                "repo": route.PINNED_REFERENCE_REPO,
                "commit": route.PINNED_REFERENCE_COMMIT,
                "capture_point": route.REQUIRED_CAPTURE_POINT,
                "instrumentation": "synthetic fixture"},
            "input": {
                "valid_width": 128, "valid_height": 128,
                "features_sha256": "a" * 64,
                "description": "synthetic fixture"},
            "candidate": {"implementation": "fixture",
                          "version": "test"},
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

    def test_provenance_geometry_grid_and_tolerance_refusals(self):
        import copy
        good = copy.deepcopy(self.capture)
        # Unpinned reference commit / stock capture point / missing
        # input hash / missing candidate identity.
        for mutate in (
                lambda c: c["reference"].update(commit="0" * 40),
                lambda c: c["reference"].update(
                    capture_point="block-48"),
                lambda c: c["input"].update(features_sha256="nope"),
                lambda c: c.pop("candidate"),
                lambda c: c["records"][0].update(out_w=999),
                lambda c: c["records"][0].update(dtype="fp32"),
                lambda c: c["records"][0].pop("skip_file")):
            self.capture = copy.deepcopy(good)
            mutate(self.capture)
            self._write_capture()
            with self.assertRaises(route.RouteError):
                route.assemble_dump(self.capture_path, self.manifest)
        self.capture = good
        self._write_capture()
        # Expected off the E4M3 grid (wrong dtype/scaling/capture).
        spec = route.capture_plan(128, 128)["records"][0]
        count = spec["files"]["expected_file"]["elements"]
        (self.root / "b48_expected.f32").write_bytes(
            struct.pack(f"<{count}f", *([0.001] * count)))
        with self.assertRaises(route.RouteError):
            route.assemble_dump(self.capture_path, self.manifest)
        (self.root / "b48_expected.f32").write_bytes(struct.pack(
            f"<{count}f",
            *([0.5, -0.25, 1.0, 0.125][i % 4] for i in range(count))))
        # Candidate outside tolerance must not become vectors.
        (self.root / "b48_candidate.f32").write_bytes(
            struct.pack(f"<{count}f", *([0.75] * count)))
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


class AuditRegressionTests(unittest.TestCase):
    """Deep-audit regressions: scan truncation/false negatives and
    GPU Ada+/Vulkan-FP8 evidence."""

    def test_truncated_scan_absence_is_inconclusive(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for i in range(12):
                (root / f"f{i}.bin").write_bytes(b"x")
            with mock.patch.object(route, "MAX_SCAN_FILES", 5):
                result = route.discover(
                    [root], gpu={"nvidia_gpu_evidenced": False,
                                 "gpus": []})
            self.assertTrue(result["scan_truncated_at_cap"])
            self.assertFalse(result["scan_complete"])
            joined = "\n".join(result["blockers"])
            self.assertIn("scan incomplete", joined)
            self.assertIn("absence is NOT proven", joined)
            self.assertIn("inconclusive", joined)

    def test_missing_root_and_overlap_dedup(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "models").mkdir()
            (root / "models" / "manifest.json").write_text(
                json.dumps({"format": "x", "tensors": []}))
            result = route.discover(
                [root / "models", root, root / "missing"],
                gpu={"nvidia_gpu_evidenced": False, "gpus": []})
            # Overlapping roots scan models/ once: one manifest.
            self.assertEqual(len(result["manifests"]), 1)
            self.assertEqual(len(result["roots_missing"]), 1)
            self.assertFalse(result["scan_complete"])

    def test_pe_export_truncation_flagged(self):
        exports = [f"Export{i}" for i in range(600)]
        pe = route.parse_pe_names(synthetic_pe(exports, []))
        self.assertEqual(pe["exports_total"], 600)
        self.assertTrue(pe["exports_truncated"])
        self.assertLessEqual(len(pe["exports"]), route.MAX_PE_NAMES)

    def _gpu(self, smi_stdout, vulkan_stdout=None, smi_rc=0):
        def run(cmd, **kwargs):
            class Proc:
                returncode = 0
                stdout = ""
                stderr = ""
            proc = Proc()
            if "vulkaninfo" in cmd[0]:
                proc.stdout = vulkan_stdout or ""
            else:
                proc.returncode = smi_rc
                proc.stdout = smi_stdout
                proc.stderr = "field not supported" if smi_rc else ""
            return proc
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(route.shutil, "which",
                                  side_effect=lambda name: name):
            return route.gpu_probe(system32=Path(tmp), run=run,
                                   vulkaninfo="vulkaninfo")

    def test_pre_ada_gpu_is_not_reference_evidence(self):
        gpu = self._gpu("NVIDIA GeForce RTX 3060, 560.94, 8.6\n")
        self.assertTrue(gpu["nvidia_gpu_evidenced"])
        self.assertFalse(gpu["ada_or_newer_evidenced"])
        self.assertFalse(gpu["reference_gpu_requirements_evidenced"])
        with tempfile.TemporaryDirectory() as tmp:
            result = route.discover([Path(tmp)], gpu=gpu)
        self.assertIn("Ada-or-newer is NOT evidenced",
                      "\n".join(result["blockers"]))

    def test_ada_without_vulkan_fp8_is_not_evidence(self):
        gpu = self._gpu(
            "NVIDIA GeForce RTX 4070, 560.94, 8.9\n",
            vulkan_stdout="VK_KHR_cooperative_matrix : extension\n")
        self.assertTrue(gpu["ada_or_newer_evidenced"])
        self.assertTrue(gpu["vulkan_cooperative_matrix_evidenced"])
        self.assertFalse(gpu["vulkan_fp8_evidenced"])
        self.assertFalse(gpu["reference_gpu_requirements_evidenced"])
        with tempfile.TemporaryDirectory() as tmp:
            result = route.discover([Path(tmp)], gpu=gpu)
        self.assertIn("Vulkan cooperative-matrix/FP8 extensions "
                      "are NOT evidenced",
                      "\n".join(result["blockers"]))

    def test_ada_with_vulkan_coop_and_fp8_evidenced(self):
        gpu = self._gpu(
            "NVIDIA GeForce RTX 4070, 560.94, 8.9\n",
            vulkan_stdout=("VK_KHR_cooperative_matrix\n"
                           "VK_EXT_shader_float8\n"))
        self.assertTrue(gpu["reference_gpu_requirements_evidenced"])
        self.assertEqual(gpu["gpus_detail"][0]["compute_cap"], 8.9)

    def test_old_driver_without_compute_cap_stays_unevidenced(self):
        calls = []

        def run(cmd, **kwargs):
            calls.append(cmd)
            class Proc:
                returncode = 1 if "compute_cap" in cmd[1] else 0
                stdout = "NVIDIA GeForce RTX 4070, 470.00\n"
                stderr = "unknown field"
            return Proc()
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(route.shutil, "which",
                                  return_value="nvidia-smi"):
            gpu = route.gpu_probe(system32=Path(tmp), run=run,
                                  vulkaninfo="")
        self.assertTrue(gpu["nvidia_gpu_evidenced"])
        self.assertIsNone(gpu["gpus_detail"][0]["compute_cap"])
        self.assertFalse(gpu["ada_or_newer_evidenced"])

    def test_redact_home_windows_variants(self):
        import os
        with mock.patch.dict(os.environ,
                             {"USERPROFILE": r"C:\Users\Deniz"}):
            out = route._redact(
                {"a": r"C:\Users\Deniz\Desktop\NR",
                 "b": "c:/users/deniz/Desktop/NR"},
                r"C:\Users\Deniz")
        self.assertNotIn("Deniz", json.dumps(out))
        self.assertNotIn("deniz", json.dumps(out))
