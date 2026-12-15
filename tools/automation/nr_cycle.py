#!/usr/bin/env python3
"""NR dev-cycle automation: RPI install/uninstall, klog, verify.

Safety: dry-run by default. Mutating steps require --execute AND
env NR_AUTOMATION_CONFIRM=<step> (install|uninstall) matching the step,
so a workflow dispatch alone can never install without explicit input.
"""
import argparse, ftplib, hashlib, http.server, io, json, os, re, socket, struct, sys, threading, time, urllib.error, urllib.request

PS4_IP = os.environ.get("PS4_IP", "192.168.0.17")
TITLE_ID = "PNEU00001"

def _parse_body(raw):
    # NextGen legacy errors can carry unquoted hex numbers
    # (error_code: 0x80990088); keep the raw text if strict JSON fails.
    try:
        return json.loads(raw or b"{}")
    except ValueError:
        return {"raw": (raw or b"").decode(errors="replace")}

def post(path, payload, ip=PS4_IP, timeout=15):
    """POST JSON; HTTP errors return (status, body) instead of raising.

    RPI NextGen answers parameter/validation failures with HTTP 500
    and {"status":"fail","error":"<message>"} -- discarding that body
    (the 2026-12-15 install failure) hides the actual reason.
    """
    req = urllib.request.Request(f"http://{ip}:12800{path}",
        data=json.dumps(payload).encode(), headers={"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, _parse_body(r.read())
    except urllib.error.HTTPError as e:
        return e.code, _parse_body(e.read())

def get(path, ip=PS4_IP, timeout=10):
    try:
        with urllib.request.urlopen(f"http://{ip}:12800{path}", timeout=timeout) as r:
            return r.status, r.read().decode(errors="replace")
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode(errors="replace")

def is_exists(ip=PS4_IP):
    return post("/api/is_exists", {"title_id": TITLE_ID}, ip)

def serve_pkg(pkg_path, port=18080):
    """Range-capable server for exactly one pkg file.

    SimpleHTTPRequestHandler ignores Range (always 200 full body);
    BGFT/RPI fetch the pkg header and pieces with Range requests,
    so answer 206/Content-Range properly, plus HEAD. Every request
    is logged (method, range, status) so a failed install shows
    whether the PS4 ever reached this server (firewall vs payload).
    """
    pkg_path = os.path.abspath(pkg_path)
    name = os.path.basename(pkg_path)
    size = os.path.getsize(pkg_path)
    requests = []
    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def _serve(self, head_only):
            if self.path.lstrip("/").split("?")[0] != name:
                requests.append((self.command, self.headers.get("Range"), 404))
                self.send_error(404); return
            start, end, status = 0, size - 1, 200
            rng = self.headers.get("Range", "")
            m = re.fullmatch(r"bytes=(\d*)-(\d*)", rng.strip())
            if m and (m.group(1) or m.group(2)):
                if m.group(1):
                    start = int(m.group(1))
                    end = int(m.group(2)) if m.group(2) else size - 1
                else:  # suffix range
                    start = max(0, size - int(m.group(2)))
                if start >= size or end < start:
                    requests.append((self.command, rng, 416))
                    self.send_response(416)
                    self.send_header("Content-Range", f"bytes */{size}")
                    self.end_headers(); return
                end = min(end, size - 1); status = 206
            length = end - start + 1
            requests.append((self.command, rng or None, status))
            print(f"NR_SERVE {self.command} range={rng or '-'} status={status} bytes={length}", flush=True)
            self.send_response(status)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("Content-Length", str(length))
            if status == 206:
                self.send_header("Content-Range", f"bytes {start}-{end}/{size}")
            self.end_headers()
            if head_only:
                return
            with open(pkg_path, "rb") as f:
                f.seek(start); remaining = length
                while remaining > 0:
                    chunk = f.read(min(262144, remaining))
                    if not chunk: break
                    self.wfile.write(chunk); remaining -= len(chunk)
        def do_GET(self): self._serve(False)
        def do_HEAD(self): self._serve(True)
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", port), H)
    srv.requests = requests
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, name

def preflight_pkg_url(url):
    """Fetch the first KiB of our own served URL with a Range request.

    Proves the server answers 206 and the pkg magic is intact before
    asking RPI to install; a failure here is local, not RPI's.
    """
    req = urllib.request.Request(url, headers={"Range": "bytes=0-1023"})
    with urllib.request.urlopen(req, timeout=10) as r:
        head = r.read()
        magic_ok = head[:4] == b"\x7fCNT"
        print(f"NR_INSTALL preflight status={r.status} "
              f"content_range={r.headers.get('Content-Range')} magic_ok={magic_ok}")
        return r.status == 206 and magic_ok

def local_ip_toward(ip):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.connect((ip, 12800)); addr = s.getsockname()[0]; s.close(); return addr

def install(pkg_path, ip=PS4_IP, execute=False):
    sha = hashlib.sha256(open(pkg_path, "rb").read()).hexdigest()
    print(f"NR_INSTALL pkg={pkg_path} sha256={sha} bytes={os.path.getsize(pkg_path)}")
    if not execute:
        print("NR_INSTALL dry_run=true (pass --execute + NR_AUTOMATION_CONFIRM=install)")
        return {"dry_run": True, "sha256": sha}
    require_confirm("install")
    srv, name = serve_pkg(pkg_path)
    try:
        url = f"http://{local_ip_toward(ip)}:18080/{name}"
        print(f"NR_INSTALL url={url}")
        if not preflight_pkg_url(url):
            sys.exit("install preflight failed: served pkg URL does not "
                     "answer Range 206 with pkg magic; not calling RPI")
        status, body = post("/api/install", {"type": "direct", "packages": [url]}, ip)
        print(f"NR_INSTALL status={status} body={body}")
        print(f"NR_SERVE requests={srv.requests}")
        if status != 200 or str(body.get("status", "")).lower() == "fail":
            # NextGen v2 logs name the server-side reason.
            print(f"NR_INSTALL rpi_logs={get('/api/v2/logs', ip)}")
            hint = ("no request reached the pkg server: Windows Firewall "
                    "inbound TCP 18080 or wrong runner IP; add rule "
                    "NR-RPI-18080 (workflow step) and check url host"
                    if not srv.requests else "PS4 reached server; see rpi_logs")
            sys.exit(f"RPI install failed status={status} body={body} "
                     f"serve_requests={srv.requests} hint={hint}")
        task_id = body.get("task_id")
        deadline = time.time() + 600
        while task_id is not None and time.time() < deadline:
            time.sleep(3)
            _, prog = post("/api/get_task_progress", {"task_id": task_id}, ip)
            print(f"NR_INSTALL progress={prog}")
            if str(prog.get("status", "")).lower() not in ("success", "running", ""):
                break
            total, done = prog.get("length_total"), prog.get("transferred_total")
            if total and done and str(total) == str(done):
                break
    finally:
        srv.shutdown()
    print(f"NR_INSTALL verify is_exists={is_exists(ip)}")
    return {"sha256": sha}

def cleanup_pkgs(keep_name=None, ip=PS4_IP, execute=False):
    """List /data/pkg (+old) via FTP; delete superseded NR pkgs only.

    2026-12-15: /data had 0B free and RPI/BGFT failed downloading the
    pkg header (sceHttp 0x80431068) -- accumulated DLSZIKA pkgs in
    /data/pkg and /data/pkg/old filled the disk. Only files matching
    DLSZIKA-experimental-*.pkg / PS4-Neural-Engine-*.pkg are removed,
    never third-party pkgs, and keep_name (the pkg being installed)
    is preserved. Dry-run lists candidates + total bytes.
    """
    pats = ("DLSZIKA-experimental-", "PS4-Neural-Engine-")
    total = 0; victims = []
    with ftp_connect(ip) as ftp:
        for d in ("/data/pkg", "/data/pkg/old"):
            try: names = ftp.nlst(d)
            except Exception: continue
            for n in names:
                base = n.rsplit("/", 1)[-1]
                if not (base.startswith(pats) and base.endswith(".pkg")): continue
                if keep_name and base == keep_name: continue
                try: size = ftp.size(f"{d}/{base}") or 0
                except Exception: size = 0
                victims.append((f"{d}/{base}", size)); total += size
        print(f"NR_CLEANUP candidates={len(victims)} bytes={total} keep={keep_name}")
        for path, size in victims: print(f"NR_CLEANUP {path} bytes={size}")
        if not execute:
            print("NR_CLEANUP dry_run=true"); return {"dry_run": True, "bytes": total}
        require_confirm("cleanup")
        for path, _ in victims: ftp.delete(path)
        print(f"NR_CLEANUP deleted={len(victims)} freed_bytes={total}")
    return {"deleted": len(victims), "bytes": total}

def uninstall(ip=PS4_IP, execute=False):
    if not execute:
        print("NR_UNINSTALL dry_run=true"); return {"dry_run": True}
    require_confirm("uninstall")
    print(f"NR_UNINSTALL {post('/api/uninstall_game', {'title_id': TITLE_ID}, ip)}")
    print(f"NR_UNINSTALL verify is_exists={is_exists(ip)}")

def require_confirm(step):
    if os.environ.get("NR_AUTOMATION_CONFIRM") != step:
        sys.exit(f"refusing: set NR_AUTOMATION_CONFIRM={step} (explicit authorization)")

def capture_klog(seconds=30, ip=PS4_IP, out="klog.txt"):
    deadline = time.time() + seconds; data = b""
    with socket.create_connection((ip, 3232), timeout=5) as s:
        s.settimeout(1)
        while time.time() < deadline:
            try: data += s.recv(8192)
            except socket.timeout: pass
    open(out, "wb").write(data)
    hits = [l for l in data.decode(errors="replace").splitlines()
            if any(k in l.lower() for k in ("plugin", "pne", "goldhen", "overlay", "bubble"))]
    print(f"KLOG_CAPTURED bytes={len(data)} hits={len(hits)}")
    for l in hits[-50:]: print(l)
    return data

# --- verify_deploy: klog build-hash check, fail-closed ---
# The plugin logs build=git-<12 hex> (PNE_BUILD_ID from the
# Makefile git rev-parse) on plugin_load / component_status /
# overlay_toggle / flip_event lines. A deploy is verified
# only when the capture contains at least one such line and
# EVERY build id in it matches the expected commit: a stale
# PRX still loaded, a mixed capture, or no build line at all
# all fail closed (never "probably the new one").
_BUILD_RE = re.compile(r"build=git-([0-9a-f]{7,40})\b")

def parse_klog_builds(text):
    return _BUILD_RE.findall(text or "")

def verify_deploy(klog_text, expected):
    """Return (ok, reason, builds). expected: commit hash,
    optionally git- prefixed; >=7 hex. The logged id is the
    12-hex short form, so it must be a prefix of expected
    (or expected a prefix of it when expected is shorter)."""
    exp = (expected or "").strip().lower()
    if exp.startswith("git-"): exp = exp[4:]
    builds = parse_klog_builds(klog_text)
    if not re.fullmatch(r"[0-9a-f]{7,40}", exp):
        return False, "expected_hash_invalid", builds
    if not builds:
        return False, "no_build_line_in_klog", builds
    def matches(b):
        return exp.startswith(b) or b.startswith(exp)
    bad = [b for b in builds if not matches(b)]
    if bad:
        return False, f"build_mismatch logged={sorted(set(bad))} expected={exp}", builds
    return True, "build_match", builds

def verify_deploy_file(klog_path, expected):
    with open(klog_path, errors="replace") as f: text = f.read()
    ok, reason, builds = verify_deploy(text, expected)
    print(f"NR_VERIFY_DEPLOY ok={str(ok).lower()} reason={reason} "
          f"builds={sorted(set(builds))} expected={expected}")
    if not ok:
        sys.exit(f"verify_deploy failed closed: {reason}")
    return ok
# --- Launch + internal screenshot (docs/AUTOMATION_PIPELINE.md) ---
# App route: FTP-write exact-token request; NR app consumes it on
# open and launches via sceSystemServiceLaunchApp. Screenshot:
# FTP-write token; plugin dumps raw surface + meta; host pulls and
# de-tiles (offset math mirrors display_overlay.cpp) to BMP.
def ftp_connect(ip=PS4_IP):
    ftp = ftplib.FTP(); ftp.connect(ip, 2121, timeout=15)
    ftp.login(); return ftp

def ftp_write(path, data, ip=PS4_IP):
    with ftp_connect(ip) as ftp:
        ftp.storbinary(f"STOR {path}", io.BytesIO(data))

def ftp_read(path, ip=PS4_IP):
    buf = io.BytesIO()
    with ftp_connect(ip) as ftp:
        ftp.retrbinary(f"RETR {path}", buf.write)
    return buf.getvalue()

def launch_request(title_id, ip=PS4_IP, execute=False):
    if not re.fullmatch(r"[A-Z]{4}[0-9]{5}", title_id or ""):
        sys.exit(f"refusing: invalid title id {title_id!r}")
    print(f"NR_LAUNCH title={title_id} via=nr_app_request")
    if not execute:
        print("NR_LAUNCH dry_run=true (pass --execute + NR_AUTOMATION_CONFIRM=launch)")
        return {"dry_run": True}
    require_confirm("launch")
    ftp_write("/data/GoldHEN/nr_launch_request.txt",
              f"NR_LAUNCH_V1 {title_id}\n".encode(), ip)
    print("NR_LAUNCH request_written=true (open the NR app to launch)")
    return {"written": True}

def _bit(v, n): return (v >> n) & 1

def display_offset(x, y, width, pitch, tiling, neo):
    """Byte offset; mirrors pixel_offset_unchecked in
    platform/ps4/gcn8/host/display_overlay.cpp exactly."""
    if tiling == 1:
        return (y * pitch + x) * 4
    if neo and width == 3840:
        if ((y >> 5) & 3) in (1, 2): x ^= 32
        tile = x >> 3
        x = (((tile & ~3) + (0, 2, 3, 1)[tile & 3]) << 3) | (x & 7)
    macro = (((y >> 7) * (pitch >> 7) + (x >> 7)) * 512 if neo
             else ((y >> 6) * (pitch >> 7) + (x >> 7)) * 256)
    idx = (_bit(x,0) | _bit(x,1) << 1 | _bit(y,0) << 2 |
           _bit(x,2) << 3 | _bit(y,1) << 4 | _bit(y,2) << 5)
    total = macro + idx * 4 + (((y >> 3) & 1) * 256 if neo else 0)
    tx, ty = x >> 3, y >> 3
    if neo:
        pipe = ((_bit(tx,1) ^ _bit(ty,0)) | (_bit(tx,0) ^ _bit(ty,1)) << 1 |
                (_bit(tx,2) ^ _bit(ty,3)) << 2 | (_bit(tx,3) ^ _bit(ty,2)) << 3)
        bx, by = tx >> 4, ty >> 1
        bank = (_bit(bx,0) ^ _bit(by,2) |
                (_bit(bx,1) ^ _bit(by,1) ^ _bit(by,2)) << 1 |
                (_bit(bx,2) ^ _bit(by,0)) << 2)
        pipe_bits, bank_bits = 4, 3
    else:
        pipe = ((_bit(tx,0) ^ _bit(ty,0) ^ _bit(tx,1)) |
                (_bit(tx,1) ^ _bit(ty,1)) << 1 | (_bit(tx,2) ^ _bit(ty,2)) << 2)
        bx, by = tx >> 3, ty
        bank = (_bit(bx,0) ^ _bit(by,3) |
                (_bit(bx,1) ^ _bit(by,2) ^ _bit(by,3)) << 1 |
                (_bit(bx,2) ^ _bit(by,1)) << 2 | (_bit(bx,3) ^ _bit(by,0)) << 3)
        pipe_bits, bank_bits = 3, 4
    return ((total & 255) | pipe << 8 | bank << (8 + pipe_bits) |
            (total >> 8) << (8 + pipe_bits + bank_bits))

def unpack_rgb(fmt, px):
    if fmt == 0x88000000:  # A2R10G10B10 -> 8-bit
        return (((px >> 20) & 1023) >> 2, ((px >> 10) & 1023) >> 2,
                (px & 1023) >> 2)
    return ((px >> 16) & 255, (px >> 8) & 255, px & 255)  # A8R8G8B8

def layout_score(raw, meta, neo):
    w, h, pitch = meta["width"], meta["height"], meta["pitch"]
    score = samples = 0
    for y in range(16, h - 16, 7):
        for x in range(16, w - 16, 7):
            def px(xx, yy):
                o = display_offset(xx, yy, w, pitch, meta["tiling"], neo)
                return unpack_rgb(meta["format"],
                                  struct.unpack_from("<I", raw, o)[0])
            a, b, c = px(x, y), px(x + 1, y), px(x, y + 1)
            score += sum(abs(a[i] - b[i]) + abs(a[i] - c[i]) for i in range(3))
            samples += 1
    return score / samples if samples else float("inf")

def raw_to_bmp(raw, meta, out_path, scale=2):
    """De-tile raw dump to 24bpp BMP, downscaled. Layout (base vs
    Neo) chosen by smoothness score, like the overlay detector;
    linear surfaces skip scoring. Returns chosen layout name."""
    w, h, pitch = meta["width"], meta["height"], meta["pitch"]
    if meta["tiling"] == 1:
        neo, layout = False, "linear"
    else:
        neo = layout_score(raw, meta, True) < layout_score(raw, meta, False)
        layout = "neo" if neo else "base"
    ow, oh = w // scale, h // scale
    row = (ow * 3 + 3) & ~3
    body = bytearray(row * oh)
    for oy in range(oh):
        y = oy * scale
        base = (oh - 1 - oy) * row
        for ox in range(ow):
            o = display_offset(ox * scale, y, w, pitch, meta["tiling"], neo)
            r, g, b = unpack_rgb(meta["format"],
                                 struct.unpack_from("<I", raw, o)[0])
            i = base + ox * 3
            body[i], body[i + 1], body[i + 2] = b, g, r
    header = (b"BM" + struct.pack("<IHHI", 54 + len(body), 0, 0, 54) +
              struct.pack("<IiiHHIIiiII", 40, ow, oh, 1, 24, 0,
                          len(body), 2835, 2835, 0, 0))
    open(out_path, "wb").write(header + body)
    print(f"NR_SCREENSHOT bmp={out_path} {ow}x{oh} layout={layout}")
    return layout

def parse_meta(text):
    meta = {}
    for kv in text.split():
        k, _, v = kv.partition("=")
        meta[k] = int(v, 16) if k == "format" else int(v)
    return meta

def screenshot(ip=PS4_IP, execute=False, out="nr_screenshot.bmp", timeout=60):
    print("NR_SCREENSHOT via=plugin_raw_dump")
    if not execute:
        print("NR_SCREENSHOT dry_run=true (pass --execute + NR_AUTOMATION_CONFIRM=screenshot)")
        return {"dry_run": True}
    require_confirm("screenshot")
    ftp_write("/data/GoldHEN/nr_screenshot_request.txt",
              b"NR_SCREENSHOT_V1\n", ip)
    deadline = time.time() + timeout
    while time.time() < deadline:
        time.sleep(2)
        try:
            meta = parse_meta(ftp_read(
                "/data/GoldHEN/nr_screenshot.meta", ip).decode())
            raw = ftp_read("/data/GoldHEN/nr_screenshot.raw", ip)
        except Exception:
            continue
        if len(raw) >= meta["bytes"]:
            return {"layout": raw_to_bmp(raw, meta, out)}
    sys.exit("screenshot timeout: no meta/raw from plugin "
             "(game running? plugin loaded?)")


def main():
    p = argparse.ArgumentParser(); sub = p.add_subparsers(dest="cmd", required=True)
    for name in ("probe", "uninstall", "klog", "cleanup"):
        s = sub.add_parser(name); s.add_argument("--execute", action="store_true")
        s.add_argument("--seconds", type=int, default=30)
    s = sub.add_parser("install"); s.add_argument("pkg"); s.add_argument("--execute", action="store_true")
    s = sub.add_parser("verify-deploy"); s.add_argument("--klog", required=True); s.add_argument("--expect", required=True)
    s = sub.add_parser("launch"); s.add_argument("title_id"); s.add_argument("--execute", action="store_true")
    s = sub.add_parser("screenshot"); s.add_argument("--execute", action="store_true"); s.add_argument("--out", default="nr_screenshot.bmp")
    s = sub.add_parser("convert"); s.add_argument("raw"); s.add_argument("meta"); s.add_argument("--out", default="nr_screenshot.bmp")
    a = p.parse_args()
    if a.cmd == "probe": print(f"RPI_IS_EXISTS {is_exists()}")
    elif a.cmd == "install": install(a.pkg, execute=a.execute)
    elif a.cmd == "uninstall": uninstall(execute=a.execute)
    elif a.cmd == "klog": capture_klog(a.seconds)
    elif a.cmd == "cleanup": cleanup_pkgs(execute=a.execute)
    elif a.cmd == "verify-deploy": verify_deploy_file(a.klog, a.expect)
    elif a.cmd == "launch": launch_request(a.title_id, execute=a.execute)
    elif a.cmd == "screenshot": screenshot(execute=a.execute, out=a.out)
    elif a.cmd == "convert":
        raw_to_bmp(open(a.raw, "rb").read(),
                   parse_meta(open(a.meta).read()), a.out)

if __name__ == "__main__":
    main()
