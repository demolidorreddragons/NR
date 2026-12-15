import io, os, sys, tempfile, unittest, urllib.error, urllib.request
from unittest import mock
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "automation"))
import nr_cycle

class TestRpiInstallFix(unittest.TestCase):
    def _pkg(self):
        with tempfile.NamedTemporaryFile(suffix=".pkg", delete=False) as f:
            f.write(b"\x7fCNT" + bytes(range(256)) * 20); return f.name
    def test_serve_pkg_range_and_head(self):
        path = self._pkg(); srv, name = nr_cycle.serve_pkg(path, port=0)
        try:
            port = srv.server_address[1]
            url = f"http://127.0.0.1:{port}/{name}"
            self.assertTrue(nr_cycle.preflight_pkg_url(url))
            req = urllib.request.Request(url, headers={"Range": "bytes=100-199"})
            with urllib.request.urlopen(req, timeout=5) as r:
                self.assertEqual(r.status, 206)
                self.assertEqual(len(r.read()), 100)
                self.assertTrue(r.headers["Content-Range"].startswith("bytes 100-199/"))
            req = urllib.request.Request(url, method="HEAD")
            with urllib.request.urlopen(req, timeout=5) as r:
                self.assertEqual(r.status, 200)
                self.assertEqual(int(r.headers["Content-Length"]), os.path.getsize(path))
        finally:
            srv.shutdown()
    def test_post_returns_http500_body(self):
        body = b'{"status":"fail","error":"cannot fetch package"}'
        err = urllib.error.HTTPError("http://x/api/install", 500, "ISE", {}, io.BytesIO(body))
        with mock.patch.object(nr_cycle.urllib.request, "urlopen", side_effect=err):
            status, parsed = nr_cycle.post("/api/install", {"type": "direct", "packages": []})
        self.assertEqual(status, 500)
        self.assertEqual(parsed["error"], "cannot fetch package")
    def test_parse_body_unquoted_hex(self):
        parsed = nr_cycle._parse_body(b'{ "status": "fail", "error_code": 0x80990088 }')
        self.assertIn("0x80990088", parsed["raw"])

class TestCycle(unittest.TestCase):
    def test_install_dry_run_never_posts(self):
        with tempfile.NamedTemporaryFile(suffix=".pkg", delete=False) as f:
            f.write(b"\x7fCNT" + b"\0" * 100); path = f.name
        r = nr_cycle.install(path, execute=False)
        self.assertTrue(r["dry_run"]); self.assertEqual(len(r["sha256"]), 64)
    def test_uninstall_dry_run(self):
        self.assertTrue(nr_cycle.uninstall(execute=False)["dry_run"])
    def test_confirm_gate(self):
        os.environ.pop("NR_AUTOMATION_CONFIRM", None)
        with self.assertRaises(SystemExit):
            nr_cycle.require_confirm("install")

class TestVerifyDeploy(unittest.TestCase):
    KLOG = ("plugin_load entered build=git-c169338abcd1\n"
            "component_status bubble=x build=git-c169338abcd1 source=load\n")
    def test_match_full_and_short(self):
        self.assertTrue(nr_cycle.verify_deploy(self.KLOG, "c169338abcd1" + "f"*28)[0])
        self.assertTrue(nr_cycle.verify_deploy(self.KLOG, "git-c169338abcd1")[0])
        self.assertTrue(nr_cycle.verify_deploy(self.KLOG, "c169338")[0])
    def test_mismatch_fails_closed(self):
        ok, reason, _ = nr_cycle.verify_deploy(self.KLOG, "deadbeefcafe")
        self.assertFalse(ok); self.assertIn("build_mismatch", reason)
    def test_stale_mixed_capture_fails_closed(self):
        mixed = self.KLOG + "plugin_load entered build=git-0123456789ab\n"
        self.assertFalse(nr_cycle.verify_deploy(mixed, "c169338abcd1")[0])
    def test_no_build_line_fails_closed(self):
        ok, reason, _ = nr_cycle.verify_deploy("overlay_diag written=0\n", "c169338abcd1")
        self.assertFalse(ok); self.assertEqual(reason, "no_build_line_in_klog")
    def test_bad_expected_fails_closed(self):
        for bad in ("", "xyz", "c16933", "git-"):
            self.assertFalse(nr_cycle.verify_deploy(self.KLOG, bad)[0], bad)
    def test_file_exit_codes(self):
        with tempfile.NamedTemporaryFile("w", suffix=".log", delete=False) as f:
            f.write(self.KLOG); path = f.name
        self.assertTrue(nr_cycle.verify_deploy_file(path, "c169338abcd1"))
        with self.assertRaises(SystemExit):
            nr_cycle.verify_deploy_file(path, "deadbeefcafe")

if __name__ == "__main__":
    unittest.main()
