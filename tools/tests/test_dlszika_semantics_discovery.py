import json, struct, sys, tempfile, unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.dlszika_semantics_discovery import discover, segments
from tools.validate_model_manifest import reference_layout_sizes

class DiscoveryTest(unittest.TestCase):
    def fixture(self, shift):
        ref = reference_layout_sizes()
        names = ["block1.layer0.layer", "block5.layer0.layer"]
        tensors, blob = [], bytearray(b"H" * 67)
        for name in names:
            payload = bytearray(b"\x10" * ref[name])
            for kind, off, size in segments(name):
                if kind == "pad":
                    payload[off:off+size] = b"\0" * size
                elif kind == "f16":
                    for i in range(off, off+size, 2):
                        struct.pack_into("<H", payload, i, 0x3c00)
            record = b"X" * shift + payload + b"Y" * (40 - shift)
            tensors.append({"name": name, "offset": len(blob),
                            "size": len(record), "is_weight": True})
            blob += record
            blob += b"\0" * 16 + b"next-name-placeholder!"[:20]
        manifest = {"blocks": [{"attrs": []}], "tensors": tensors,
                    "source_commit": "9d08f41"}
        d = tempfile.mkdtemp()
        mp, wp = Path(d)/"manifest.json", Path(d)/"weights.bin"
        mp.write_text(json.dumps(manifest)); wp.write_bytes(blob)
        return mp, wp

    def test_prefix_shift_derived_exactly(self):
        r = discover(*self.fixture(40))
        self.assertEqual(r["payload_shift"], 40)
        self.assertEqual(r["payload_shift_verdict"], "derived_exact_zero_pads")
        self.assertFalse(r["app_generation_allowed"])

    def test_suffix_shift_derived_exactly(self):
        r = discover(*self.fixture(0))
        self.assertEqual(r["payload_shift"], 0)

    def test_graph_and_vectors_verdicts(self):
        r = discover(*self.fixture(0))
        self.assertEqual(r["payload_shift"], 0)
        self.assertEqual(r["shift_margin"]["best_pad_zero_ratio"], 1.0)
        self.assertIn("graph", r); self.assertFalse(r["boundary_vectors"]["pinned"])
        self.assertEqual(len(r["blockers"]), 6)  # shift proven, 6 remain
        self.assertFalse(r["dispatch_allowed"])

    def test_dll_strings_only_counts(self):
        mp, wp = self.fixture(40)
        dll = Path(tempfile.mkdtemp())/"x.dll"
        dll.write_bytes(b"DLSS neural blend\x00" + "motion".encode("utf-16le"))
        r = discover(mp, wp, dll)
        self.assertGreaterEqual(r["dll"]["keyword_counts"]["dlss"], 1)
        self.assertGreaterEqual(r["dll"]["keyword_counts"]["motion"], 1)

if __name__ == "__main__":
    unittest.main()
