#!/usr/bin/env python3
"""Final-objectives release gate (Deniz rule, 2026-12-15).

Fail-closed: the project may only be declared complete when the ceded
neural graph has zero dispatch blockers AND a real generated FG frame
has presented on device. Own-neural MLP and raw-copy proof never count.
Intermediate experimental builds are not blocked by this gate; final
release/conclusion is.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CEDED = ROOT / "platform/ps4/gcn8/host/ceded_neural.cpp"
EVIDENCE = ROOT / "docs/FINAL_OBJECTIVES_EVIDENCE.md"


def ceded_blockers(text):
    m = re.search(r"kCededDispatchBlockerNames\[\]\s*=\s*\{(.*?)\};", text, re.S)
    if not m:
        return None
    return re.findall(r'"([a-z0-9_]+)"', m.group(1))


def main():
    problems = []
    try:
        blockers = ceded_blockers(CEDED.read_text())
    except OSError:
        blockers = None
    if blockers is None:
        problems.append("ceded_blocker_list_unparseable")
    elif blockers:
        problems.append("ceded_dispatch_blockers_open:" + ",".join(blockers))
    ev = EVIDENCE.read_text() if EVIDENCE.exists() else ""
    if "fg_presented_generated=1" not in ev:
        problems.append("fg_generated_frame_not_presented_on_device")
    if "ceded_neural_visible=1" not in ev:
        problems.append("ceded_neural_not_visible_on_device")
    if problems:
        print("FINAL_OBJECTIVES_GATE FAIL " + " ".join(problems))
        return 1
    print("FINAL_OBJECTIVES_GATE PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
