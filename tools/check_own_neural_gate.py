#!/usr/bin/env python3
"""App-generation gate for the DLSZIKA own neural executor.

The ceded graph is optional and unproven; it is not a
dependency of the visible path. This gate refuses app
generation unless the own fixed-weight MLP, relevance
multiplier, GPU shader mirror, display dispatch, FG
generated-frame pass, and faithful menu wiring are all
present in source, AND the embedded image_enhance blob is
not the stale pre-MLP one. Source tokens alone once let app
generation pass while shader_binaries.cpp still embedded
the old enhance-only shader (1052 B .sb / 904 B GCN), which
ignores the multiplier bits and has no MLP at all; the
runtime self-test would only catch that on console. Host/CI
tests prove execution; console proof remains a separate
authorized-transfer step and must never be claimed here.
"""
import json
import pathlib
import re
import sys

DEFAULT_ROOT = pathlib.Path(__file__).resolve().parents[1]

# Identity of the stale pre-MLP embedded image_enhance blob.
# Refresh path: green build-shaders artifact ->
# tools/embed_shader_binaries.py (regenerates
# shader_binaries.cpp + manifest together). Any refreshed
# blob has a different identity and passes this check; the
# manifest<->cpp cross-check below stops a manifest-only
# edit from faking a refresh.
STALE_IMAGE_ENHANCE_SHA256 = (
    "eee9d6cc6f7c4a5bd985f0061c28d24e9d67279662920897750f09a9504d98c8")
STALE_IMAGE_ENHANCE_GCN_SHA256 = (
    "9ee21988ee4286228e441944bbce75692d37dcd536aa8acef990ee253c32f8a6")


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
                  "dlszika_own_relevance_permille",
                  "depth_shift"]:
        require(token in own, f"own executor missing {token}")
    require("ceded" not in own.lower() or
            "does not" in read(
                "platform/ps4/gcn8/host/dlszika_own_neural.h"),
            "own executor dependency unclear")

    shader = read("platform/ps4/gcn8/shaders/image_enhance.comp")
    for token in ["leaky_relu_permille", "112*h0", "mult * recip",
                  "(push.ten_bit >> 8)", "depth_shift"]:
        require(token in shader, f"shader missing {token}")

    # Host simulator is the third mirror of the same integer
    # math; without the depth normalization its A8 path
    # diverges from CPU/shader while ten-bit tests stay green.
    simulator = read(
        "platform/ps4/gcn8/host/gpu_enhance_simulator.cpp")
    require("depth_shift" in simulator,
            "simulator missing depth_shift normalization "
            "(A8 mirror diverges from CPU/shader)")

    # The shader trusts host qualification of multiplier
    # 1..10 / params 0..100; that builder check is part of
    # the contract, not an implementation detail.
    dispatch = read(
        "platform/ps4/gcn8/host/gnm_enhance_dispatch.cpp")
    require("params.multiplier < 1 || params.multiplier > 10"
            in dispatch,
            "dispatch builder multiplier range check missing")

    # Embedded blob must not be the stale pre-MLP shader, and
    # manifest and generated cpp must agree on its identity.
    manifest_text = read(
        "platform/ps4/gcn8/ps4/shader_binaries.cpp.manifest.json")
    entry = {}
    try:
        entry = json.loads(manifest_text).get("image_enhance", {})
    except ValueError:
        failures.append("shader manifest is not valid JSON")
    require(bool(entry), "manifest missing image_enhance entry")
    if entry:
        require(
            entry.get("sha256") != STALE_IMAGE_ENHANCE_SHA256
            and entry.get("gcn_sha256")
            != STALE_IMAGE_ENHANCE_GCN_SHA256,
            "embedded image_enhance blob is the stale pre-MLP "
            "shader (1052 B .sb / 904 B GCN, no MLP, multiplier "
            "bits ignored); refresh from a green build-shaders "
            "artifact via tools/embed_shader_binaries.py "
            "before generating an app")
        binaries = read(
            "platform/ps4/gcn8/ps4/shader_binaries.cpp")
        comment = re.search(
            r"// image_enhance\.sb sha256=([0-9a-f]{64}) "
            r"gcn_sha256=([0-9a-f]{64})", binaries)
        require(comment is not None,
                "shader_binaries.cpp missing image_enhance "
                "hash comment")
        if comment:
            require(comment.group(1) == entry.get("sha256")
                    and comment.group(2)
                    == entry.get("gcn_sha256"),
                    "shader_binaries.cpp image_enhance hashes "
                    "disagree with manifest (partial refresh?)")
        size = re.search(
            r"const ShaderBinary kShaderImageEnhance = \{\s*"
            r'"image_enhance",\s*kBlob_image_enhance,\s*'
            r"(\d+),", binaries)
        require(size is not None
                and int(size.group(1)) == entry.get("sb_bytes"),
                "shader_binaries.cpp image_enhance size "
                "disagrees with manifest sb_bytes")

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

    # Deniz 2026-12-13: default is Minimal White, smooth
    # translucent panel alpha 175. The old Carbon Pro
    # 210/235 check passed on non-default themes alone.
    menu = read("platform/ps4/gcn8/host/fps_bubble_raster.cpp")
    require("{238, 242, 247, 175}" in menu,
            "Minimal White alpha-175 panel missing")
    config = read(
        "platform/ps4/gcn8/host/render_config_menu.cpp")
    require("config.menu_theme = MenuTheme::minimal_white;"
            in config,
            "Minimal White is not the default menu theme")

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
