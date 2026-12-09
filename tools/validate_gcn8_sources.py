#!/usr/bin/env python3
"""
Validate GCN8 source files for basic syntax and structure.
This is a lightweight check that doesn't require a full compiler.
"""

import re
import sys
from pathlib import Path

# (opening, closing, label) delimiter pairs checked for balance.
_DELIMITERS = (("{", "}", "brace", "braces"),
               ("(", ")", "paren", "parentheses"),
               ("[", "]", "bracket", "brackets"))
_GLSL_SUFFIXES = (".comp", ".glsl", ".vert", ".frag")


def _read(filepath):
    with open(filepath, "r", encoding="utf-8") as f:
        return f.read()


def _delimiter_errors(content):
    errors = []
    for opening, closing, label, plural in _DELIMITERS:
        count = 0
        for i, ch in enumerate(content):
            if ch == opening:
                count += 1
            elif ch == closing:
                count -= 1
                if count < 0:
                    errors.append(
                        f"Unbalanced closing {label} at position {i}")
        if count != 0:
            errors.append(f"Unbalanced {plural}: {count} unclosed")
    return errors


def _cpp_errors(content):
    return _delimiter_errors(content)


def _glsl_errors(content):
    errors = _delimiter_errors(content)
    if "#version" not in content:
        errors.append("Missing #version directive")
    if "void main()" not in content and "main()" not in content:
        errors.append("Missing main() function")
    return errors


def _header_guard_errors(filepath, content):
    if str(filepath).endswith((".h", ".hpp")):
        if "#pragma once" not in content:
            if (not re.search(r"#ifndef\s+\w+", content)
                    or not re.search(r"#define\s+\w+", content)
                    or not re.search(r"#endif", content)):
                return ["Missing header guard "
                        "(#pragma once or #ifndef/#define/#endif)"]
    return []


def _namespace_errors(filepath, content):
    if "namespace pne::gcn8" not in content and "namespace pne {" not in content:
        if str(filepath).endswith((".cpp", ".h")):
            if "pne::gcn8" in content:
                return ["Uses pne::gcn8 but doesn't declare namespace"]
    return []


def check_cpp_syntax(filepath):
    """Basic C++ syntax validation."""
    return _cpp_errors(_read(filepath))


def check_glsl_syntax(filepath):
    """Basic GLSL syntax validation."""
    return _glsl_errors(_read(filepath))


def check_header_guards(filepath):
    """Check for proper header guards."""
    return _header_guard_errors(filepath, _read(filepath))


def check_namespace_consistency(filepath):
    """Check namespace usage consistency."""
    return _namespace_errors(filepath, _read(filepath))


def validate_file(filepath):
    """Validate a single file (read once, all checks on the text)."""
    content = _read(filepath)
    if str(filepath).endswith(_GLSL_SUFFIXES):
        return _glsl_errors(content)
    return (_cpp_errors(content)
            + _header_guard_errors(filepath, content)
            + _namespace_errors(filepath, content))


def main():
    base = Path(__file__).parent.parent

    # GCN8 PS4-side source files
    gcn8_files = [
        "platform/ps4/gcn8/ps4/compute_pipeline.h",
        "platform/ps4/gcn8/ps4/compute_pipeline.cpp",
        "platform/ps4/gcn8/ps4/shader_binaries.h",
        "platform/ps4/gcn8/ps4/shader_binaries.cpp",
        "platform/ps4/gcn8/ps4/neural_inference.h",
        "platform/ps4/gcn8/ps4/neural_inference.cpp",
        "platform/ps4/gcn8/ps4/block_graph.h",
        "platform/ps4/gcn8/ps4/block_graph.cpp",
        "platform/ps4/gcn8/ps4/weight_loader.h",
        "platform/ps4/gcn8/ps4/weight_loader.cpp",
        "platform/ps4/gcn8/ps4/cpu_reference.h",
        "platform/ps4/gcn8/ps4/cpu_reference.cpp",
        "platform/ps4/gcn8/ps4/vulkan_backend.h",
        "platform/ps4/gcn8/ps4/vulkan_backend.cpp",
    ]

    # GLSL shader files
    glsl_files = [
        "platform/ps4/gcn8/shaders/dlss_nr_common.glsl",
        "platform/ps4/gcn8/shaders/block_final_s1.comp",
        "platform/ps4/gcn8/shaders/block_final_s2.comp",
        "platform/ps4/gcn8/shaders/block_fused_s1.comp",
        "platform/ps4/gcn8/shaders/block_fused_s2.comp",
        "platform/ps4/gcn8/shaders/block_fused_s3.comp",
        "platform/ps4/gcn8/shaders/block_input_s1.comp",
        "platform/ps4/gcn8/shaders/block_input_s2.comp",
        "platform/ps4/gcn8/shaders/block_split_512_s1.comp",
        "platform/ps4/gcn8/shaders/block_split_512_s2.comp",
        "platform/ps4/gcn8/shaders/block_split_512_s3.comp",
        "platform/ps4/gcn8/shaders/block_upsample.comp",
        "platform/ps4/gcn8/shaders/block_vit_s1.comp",
        "platform/ps4/gcn8/shaders/block_vit_s2.comp",
        "platform/ps4/gcn8/shaders/block_vit_s3.comp",
        "platform/ps4/gcn8/shaders/e4m3_decode.comp",
        "platform/ps4/gcn8/shaders/e4m3_encode.comp",
        "platform/ps4/gcn8/shaders/gemm_fp16_accum.comp",
        "platform/ps4/gcn8/shaders/gemm_fp32.comp",
        "platform/ps4/gcn8/shaders/gemm_fp32_wave64_tiled.comp",
        "platform/ps4/gcn8/shaders/image_enhance.comp",
    ]

    # Host-side test files
    test_files = [
        "tests/test_gcn8_compute_pipeline.cpp",
        "tests/test_gcn8_neural_inference.cpp",
        "tests/test_gcn8_shader_binaries.cpp",
        "tests/test_gcn8_block_graph.cpp",
        "tests/test_gcn8_descriptors.cpp",
        "tests/test_gcn8_weight_loader.cpp",
        "tests/test_cpu_reference.cpp",
        "tests/test_vulkan_backend.cpp",
    ]

    # Also validate host-side resource table contract
    host_files = [
        "platform/ps4/gcn8/host/resource_table_contract.h",
        "platform/ps4/gcn8/host/resource_table_contract.cpp",
        "tests/test_gcn8_resource_table.cpp",
    ]

    all_files = gcn8_files + test_files + glsl_files + host_files

    total_errors = 0
    for rel_path in all_files:
        filepath = base / rel_path
        if not filepath.exists():
            print(f"MISSING: {rel_path}")
            total_errors += 1
            continue

        errors = validate_file(filepath)
        if errors:
            print(f"ERRORS in {rel_path}:")
            for err in errors:
                print(f"  - {err}")
            total_errors += len(errors)
        else:
            print(f"OK: {rel_path}")

    print(f"\nTotal errors: {total_errors}")
    return 0 if total_errors == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
