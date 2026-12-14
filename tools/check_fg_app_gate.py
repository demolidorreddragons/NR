#!/usr/bin/env python3
"""FG app gate: implementation completeness, not device proof.

Refuses app generation if menu opt-ins, synthesis, own-neural
generated-frame pass, substitute presentation, or calibration
wiring regress. Console presentation proof is separate and
must not be claimed here.

Checks are code patterns (call sites and assignments), not
bare tokens, and comments are stripped before matching: a
comment mentioning a function used to satisfy this gate
after the actual wiring was deleted.
"""
import re
import sys
from pathlib import Path


def strip_comments(text):
    """Remove // and /* */ comments, preserving string/char
    literals (log lines and blocker names are checked)."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c in "\"'":
            quote = c
            out.append(c)
            i += 1
            while i < n:
                out.append(text[i])
                if text[i] == "\\" and i + 1 < n:
                    out.append(text[i + 1])
                    i += 2
                    continue
                if text[i] == quote:
                    i += 1
                    break
                i += 1
        elif c == "/" and i + 1 < n and text[i + 1] == "/":
            while i < n and text[i] != "\n":
                i += 1
        elif c == "/" and i + 1 < n and text[i + 1] == "*":
            i += 2
            while i + 1 < n and text[i:i + 2] != "*/":
                if text[i] == "\n":
                    out.append("\n")
                i += 1
            i += 2
        else:
            out.append(c)
            i += 1
    return "".join(out)


# rel path -> regex patterns that must all match real code.
CHECKS = {
    "platform/ps4/goldhen/plugin/nr_runtime_bridge.cpp": [
        r"PneNrFgSynthesisResult\s+pne_nr_runtime_fg_synthesize\s*\(",
        r"PneNrFgCalibrationResult\s+pne_nr_runtime_fg_calibrate_cost\s*\(",
        # Own-neural pass on the generated frame, and its
        # failure clearing synthesized/may_present (checked
        # in order below as well).
        r"dlszika_own_neural_frame\s*\(",
        r"outcome\.synthesized\s*=\s*false",
        r"outcome\.may_present_generated\s*=\s*false",
        r"detile_blocker\s*=\s*\"fg_own_neural_failed\"",
        # Calibration never presents.
        r"out\.may_present_generated\s*=\s*0",
    ],
    "platform/ps4/goldhen/plugin/main.c": [
        # Menu opt-ins recomputed every refresh (Off disarms).
        r"fg_refresh_opt_ins\s*\(",
        r"pne_fg_opt_ins_resolve\s*\(",
        r"fg_opt_ins source=config",
        # Calibration + synthesis actually called.
        r"pne_nr_runtime_fg_calibrate_cost\s*\(",
        r"pne_nr_runtime_fg_synthesize\s*\(",
        # Synthesized content arms only behind the executor
        # verdict (order checked below); raw copy is the
        # labelled stage-1 proof, never generated.
        r"fg\.synthesized\s*&&\s*fg\.may_present_generated",
        r"content_synthesized\s*=\s*1",
        r"pne_fg_substitute_may_present_generated\s*\(",
    ],
    "platform/ps4/gcn8/host/frame_generator_executor.cpp": [
        r"a2r10_synthesize_blocks\s*\(",
        r"outcome\.may_present_generated\s*=\s*"
        r"verdict\.may_present_generated",
    ],
    "platform/ps4/gcn8/host/frame_generator_presentation.cpp": [
        # Copy weights never count as generated; substitute
        # with zero blockers is the only authorization.
        r"previous_weight_permille\s*!=\s*500u",
        r"current_weight_permille\s*!=\s*500u",
        r"may_present_generated\s*=\s*substitute\s*&&\s*blockers\s*==\s*0",
    ],
    "platform/ps4/goldhen/plugin/fg_synthesis_gate.h": [
        r"pne_fg_opt_ins_resolve\s*\(",
        r"pne_fg_decision_blocker\s*\(",
        r"pne_fg_calibration_blocker\s*\(",
        r"pne_fg_synthesis_gate_blocker\s*\(",
    ],
    "platform/ps4/goldhen/plugin/fg_substitute_flip.h": [
        # may_present_generated only on a closed DONE proof
        # over synthesized content.
        r"pne_fg_substitute_may_present_generated\s*\(",
        r"content_synthesized\s*&&\s*pne_fg_substitute_proven\s*\(",
    ],
    "platform/ps4/goldhen/plugin/own_flip_probe.h": [
        # Midpoint pending==0 is never relaxed.
        r"num_flip_pending\s*!=\s*0",
    ],
    "platform/ps4/goldhen/plugin/own_flip_exec.h": [
        # Midpoint own-flip never authorizes generated
        # presentation (raw copy included).
        r"pne_own_flip_may_present_generated\s*\(",
        r"num_gpu_pending\s*!=\s*0",
    ],
}


def _ordered(text, first, second, window):
    """second matches within `window` chars after first."""
    m = re.search(first, text)
    if not m:
        return False
    return re.search(second, text[m.end():m.end() + window]) is not None


def main(root=None):
    root = Path(root or Path(__file__).resolve().parent.parent)
    failures = []
    texts = {}
    for rel, patterns in CHECKS.items():
        try:
            text = strip_comments((root / rel).read_text())
        except OSError:
            failures.append(f"missing {rel}")
            continue
        texts[rel] = text
        for pattern in patterns:
            if not re.search(pattern, text):
                failures.append(f"{rel} missing /{pattern}/")
    # Order: content is labelled synthesized only after the
    # synthesized + may_present verdict, not before it.
    main_c = texts.get("platform/ps4/goldhen/plugin/main.c", "")
    if main_c and not _ordered(
            main_c,
            r"fg\.synthesized\s*&&\s*fg\.may_present_generated",
            r"content_synthesized\s*=\s*1", 2000):
        failures.append(
            "main.c content_synthesized=1 not behind "
            "fg.synthesized && fg.may_present_generated")
    # Order: own-neural failure clears the generated claim.
    bridge = texts.get(
        "platform/ps4/goldhen/plugin/nr_runtime_bridge.cpp", "")
    if bridge and not _ordered(
            bridge, r"dlszika_own_neural_frame\s*\(",
            r"fg_own_neural_failed", 3000):
        failures.append(
            "nr_runtime_bridge.cpp fg_own_neural_failed not "
            "behind dlszika_own_neural_frame call")
    if failures:
        for f in failures:
            print(f"FG_GATE FAIL {f}", file=sys.stderr)
        print("FG_GATE app_generation=refused", file=sys.stderr)
        return 1
    print("FG_GATE ok synthesis+own_neural+substitute wired; "
          "device proof pending")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1] if len(sys.argv) > 1 else None))
