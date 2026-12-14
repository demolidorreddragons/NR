import json, re, shutil, sys, tempfile, unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.check_own_neural_gate import (
    main, STALE_IMAGE_ENHANCE_SHA256,
    STALE_IMAGE_ENHANCE_GCN_SHA256)

ROOT = Path(__file__).resolve().parents[2]
GATE_FILES = [
    "platform/ps4/gcn8/host/dlszika_own_neural.cpp",
    "platform/ps4/gcn8/host/dlszika_own_neural.h",
    "platform/ps4/gcn8/shaders/image_enhance.comp",
    "platform/ps4/gcn8/host/gpu_enhance_simulator.cpp",
    "platform/ps4/gcn8/host/gnm_enhance_dispatch.cpp",
    "platform/ps4/gcn8/ps4/shader_binaries.cpp",
    "platform/ps4/gcn8/ps4/shader_binaries.cpp.manifest.json",
    "platform/ps4/goldhen/plugin/nr_runtime_bridge.cpp",
    "platform/ps4/goldhen/plugin/main.c",
    "platform/ps4/gcn8/host/fps_bubble_raster.cpp",
    "platform/ps4/gcn8/host/render_config_menu.cpp",
]


def synthetic_tree(tmp, sha256, gcn_sha256, sb_bytes):
    for rel in GATE_FILES:
        dst = Path(tmp) / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy(ROOT / rel, dst)
    # Simulator depth_shift mirror is a separate front's
    # file; stub the token so this test isolates the blob
    # identity check.
    sim = Path(tmp) / GATE_FILES[3]
    sim.write_text(sim.read_text() + "\n// depth_shift\n")
    manifest_path = Path(tmp) / GATE_FILES[6]
    manifest = json.loads(manifest_path.read_text())
    manifest["image_enhance"].update(
        sha256=sha256, gcn_sha256=gcn_sha256,
        sb_bytes=sb_bytes)
    manifest_path.write_text(json.dumps(manifest))
    cpp_path = Path(tmp) / GATE_FILES[5]
    cpp = cpp_path.read_text()
    cpp = re.sub(
        r"// image_enhance\.sb sha256=[0-9a-f]{64} "
        r"gcn_sha256=[0-9a-f]{64}",
        f"// image_enhance.sb sha256={sha256} "
        f"gcn_sha256={gcn_sha256}", cpp)
    cpp = re.sub(
        r'(const ShaderBinary kShaderImageEnhance = \{\s*'
        r'"image_enhance",\s*kBlob_image_enhance,\s*)\d+,',
        rf"\g<1>{sb_bytes},", cpp)
    cpp_path.write_text(cpp)
    return tmp


class OwnNeuralGate(unittest.TestCase):
    def test_stale_pre_mlp_blob_refuses_app_generation(self):
        with tempfile.TemporaryDirectory() as tmp:
            synthetic_tree(tmp, STALE_IMAGE_ENHANCE_SHA256,
                           STALE_IMAGE_ENHANCE_GCN_SHA256, 1052)
            self.assertEqual(main(tmp), 1)

    def test_refreshed_blob_passes(self):
        with tempfile.TemporaryDirectory() as tmp:
            synthetic_tree(tmp, "a" * 64, "b" * 64, 1068)
            self.assertEqual(main(tmp), 0)

    def test_manifest_only_fake_refresh_refused(self):
        with tempfile.TemporaryDirectory() as tmp:
            synthetic_tree(tmp, "a" * 64, "b" * 64, 1068)
            # Revert only the cpp identity: manifest/cpp
            # disagreement must refuse.
            cpp_path = Path(tmp) / GATE_FILES[5]
            cpp_path.write_text(cpp_path.read_text().replace(
                "a" * 64, STALE_IMAGE_ENHANCE_SHA256))
            self.assertEqual(main(tmp), 1)

    def test_build_pkg_invokes_gate_without_ceded_dependency(self):
        text = (ROOT / "tools/build_pkg.sh").read_text()
        self.assertIn("check_own_neural_gate.py", text)
        self.assertNotIn("dlszika_dispatch_gate.py", text)


if __name__ == "__main__":
    unittest.main()
