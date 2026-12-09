#!/usr/bin/env python3
"""Fail-closed tests for tools/embed_shader_binaries.py.

Uses synthetic structurally-valid .sb blobs from
validate_psbc_sb.make_synthetic_sb; proves the generator embeds all
20 registered shaders with hashes/metadata and writes nothing when
any blob is missing, extra, or invalid. Does not prove hardware
execution.
"""
import hashlib
import json
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import embed_shader_binaries as embed  # noqa: E402
import validate_psbc_sb  # noqa: E402

failures = []


def check(ok, what):
    if not ok:
        failures.append(what)
        print(f"FAIL: {what}")


def write_blobs(directory, skip=None, corrupt=None, extra=False):
    for name, _ in embed.REGISTRY:
        if name == skip:
            continue
        data = validate_psbc_sb.make_synthetic_sb(
            code=bytes([len(name) & 0xFF]) * 64, num_slots=1)
        if name == corrupt:
            mutated = bytearray(data)
            mutated[len(mutated) // 2] ^= 0xFF  # inside GCN code -> CRC fail
            data = bytes(mutated)
        with open(os.path.join(directory, name + ".sb"), "wb") as f:
            f.write(data)
    if extra:
        with open(os.path.join(directory, "bogus.sb"), "wb") as f:
            f.write(validate_psbc_sb.make_synthetic_sb())


def expect_fail(sb_dir, output, what):
    if os.path.exists(output + ".manifest.json"):
        os.unlink(output + ".manifest.json")
    sentinel = "SENTINEL-DO-NOT-TOUCH\n"
    with open(output, "w") as f:
        f.write(sentinel)
    try:
        embed.embed(sb_dir, output)
        check(False, f"{what}: embed should have failed")
    except (ValueError, OSError):
        pass
    with open(output) as f:
        check(f.read() == sentinel, f"{what}: output untouched on failure")
    check(not os.path.exists(output + ".manifest.json"),
          f"{what}: no manifest on failure")


def main():
    check(len(embed.REGISTRY) == 20, "registry has 20 shaders")
    with tempfile.TemporaryDirectory() as tmp:
        sb_dir = os.path.join(tmp, "sb")
        os.mkdir(sb_dir)
        output = os.path.join(tmp, "shader_binaries.cpp")

        write_blobs(sb_dir, skip="block_vit_s2")
        expect_fail(sb_dir, output, "missing blob")

        write_blobs(sb_dir, corrupt="gemm_fp32")
        expect_fail(sb_dir, output, "corrupt blob")

        write_blobs(sb_dir, extra=True)
        expect_fail(sb_dir, output, "extra blob")
        os.unlink(os.path.join(sb_dir, "bogus.sb"))

        # All 20 valid: embeds, manifest hashes match the files.
        blobs = embed.embed(sb_dir, output)
        check(len(blobs) == 20, "embedded 20")
        with open(output) as f:
            cpp = f.read()
        with open(output + ".manifest.json") as f:
            manifest = json.load(f)
        check(sorted(manifest) == sorted(n for n, _ in embed.REGISTRY),
              "manifest covers registry")
        for name, symbol in embed.REGISTRY:
            with open(os.path.join(sb_dir, name + ".sb"), "rb") as f:
                digest = hashlib.sha256(f.read()).hexdigest()
            check(manifest[name]["sha256"] == digest,
                  f"manifest sha256 {name}")
            check(f"sha256={digest}" in cpp, f"cpp hash comment {name}")
            check(symbol in cpp, f"cpp symbol {symbol}")
        check("nullptr" not in cpp.split("kShaderBinaries")[0].split(
            "namespace {")[1], "no nullptr blobs embedded")

        # Generated C++ must compile against the real header.
        result = subprocess.run(
            ["g++", "-std=c++17", "-fsyntax-only",
             "-I", os.path.join(ROOT, "platform/ps4/gcn8/ps4"), output],
            capture_output=True, text=True)
        check(result.returncode == 0,
              f"generated cpp compiles: {result.stderr[:400]}")

    if failures:
        print(f"{len(failures)} failure(s)")
        return 1
    print("all tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
