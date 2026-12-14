#!/usr/bin/env python3
"""FG app gate: implementation completeness, not device proof.

Refuses app generation if menu opt-ins, synthesis, own-neural
generated-frame pass, substitute presentation, or calibration
wiring regress. Console presentation proof is separate and
must not be claimed here.
"""
import sys
from pathlib import Path

def main(root=None):
    root = Path(root or Path(__file__).resolve().parent.parent)
    checks = {
        "platform/ps4/goldhen/plugin/nr_runtime_bridge.cpp": [
            "dlszika_own_neural_frame", "fg_own_neural_failed",
            "pne_nr_runtime_fg_synthesize",
            "pne_nr_runtime_fg_calibrate_cost"],
        "platform/ps4/goldhen/plugin/main.c": [
            "pne_fg_opt_ins_resolve", "fg_opt_ins source=config",
            "may_present_generated"],
        "platform/ps4/gcn8/host/frame_generator_executor.cpp": [
            "a2r10_synthesize_blocks"],
    }
    failures=[]
    for rel,tokens in checks.items():
        try: text=(root/rel).read_text()
        except OSError:
            failures.append(f"missing {rel}"); continue
        for token in tokens:
            if token not in text: failures.append(f"{rel} missing {token}")
    if failures:
        for f in failures: print(f"FG_GATE FAIL {f}",file=sys.stderr)
        print("FG_GATE app_generation=refused",file=sys.stderr)
        return 1
    print("FG_GATE ok synthesis+own_neural+substitute wired; device proof pending")
    return 0
if __name__=="__main__":
    raise SystemExit(main(sys.argv[1] if len(sys.argv)>1 else None))
