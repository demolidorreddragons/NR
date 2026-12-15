import os, struct, sys, unittest
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "automation"))
import nr_cycle

class LaunchScreenshot(unittest.TestCase):
    def test_launch_dry_run_and_validation(self):
        self.assertTrue(nr_cycle.launch_request("CUSA34384")["dry_run"])
        with self.assertRaises(SystemExit):
            nr_cycle.launch_request("bad;rm")
    def test_screenshot_dry_run(self):
        self.assertTrue(nr_cycle.screenshot()["dry_run"])
    def test_linear_bmp_roundtrip(self):
        w, h, pitch = 64, 64, 64
        raw = bytearray(pitch * 128 * 4)
        # A8R8G8B8 red at (0,0), green at (2,0)
        struct.pack_into("<I", raw, 0, 0xFFFF0000)
        struct.pack_into("<I", raw, 8, 0xFF00FF00)
        meta = {"format": 0x80000000, "tiling": 1, "width": w,
                "height": h, "pitch": pitch, "bytes": len(raw)}
        out = "/tmp/nr_test_shot.bmp"
        self.assertEqual(nr_cycle.raw_to_bmp(bytes(raw), meta, out), "linear")
        data = open(out, "rb").read()
        self.assertEqual(data[:2], b"BM")
        ow, oh = struct.unpack_from("<ii", data, 18)
        self.assertEqual((ow, oh), (32, 32))
    def test_offset_known_values(self):
        # Linear identity; tiled origin maps to 0 in both layouts.
        self.assertEqual(nr_cycle.display_offset(3, 2, 1920, 1920, 1, False),
                         (2 * 1920 + 3) * 4)
        self.assertEqual(nr_cycle.display_offset(0, 0, 3840, 3840, 0, True), 0)
        self.assertEqual(nr_cycle.display_offset(0, 0, 1920, 1920, 0, False), 0)
    def test_parse_meta(self):
        m = nr_cycle.parse_meta("format=0x88000000 tiling=0 width=3840 "
                                "height=2160 pitch=3840 bytes=123")
        self.assertEqual(m["format"], 0x88000000)
        self.assertEqual(m["width"], 3840)

if __name__ == "__main__":
    unittest.main()
