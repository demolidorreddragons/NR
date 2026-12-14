#!/usr/bin/env python3
"""Eboot direct-import gate (PKG 018 CE-34878-0 regression).

The installed PKG 018 crashed before main with klog
0xa0020101 PRX_NOT_RESOLVED_FUNCTION and no [PNE] log. Its
eboot's only import delta over the launching pre-menu eboot
was Pad/UserService/direct-memory/equeue direct imports.
Those must stay runtime-resolved, and the build gate must
reject them if they re-enter as direct imports.
"""
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import check_eboot_imports as gate

# The exact PKG 018 import set must fail the gate.
pkg018_needed = {"libkernel.so", "libSceSystemService.so",
                 "libScePad.so", "libSceUserService.so"}
pkg018_undefined = set(gate.ALLOWED_UNDEFINED) | {
    "scePadInit", "scePadOpen", "scePadGetHandle",
    "scePadReadState", "sceUserServiceInitialize",
    "sceUserServiceGetInitialUser",
    "sceKernelAllocateDirectMemory", "sceKernelMapDirectMemory",
    "sceKernelGetDirectMemorySize", "sceKernelCreateEqueue",
    "sceKernelDeleteEqueue", "sceKernelWaitEqueue",
}
problems = gate.check(pkg018_needed, pkg018_undefined)
assert len(problems) == 14, problems

# The fixed import set (pre-menu + bootstrap) passes; an
# empty parse never passes.
assert gate.check({"libkernel.so", "libSceSystemService.so"},
                  set(gate.ALLOWED_UNDEFINED)) == []
assert gate.check(set(), set()) != []

# --from-text mode parses readelf-shaped input end to end.
text = (" 0x1 (NEEDED) Shared library: [libScePad.so]\n"
        "---DYNSYM---\n"
        "     1: 0000000000000000     0 FUNC    GLOBAL DEFAULT  "
        "UND scePadInit\n")
run = subprocess.run(
    [sys.executable, str(ROOT / "tools/check_eboot_imports.py"),
     "--from-text"], input=text, capture_output=True, text=True)
assert run.returncode == 1 and "scePadInit" in run.stderr, run

build = (ROOT / "tools/build_pkg.sh").read_text()
assert "-lScePad" not in build and "-lSceUserService" not in build
assert "check_eboot_imports.py" in build
assert 'sfo TITLE Utf8 128 "DLSZIKA experimental $EXPERIMENTAL_VERSION"' in build
assert 'PKG_FILENAME="DLSZIKA-experimental-${EXPERIMENTAL_VERSION}.pkg"' in build
assert 'APP_VERSION="${APP_VERSION:-01.18}"' in build
assert (ROOT / "PKG_BUILD_NUMBER").read_text().strip() == "023"

menu = (ROOT / "installer/menu_app.cpp").read_text()
for token in ('load_module("libScePad.sprx")',
              'load_module("libSceUserService.sprx")',
              'load_module("libkernel.sprx")',
              'menu_exit(9, "runtime_resolve")',
              "DLSZIKA experimental 0.23"):
    assert token in menu, token
# No direct calls remain outside the dlsym name strings.
for call in ("scePadInit(", "scePadOpen(", "scePadReadState(",
             "sceUserServiceInitialize(",
             "sceKernelAllocateDirectMemory(",
             "sceKernelCreateEqueue("):
    assert call not in menu, call
print("eboot import allowlist contract PASS")
