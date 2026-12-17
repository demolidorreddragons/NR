import json, struct, sys, tempfile, unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.dlszika_semantics_discovery import discover, segments
from tools.validate_model_manifest import reference_layout_sizes

class DiscoveryTest(unittest.TestCase):
    def fixture(self, shift, declared_delta=0, gap_names=True):
        """Framing as evidenced: 32 B file header + gap-style
        16 B field + first name (=67), records of ref+40, gaps of
        16 B field + next name.  declared_delta simulates stream
        coordinates: manifest offsets = file offsets + delta."""
        ref = reference_layout_sizes()
        names = ["block1.layer0.layer", "block5.layer0.layer"]
        tensors, blob = [], bytearray(b"H" * 32)
        for i, name in enumerate(names):
            field = struct.pack("<QQ", ref[name] + 40, len(name))
            blob += field + (name.encode() if gap_names
                             else b"?" * len(name))
            payload = bytearray(b"\x10" * ref[name])
            for kind, off, size in segments(name):
                if kind == "pad":
                    payload[off:off+size] = b"\0" * size
                elif kind == "f16":
                    for j in range(off, off+size, 2):
                        struct.pack_into("<H", payload, j, 0x3c00)
            record = b"X" * shift + payload + b"Y" * (40 - shift)
            tensors.append({"name": name,
                            "offset": len(blob) + declared_delta,
                            "size": len(record), "is_weight": True})
            blob += record
        manifest = {"blocks": [{"attrs": []}], "tensors": tensors,
                    "source_commit": "9d08f41"}
        d = tempfile.mkdtemp()
        mp, wp = Path(d)/"manifest.json", Path(d)/"weights.bin"
        mp.write_text(json.dumps(manifest)); wp.write_bytes(blob)
        return mp, wp

    def test_prefix_shift_derived_exactly(self):
        r = discover(*self.fixture(40))
        self.assertEqual(r["framing"]["framing_delta"], 0)
        self.assertEqual(r["displacement"], 40)
        self.assertEqual(r["payload_shift"], 40)
        self.assertFalse(r["app_generation_allowed"])

    def test_suffix_shift_derived_exactly(self):
        r = discover(*self.fixture(0))
        self.assertEqual(r["payload_shift"], 0)

    def test_stream_coordinate_delta_separated_from_shift(self):
        # Declared offsets 24 past file positions (extent=file+24
        # shape): gap names derive delta=-24, pads derive
        # displacement=16, hence shift=40 -- not shift=16.
        r = discover(*self.fixture(40, declared_delta=24))
        self.assertEqual(r["framing"]["framing_delta"], -24)
        self.assertEqual(r["displacement"], 16)
        self.assertEqual(r["payload_shift"], 40)
        self.assertEqual(r["framing"]["extent_minus_file"], 24)

    def test_pads_alone_do_not_derive_shift(self):
        # Exact pads but gaps carry no names: displacement is
        # derived, delta/shift separation is not, blocker stays.
        r = discover(*self.fixture(40, gap_names=False))
        self.assertEqual(r["displacement"], 40)
        self.assertIsNone(r["framing"]["framing_delta"])
        self.assertIsNone(r["payload_shift"])
        self.assertIn("record_framing_payload_unproven", r["blockers"])

    def test_gap_fields_and_header(self):
        r = discover(*self.fixture(0))
        fields = r["framing"]["gap_fields"][0]
        self.assertEqual(fields["field_matches"]["off0_<Q_size"], 1)
        self.assertEqual(fields["field_matches"]["off8_<Q_name_len"], 1)
        head = r["framing"]["header_trailer"][0]
        self.assertEqual(head["header_bytes"], 67)
        self.assertEqual(head["first_name_at"], 48)  # 32 header + 16 field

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
        dll.write_bytes(b"DLSS neural blend block1.layer0.layer\x00"
                        + "motion".encode("utf-16le"))
        r = discover(mp, wp, dll)
        self.assertGreaterEqual(r["dll"]["keyword_counts"]["dlss"], 1)
        self.assertGreaterEqual(r["dll"]["keyword_counts"]["motion"], 1)
        self.assertEqual(r["dll"]["manifest_tensor_names_present"], 1)

if __name__ == "__main__":
    unittest.main()
