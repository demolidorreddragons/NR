#!/usr/bin/env python3
"""
Validate GCN8 source files for basic syntax and structure.
This is a lightweight check that doesn't require a full compiler.
"""

import os
import re
import sys
from pathlib import Path

def check_cpp_syntax(filepath):
    """Basic C++ syntax validation."""
    with open(filepath, 'r', encoding='utf-8') as f:
        content = f.read()

    errors = []

    # Check for balanced braces
    brace_count = 0
    for i, ch in enumerate(content):
        if ch == '{':
            brace_count += 1
        elif ch == '}':
            brace_count -= 1
            if brace_count < 0:
                errors.append(f"Unbalanced closing brace at position {i}")

    if brace_count != 0:
        errors.append(f"Unbalanced braces: {brace_count} unclosed")

    # Check for balanced parentheses
    paren_count = 0
    for i, ch in enumerate(content):
        if ch == '(':
            paren_count += 1
        elif ch == ')':
            paren_count -= 1
            if paren_count < 0:
                errors.append(f"Unbalanced closing paren at position {i}")

    if paren_count != 0:
        errors.append(f"Unbalanced parentheses: {paren_count} unclosed")

    # Check for balanced brackets
    bracket_count = 0
    for i, ch in enumerate(content):
        if ch == '[':
            bracket_count += 1
        elif ch == ']':
            bracket_count -= 1
            if bracket_count < 0:
                errors.append(f"Unbalanced closing bracket at position {i}")

    if bracket_count != 0:
        errors.append(f"Unbalanced brackets: {bracket_count} unclosed")

    # Check for obvious syntax issues
    lines = content.split('\n')
    for i, line in enumerate(lines, 1):
        stripped = line.strip()
        # Check for missing semicolons after statements (basic heuristic)
        if stripped and not stripped.startswith('//') and not stripped.startswith('#') and not stripped.startswith('/*'):
            if stripped.endswith('{') or stripped.endswith('}') or stripped.startswith('if') or stripped.startswith('for') or stripped.startswith('while') or stripped.startswith('switch') or stripped.startswith('namespace') or stripped.startswith('class') or stripped.startswith('struct') or stripped.startswith('enum'):
                continue
            if ';' not in line and '=' in line and not line.strip().endswith('\\'):
                # Might be missing semicolon
                pass

    return errors


def check_glsl_syntax(filepath):
    """Basic GLSL syntax validation."""
    with open(filepath, 'r', encoding='utf-8') as f:
        content = f.read()

    errors = []

    # Check for balanced braces
    brace_count = 0
    for i, ch in enumerate(content):
        if ch == '{':
            brace_count += 1
        elif ch == '}':
            brace_count -= 1
            if brace_count < 0:
                errors.append(f"Unbalanced closing brace at position {i}")

    if brace_count != 0:
        errors.append(f"Unbalanced braces: {brace_count} unclosed")

    # Check for balanced parentheses
    paren_count = 0
    for i, ch in enumerate(content):
        if ch == '(':
            paren_count += 1
        elif ch == ')':
            paren_count -= 1
            if paren_count < 0:
                errors.append(f"Unbalanced closing paren at position {i}")

    if paren_count != 0:
        errors.append(f"Unbalanced parentheses: {paren_count} unclosed")

    # Check for balanced brackets
    bracket_count = 0
    for i, ch in enumerate(content):
        if ch == '[':
            bracket_count += 1
        elif ch == ']':
            bracket_count -= 1
            if bracket_count < 0:
                errors.append(f"Unbalanced closing bracket at position {i}")

    if bracket_count != 0:
        errors.append(f"Unbalanced brackets: {bracket_count} unclosed")

    # Check for #version directive
    if '#version' not in content:
        errors.append("Missing #version directive")

    # Check for main function
    if 'void main()' not in content and 'main()' not in content:
        errors.append("Missing main() function")

    return errors

def check_header_guards(filepath):
    """Check for proper header guards."""
    with open(filepath, 'r', encoding='utf-8') as f:
        content = f.read()

    errors = []

    filepath_str = str(filepath)
    if filepath_str.endswith('.h') or filepath_str.endswith('.hpp'):
        # Check for #pragma once or header guards
        if '#pragma once' not in content:
            # Check for traditional guards
            if not re.search(r'#ifndef\s+\w+', content) or not re.search(r'#define\s+\w+', content) or not re.search(r'#endif', content):
                errors.append("Missing header guard (#pragma once or #ifndef/#define/#endif)")

    return errors

def check_namespace_consistency(filepath):
    """Check namespace usage consistency."""
    with open(filepath, 'r', encoding='utf-8') as f:
        content = f.read()

    errors = []

    filepath_str = str(filepath)
    # Check for pne::gcn8 namespace
    if 'namespace pne::gcn8' not in content and 'namespace pne {' not in content:
        if filepath_str.endswith('.cpp') or filepath_str.endswith('.h'):
            if 'pne::gcn8' in content:
                errors.append("Uses pne::gcn8 but doesn't declare namespace")

    return errors

def validate_file(filepath):
    """Validate a single file."""
    all_errors = []
    filepath_str = str(filepath)

    if filepath_str.endswith('.comp') or filepath_str.endswith('.glsl') or filepath_str.endswith('.vert') or filepath_str.endswith('.frag'):
        all_errors.extend(check_glsl_syntax(filepath))
    else:
        all_errors.extend(check_cpp_syntax(filepath))
        all_errors.extend(check_header_guards(filepath))
        all_errors.extend(check_namespace_consistency(filepath))
    return all_errors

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

    all_files = gcn8_files + test_files + glsl_files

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

    # Also validate host-side resource table contract
    host_files = [
        "platform/ps4/gcn8/host/resource_table_contract.h",
        "platform/ps4/gcn8/host/resource_table_contract.cpp",
        "tests/test_gcn8_resource_table.cpp",
    ]

    for rel_path in host_files:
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