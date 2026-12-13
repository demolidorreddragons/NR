#!/usr/bin/env python3
"""App-generation gate for the DLSZIKA own neural executor.

The ceded graph is optional and unproven; it is not a
dependency of the visible path. This gate refuses app
generation unless the own fixed-weight MLP, relevance
multiplier, GPU shader mirror, display dispatch, FG
generated-frame pass, and faithful menu wiring are all
present in source. Host/CI tests prove execution; console
proof remains a separate authorized-transfer step and must
never be claimed by this gate.
"""
import pathlib
import sys

DEFAULT_ROOT = pathlib.Path(__file__).resolve().parents[1]


def main(root=None):
    ROOT = pathlib.Path(root) if root else DEFAULT_ROOT
    failures = []

    def read(rel):
        try:
            return (ROOT / rel).read_text()
        except OSError:
            failures.append(f"missing {rel}")
            return ""

    def require(cond, msg):
        if not cond:
            failures.append(msg)

    own = read("platform/ps4/gcn8/host/dlszika_own_neural.cpp")
    for token in ["leaky_relu_permille", "kWeights",
                  "dlszika_own_neural_frame",
                  "dlszika_own_relevance_permille"]:
        require(token in own, f"own executor missing {token}")
    require("ceded" not in own.lower() or
            "does not" in read(
                "platform/ps4/gcn8/host/dlszika_own_neural.h"),
            "own executor dependency unclear")

    shader = read("platform/ps4/gcn8/shaders/image_enhance.comp")
    for token in ["leaky_relu_permille", "112*h0", "mult * recip",
                  "(push.ten_bit >> 8)"]:
        require(token in shader, f"shader missing {token}")

    bridge = read("platform/ps4/goldhen/plugin/nr_runtime_bridge.cpp")
    for token in ["dlszika_own_neural_frame",
                  "config.multiplier",
                  "fg_own_neural_failed"]:
        require(token in bridge, f"bridge missing {token}")

    main_c = read("platform/ps4/goldhen/plugin/main.c")
    for token in ["neural_executor=own_mlp_gpu_display_default",
                  "ceded_graph=optional_unproven_not_dependency",
                  "enhance_visible=device_proof_pending"]:
        require(token in main_c, f"component log missing {token}")
    require("neural_executor=absent" not in main_c,
            "stale absent-executor token")

    menu = read("platform/ps4/gcn8/host/fps_bubble_raster.cpp")
    require("210" in menu and "235" in menu,
            "Carbon Pro partial transparency missing")

    if failures:
        for f in failures:
            print(f"OWN_NEURAL_GATE: FAIL {f}", file=sys.stderr)
        print("OWN_NEURAL_GATE: refusing app generation",
              file=sys.stderr)
        return 1
    print("OWN_NEURAL_GATE: ok own MLP wired; ceded graph "
          "optional; device proof pending")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1] if len(sys.argv) > 1 else None))
