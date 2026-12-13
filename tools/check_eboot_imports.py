#!/usr/bin/env python3
"""Gate the installer eboot's direct imports (PKG 018 crash).

PKG 018 (APP_VER 01.13) crashed before main on the console:
CE-34878-0, klog exception 0xa0020101
(PRX_NOT_RESOLVED_FUNCTION), PNEU00001, no [PNE] log line.
Dumping the built installer.elf showed its only delta over
the pre-menu eboot that launched was 14 new direct imports:
scePad* x4, sceUserService* x2, libkernel direct-memory/
equeue x6 and sceKernelLoadStartModule+sceKernelDlsym, plus
DT_NEEDED libScePad.so/libSceUserService.so. Static -lc++
added no new undefined symbols (poll/madvise/_readv etc.
were already imported by the launching eboot).

The menu now resolves Pad/UserService/direct-memory/equeue
at runtime through the two bootstrap calls (the VideoOut
pattern). This gate fails the build if the eboot's direct
imports ever leave the allowlist below: the launching
pre-menu import set plus those two bootstrap calls. Adding
a direct import requires updating this list with console
evidence that the symbol resolves in the app process.
"""
import re
import subprocess
import sys

ALLOWED_NEEDED = {"libkernel.so", "libSceSystemService.so"}

ALLOWED_UNDEFINED = {
    # Launching pre-menu eboot import set (musl static libc
    # against libkernel + notification/usleep).
    "__error", "_exit", "_fcntl", "_ioctl", "_open", "_read",
    "_readv", "_write", "_writev", "close", "fsync", "lseek",
    "madvise", "mkdir", "mmap", "munmap", "poll", "read",
    "rename", "rmdir", "sceKernelSendNotificationRequest",
    "sceKernelUsleep", "stat", "unlink", "write",
    # Runtime-resolution bootstrap (VideoOut pattern; also
    # used by the OpenOrbis using_library/piglet samples).
    "sceKernelDlsym", "sceKernelLoadStartModule",
}


def parse_readelf(dynamic_text, dynsym_text):
    needed = set(re.findall(r"\(NEEDED\).*\[([^\]]+)\]", dynamic_text))
    undefined = set()
    for line in dynsym_text.splitlines():
        parts = line.split()
        if len(parts) >= 8 and parts[6] == "UND" and parts[7]:
            undefined.add(parts[7].split("@")[0])
    return needed, undefined


def check(needed, undefined):
    problems = []
    for lib in sorted(needed - ALLOWED_NEEDED):
        problems.append(f"DT_NEEDED not allowlisted: {lib}")
    for sym in sorted(undefined - ALLOWED_UNDEFINED):
        problems.append(f"direct import not allowlisted: {sym}")
    if not undefined:
        problems.append("no undefined symbols parsed; refusing to pass")
    return problems


def main(argv):
    if len(argv) == 2 and argv[1] == "--from-text":
        dynamic_text, _, dynsym_text = sys.stdin.read().partition(
            "---DYNSYM---")
    elif len(argv) == 2:
        dynamic_text = subprocess.run(
            ["readelf", "-d", "-W", argv[1]], check=True,
            capture_output=True, text=True).stdout
        dynsym_text = subprocess.run(
            ["readelf", "--dyn-syms", "-W", argv[1]], check=True,
            capture_output=True, text=True).stdout
    else:
        print(__doc__)
        return 2
    needed, undefined = parse_readelf(dynamic_text, dynsym_text)
    problems = check(needed, undefined)
    print(f"EBOOT_IMPORTS needed={sorted(needed)} "
          f"undefined={len(undefined)}")
    for problem in problems:
        print(f"EBOOT_IMPORTS FAIL: {problem}", file=sys.stderr)
    if problems:
        return 1
    print("EBOOT_IMPORTS PASS: direct imports within allowlist")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
