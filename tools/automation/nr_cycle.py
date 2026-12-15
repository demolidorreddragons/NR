#!/usr/bin/env python3
"""NR dev-cycle automation: RPI install/uninstall, klog, verify.

Safety: dry-run by default. Mutating steps require --execute AND
env NR_AUTOMATION_CONFIRM=<step> (install|uninstall) matching the step,
so a workflow dispatch alone can never install without explicit input.
"""
import argparse, hashlib, http.server, json, os, socket, sys, threading, time, urllib.request

PS4_IP = os.environ.get("PS4_IP", "192.168.0.17")
TITLE_ID = "PNEU00001"

def post(path, payload, ip=PS4_IP, timeout=15):
    req = urllib.request.Request(f"http://{ip}:12800{path}",
        data=json.dumps(payload).encode(), headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.status, json.loads(r.read() or b"{}")

def get(path, ip=PS4_IP, timeout=10):
    with urllib.request.urlopen(f"http://{ip}:12800{path}", timeout=timeout) as r:
        return r.status, r.read().decode(errors="replace")

def is_exists(ip=PS4_IP):
    return post("/api/is_exists", {"title_id": TITLE_ID}, ip)

def serve_pkg(pkg_path, port=18080):
    """Range-capable static server for exactly one pkg file."""
    directory, name = os.path.split(os.path.abspath(pkg_path))
    class H(http.server.SimpleHTTPRequestHandler):
        def __init__(self, *a, **k): super().__init__(*a, directory=directory, **k)
        def log_message(self, *a): pass
        def do_GET(self):
            if self.path.lstrip("/") != name:
                self.send_error(404); return
            super().do_GET()
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", port), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, name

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
        status, body = post("/api/install", {"type": "direct", "packages": [url]}, ip)
        print(f"NR_INSTALL status={status} body={body}")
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

def main():
    p = argparse.ArgumentParser(); sub = p.add_subparsers(dest="cmd", required=True)
    for name in ("probe", "uninstall", "klog"):
        s = sub.add_parser(name); s.add_argument("--execute", action="store_true")
        s.add_argument("--seconds", type=int, default=30)
    s = sub.add_parser("install"); s.add_argument("pkg"); s.add_argument("--execute", action="store_true")
    a = p.parse_args()
    if a.cmd == "probe": print(f"RPI_IS_EXISTS {is_exists()}")
    elif a.cmd == "install": install(a.pkg, execute=a.execute)
    elif a.cmd == "uninstall": uninstall(execute=a.execute)
    elif a.cmd == "klog": capture_klog(a.seconds)

if __name__ == "__main__":
    main()
