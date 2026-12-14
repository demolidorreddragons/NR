#!/usr/bin/env python3
"""App-generation gate for the GPU shader visible path.

Deniz rule: nothing stuck in a gate passes without being
fixed before an app is generated. This gate fails PKG
generation if the shader path regresses to a structural
dead-end (descriptor/hook_submit bits no evidence can
clear), loses the self-test -> display staging/submit
wiring, or claims visibility without device proof. The
exact remaining blocker (display_submit_order_unproven,
opt-in only) must stay named in code and logs until a
device run proves ordering vs scanout.
"""
import pathlib
import sys

DEFAULT_ROOT = pathlib.Path(__file__).resolve().parents[1]




def main(root=None):
    ROOT = pathlib.Path(root) if root else DEFAULT_ROOT

    def read(rel):
        return (ROOT / rel).read_text()
    failures = []

    def require(cond, msg):
        if not cond:
            failures.append(msg)

    probe = read("platform/ps4/gcn8/host/gnm_gpu_probe.cpp")
    require("kPermanentBlockers" not in probe,
            "descriptor/hook_submit are structural again "
            "(kPermanentBlockers)")
    require("descriptor_qualified" in probe and
            "hook_submit_proven" in probe,
            "probe verdict is not evidence-fed")

    bridge = read("platform/ps4/goldhen/plugin/nr_runtime_bridge.cpp")
    for token in ["pne_nr_runtime_gpu_enhance_selftest_report",
                  "pne_nr_runtime_gpu_enhance_display_prepare",
                  "display_descriptor_unqualified",
                  "hook_submit_unproven"]:
        require(token in bridge, f"bridge missing {token}")

    main_c = read("platform/ps4/goldhen/plugin/main.c")
    for token in ["gpu_display_stage(",
                  "gpu_display_submit_after_flip(",
                  "pne_nr_runtime_gpu_enhance_selftest_report(",
                  "submitted_from_hook = 1",
                  "neural_executor=own_mlp_gpu_display_default",
                  "enhance_visible=device_proof_pending"]:
        require(token in main_c, f"plugin missing {token}")
    require("visible=0_selftest_own_surface_only" not in main_c,
            "stale self-test-only visible token")
    require("enhance_visible=1" not in main_c and
            "visible=1" not in main_c,
            "visibility claimed without device proof")

    gate = read("platform/ps4/goldhen/plugin/gpu_display_enhance.h")
    for token in ["gpu_display_disabled",
                  "gpu_display_already_enhanced_this_cycle",
                  "gpu_display_dispatch_in_flight"]:
        require(token in gate, f"display gate missing {token}")

    if failures:
        for f in failures:
            print(f"SHADER_VISIBLE_GATE: FAIL {f}", file=sys.stderr)
        print("SHADER_VISIBLE_GATE: refusing app generation; "
              "fix the shader gate first", file=sys.stderr)
        return 1
    print("SHADER_VISIBLE_GATE: ok own-neural display path "
          "wired default-on; device proof pending")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1] if len(sys.argv) > 1 else None))
