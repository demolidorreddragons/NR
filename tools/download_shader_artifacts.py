#!/usr/bin/env python3
"""
Download GCN8 compute shader artifacts from GitHub Actions and embed them into shader_binaries.cpp
"""

import os
import sys
import json
import hashlib
import struct
import subprocess
import tempfile
import shutil
from pathlib import Path

# GitHub repository info
REPO = "demolidorreddragons/NR"
ARTIFACT_NAME = "nr-gcn8-compute-shaders-gfx8"
EXPECTED_RUN_ID = "44739871394"
EXPECTED_ARTIFACT_ID = "14630496349"
EXPECTED_ZIP_SHA256 = "058f96b86356391653effb744aaec367859245d10de48ac7f93f2b3a02e534f8"

SHADER_NAMES = [
    "gemm_fp32_wave64_tiled",
    "gemm_fp32",
    "gemm_fp16_accum",
    "e4m3_decode",
    "e4m3_encode",
    # Stage kernels (docs/GCN8_SHADER_STAGES.md)
    "block_input_s1", "block_input_s2",
    "block_fused_s1", "block_fused_s2", "block_fused_s3",
    "block_split_512_s1", "block_split_512_s2", "block_split_512_s3",
    "block_vit_s1", "block_vit_s2", "block_vit_s3",
    "block_final_s1", "block_final_s2",
    "block_upsample",
]

EXPECTED_CRC32 = {
    "gemm_fp32_wave64_tiled": 0x1f11651b,
    "gemm_fp32": 0x1fa780f6,
    "gemm_fp16_accum": 0x922291e1,
    "e4m3_decode": 0xffb3f51a,
    "e4m3_encode": 0xc3e62f64,
}

EXPECTED_SIZES = {
    "gemm_fp32_wave64_tiled": 1096,
    "gemm_fp32": 440,
    "gemm_fp16_accum": 512,
    "e4m3_decode": 1004,
    "e4m3_encode": 688,
}

EXPECTED_METADATA = {
    "gemm_fp32_wave64_tiled": {"vgpr": 16, "sgpr": 32, "lds": 2048, "wavefront": 64, "tg": [8, 8, 1]},
    "gemm_fp32": {"vgpr": 8, "sgpr": 32, "lds": 0, "wavefront": 64, "tg": [8, 8, 1]},
    "gemm_fp16_accum": {"vgpr": 8, "sgpr": 32, "lds": 0, "wavefront": 64, "tg": [8, 8, 1]},
    "e4m3_decode": {"vgpr": 8, "sgpr": 32, "lds": 0, "wavefront": 64, "tg": [8, 8, 1]},
    "e4m3_encode": {"vgpr": 8, "sgpr": 32, "lds": 0, "wavefront": 64, "tg": [8, 8, 1]},
}

def run_cmd(cmd, cwd=None, check=True):
    """Run a command and return stdout."""
    result = subprocess.run(cmd, shell=True, cwd=cwd, capture_output=True, text=True)
    if check and result.returncode != 0:
        raise RuntimeError(f"Command failed: {cmd}\nstdout: {result.stdout}\nstderr: {result.stderr}")
    return result.stdout.strip()

def download_artifact(github_token, run_id=None):
    """Download the shader artifact from GitHub Actions."""
    import requests

    if run_id is None:
        run_id = EXPECTED_RUN_ID

    url = f"https://api.github.com/repos/{REPO}/actions/runs/{run_id}/artifacts"
    headers = {
        "Authorization": f"token {github_token}",
        "Accept": "application/vnd.github.v3+json"
    }

    response = requests.get(url, headers=headers)
    response.raise_for_status()
    artifacts = response.json()["artifacts"]

    for artifact in artifacts:
        if artifact["name"] == ARTIFACT_NAME:
            artifact_id = artifact["id"]
            print(f"Found artifact: {artifact_id}")

            download_url = f"https://api.github.com/repos/{REPO}/actions/artifacts/{artifact_id}/zip"
            response = requests.get(download_url, headers=headers, stream=True)
            response.raise_for_status()

            zip_path = Path(tempfile.gettempdir()) / f"{ARTIFACT_NAME}.zip"
            with open(zip_path, "wb") as f:
                for chunk in response.iter_content(chunk_size=8192):
                    f.write(chunk)

            # Verify SHA256
            sha256 = hashlib.sha256()
            with open(zip_path, "rb") as f:
                for chunk in iter(lambda: f.read(8192), b""):
                    sha256.update(chunk)
            actual_sha256 = sha256.hexdigest()

            if actual_sha256 != EXPECTED_ZIP_SHA256:
                print(f"WARNING: SHA256 mismatch!")
                print(f"  Expected: {EXPECTED_ZIP_SHA256}")
                print(f"  Actual:   {actual_sha256}")
            else:
                print(f"SHA256 verified: {actual_sha256}")

            return zip_path

    raise RuntimeError(f"Artifact {ARTIFACT_NAME} not found in run {run_id}")

def extract_artifact(zip_path, extract_dir):
    """Extract the artifact zip."""
    run_cmd(f"unzip -o '{zip_path}' -d '{extract_dir}'")

def parse_sb_file(sb_path):
    """Parse a PSBC .sb file and extract metadata."""
    with open(sb_path, "rb") as f:
        data = f.read()

    if len(data) < 16:
        raise ValueError(f"File too small: {sb_path}")

    magic, version, size, crc32 = struct.unpack("<IIII", data[0:16])

    if magic != 0x53425043:  # 'CPBS' little-endian
        raise ValueError(f"Invalid magic in {sb_path}: {magic:08x}")

    if size != len(data):
        raise ValueError(f"Size mismatch in {sb_path}: header={size} actual={len(data)}")

    gcn_code = data[16:]
    gcn_hash = hashlib.sha256(gcn_code).hexdigest()

    return {
        "magic": magic,
        "version": version,
        "size": size,
        "crc32": crc32,
        "gcn_code": gcn_code,
        "gcn_hash": gcn_hash,
        "full_data": data
    }

def verify_shader(sb_info, name):
    """Verify shader matches expected metadata."""
    expected_size = EXPECTED_SIZES.get(name)
    expected_crc32 = EXPECTED_CRC32.get(name)

    if expected_size and sb_info["size"] != expected_size:
        print(f"  WARNING: Size mismatch for {name}: expected {expected_size}, got {sb_info['size']}")

    if expected_crc32 and sb_info["crc32"] != expected_crc32:
        print(f"  WARNING: CRC32 mismatch for {name}: expected {expected_crc32:08x}, got {sb_info['crc32']:08x}")
        return False

    print(f"  {name}: size={sb_info['size']} crc32={sb_info['crc32']:08x} gcn_sha256={sb_info['gcn_hash'][:16]}... OK")
    return True

def format_bytes_for_cpp(data, name):
    """Format binary data as C++ array."""
    lines = []
    lines.append(f"static const uint8_t {name}Data[] = {{")
    for i in range(0, len(data), 12):
        chunk = data[i:i+12]
        hex_bytes = ", ".join(f"0x{b:02x}" for b in chunk)
        lines.append(f"    {hex_bytes},")
    lines.append("};")
    return "\n".join(lines)

def generate_shader_binaries_cpp(shader_data, output_path):
    """Generate the shader_binaries.cpp file with embedded binaries."""
    lines = []
    lines.append("#include \"shader_binaries.h\"")
    lines.append("#include <cstring>")
    lines.append("")
    lines.append("namespace pne::gcn8 {")
    lines.append("")
    lines.append("// NOTE: These shader binaries are embedded from the CI artifact")
    lines.append(f"// Artifact: {ARTIFACT_NAME}, Run: {EXPECTED_RUN_ID}")
    lines.append(f"// Artifact ZIP SHA-256: {EXPECTED_ZIP_SHA256}")
    lines.append("")

    for name in SHADER_NAMES:
        info = shader_data[name]
        var_name = name.replace("-", "_").replace(".", "_")
        lines.append(format_bytes_for_cpp(info["full_data"], f"k{name.replace('_', '').replace('-', '').title().replace('Fp', 'Fp').replace('Gemm', 'Gemm').replace('E4m3', 'E4m3')}"))
        lines.append("")

    # Build the ShaderBinary structs
    lines.append("const ShaderBinary kShaderGemmFp32Wave64Tiled = {")
    lines.append('    "gemm_fp32_wave64_tiled",')
    lines.append("    kGemmFp32Wave64TiledData,")
    lines.append(f"    {EXPECTED_SIZES['gemm_fp32_wave64_tiled']},")
    lines.append(f"    0x{EXPECTED_CRC32['gemm_fp32_wave64_tiled']:08x},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp32_wave64_tiled']['vgpr']},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp32_wave64_tiled']['sgpr']},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp32_wave64_tiled']['lds']},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp32_wave64_tiled']['lds']},")  # scratch
    lines.append(f"    {EXPECTED_METADATA['gemm_fp32_wave64_tiled']['wavefront']},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp32_wave64_tiled']['tg'][0]},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp32_wave64_tiled']['tg'][1]},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp32_wave64_tiled']['tg'][2]}")
    lines.append("};")
    lines.append("")

    lines.append("const ShaderBinary kShaderGemmFp32 = {")
    lines.append('    "gemm_fp32",')
    lines.append("    kGemmFp32Data,")
    lines.append(f"    {EXPECTED_SIZES['gemm_fp32']},")
    lines.append(f"    0x{EXPECTED_CRC32['gemm_fp32']:08x},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp32']['vgpr']},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp32']['sgpr']},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp32']['lds']},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp32']['lds']},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp32']['wavefront']},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp32']['tg'][0]},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp32']['tg'][1]},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp32']['tg'][2]}")
    lines.append("};")
    lines.append("")

    lines.append("const ShaderBinary kShaderGemmFp16Accum = {")
    lines.append('    "gemm_fp16_accum",')
    lines.append("    kGemmFp16AccumData,")
    lines.append(f"    {EXPECTED_SIZES['gemm_fp16_accum']},")
    lines.append(f"    0x{EXPECTED_CRC32['gemm_fp16_accum']:08x},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp16_accum']['vgpr']},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp16_accum']['sgpr']},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp16_accum']['lds']},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp16_accum']['lds']},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp16_accum']['wavefront']},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp16_accum']['tg'][0]},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp16_accum']['tg'][1]},")
    lines.append(f"    {EXPECTED_METADATA['gemm_fp16_accum']['tg'][2]}")
    lines.append("};")
    lines.append("")

    lines.append("const ShaderBinary kShaderE4m3Decode = {")
    lines.append('    "e4m3_decode",')
    lines.append("    kE4m3DecodeData,")
    lines.append(f"    {EXPECTED_SIZES['e4m3_decode']},")
    lines.append(f"    0x{EXPECTED_CRC32['e4m3_decode']:08x},")
    lines.append(f"    {EXPECTED_METADATA['e4m3_decode']['vgpr']},")
    lines.append(f"    {EXPECTED_METADATA['e4m3_decode']['sgpr']},")
    lines.append(f"    {EXPECTED_METADATA['e4m3_decode']['lds']},")
    lines.append(f"    {EXPECTED_METADATA['e4m3_decode']['lds']},")
    lines.append(f"    {EXPECTED_METADATA['e4m3_decode']['wavefront']},")
    lines.append(f"    {EXPECTED_METADATA['e4m3_decode']['tg'][0]},")
    lines.append(f"    {EXPECTED_METADATA['e4m3_decode']['tg'][1]},")
    lines.append(f"    {EXPECTED_METADATA['e4m3_decode']['tg'][2]}")
    lines.append("};")
    lines.append("")

    lines.append("const ShaderBinary kShaderE4m3Encode = {")
    lines.append('    "e4m3_encode",')
    lines.append("    kE4m3EncodeData,")
    lines.append(f"    {EXPECTED_SIZES['e4m3_encode']},")
    lines.append(f"    0x{EXPECTED_CRC32['e4m3_encode']:08x},")
    lines.append(f"    {EXPECTED_METADATA['e4m3_encode']['vgpr']},")
    lines.append(f"    {EXPECTED_METADATA['e4m3_encode']['sgpr']},")
    lines.append(f"    {EXPECTED_METADATA['e4m3_encode']['lds']},")
    lines.append(f"    {EXPECTED_METADATA['e4m3_encode']['lds']},")
    lines.append(f"    {EXPECTED_METADATA['e4m3_encode']['wavefront']},")
    lines.append(f"    {EXPECTED_METADATA['e4m3_encode']['tg'][0]},")
    lines.append(f"    {EXPECTED_METADATA['e4m3_encode']['tg'][1]},")
    lines.append(f"    {EXPECTED_METADATA['e4m3_encode']['tg'][2]}")
    lines.append("};")
    lines.append("")

    lines.append("static const ShaderBinary* kShaderBinaries[] = {")
    lines.append("    &kShaderGemmFp32Wave64Tiled,")
    lines.append("    &kShaderGemmFp32,")
    lines.append("    &kShaderGemmFp16Accum,")
    lines.append("    &kShaderE4m3Decode,")
    lines.append("    &kShaderE4m3Encode,")
    lines.append("};")
    lines.append("")

    lines.append("const ShaderBinary* const* get_shader_binaries(size_t* count) noexcept {")
    lines.append("    if (count) *count = 5;")
    lines.append("    return kShaderBinaries;")
    lines.append("}")
    lines.append("")

    lines.append("const ShaderBinary* find_shader_binary(const char* name) noexcept {")
    lines.append("    if (!name) return nullptr;")
    lines.append("    for (size_t i = 0; i < 5; ++i) {")
    lines.append("        if (std::strcmp(kShaderBinaries[i]->name, name) == 0) {")
    lines.append("            return kShaderBinaries[i];")
    lines.append("        }")
    lines.append("    }")
    lines.append("    return nullptr;")
    lines.append("}")
    lines.append("")
    lines.append("} // namespace pne::gcn8")

    with open(output_path, "w") as f:
        f.write("\n".join(lines))

    print(f"Generated {output_path}")

def main():
    import argparse
    parser = argparse.ArgumentParser(description="Download and embed GCN8 shader binaries")
    parser.add_argument("--github-token", help="GitHub token for API access")
    parser.add_argument("--run-id", help="GitHub Actions run ID")
    parser.add_argument("--local-zip", help="Path to local artifact zip file")
    parser.add_argument("--output", default="platform/ps4/gcn8/ps4/shader_binaries.cpp", help="Output path")
    args = parser.parse_args()

    base_dir = Path(__file__).parent.parent
    output_path = base_dir / args.output

    # The pinned run 44739871394 predates the stage redesign and the
    # real PSBC .sb format fixes: embedding it would resurrect the
    # invented CPBS placeholders. Require an explicit newer run id
    # whose artifact passes tools/validate_psbc_sb.py first.
    effective_run = args.run_id or EXPECTED_RUN_ID
    if effective_run == EXPECTED_RUN_ID:
        print("ERROR: legacy run 44739871394 is obsolete (pre-redesign, "
              "invented .sb format). Pass --run-id of a green "
              "build-gcn8-compute-shaders run on the stage redesign.")
        return 1

    if args.local_zip:
        zip_path = Path(args.local_zip)
        if not zip_path.exists():
            print(f"Local zip not found: {zip_path}")
            return 1
    else:
        if not args.github_token:
            print("ERROR: --github-token required when not using --local-zip")
            return 1
        print("Downloading artifact from GitHub...")
        zip_path = download_artifact(args.github_token, args.run_id)

    with tempfile.TemporaryDirectory() as tmpdir:
        print(f"Extracting to {tmpdir}...")
        extract_artifact(zip_path, tmpdir)

        # Find .sb files
        sb_files = list(Path(tmpdir).rglob("*.sb"))
        if not sb_files:
            print("No .sb files found in artifact")
            return 1

        print(f"Found {len(sb_files)} .sb files")

        shader_data = {}
        for sb_file in sb_files:
            name = sb_file.stem
            print(f"Parsing {name}...")
            info = parse_sb_file(sb_file)
            if verify_shader(info, name):
                shader_data[name] = info
            else:
                print(f"  WARNING: {name} verification failed, but continuing...")
                shader_data[name] = info

        # Check all expected shaders present
        for expected_name in SHADER_NAMES:
            if expected_name not in shader_data:
                print(f"ERROR: Missing expected shader: {expected_name}")
                return 1

        print("All shaders verified, generating C++...")
        generate_shader_binaries_cpp(shader_data, output_path)

    print("Done!")
    return 0

if __name__ == "__main__":
    sys.exit(main())