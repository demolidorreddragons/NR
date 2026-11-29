#!/usr/bin/env python3
"""
Build final manifest with correct sequential parsing.
Format: [dir_entry][data(size-24)][dir_entry][data(size-24)]...
"""

import struct
import json
import re
import shutil
import os

weights_path = r"C:\Users\Deniz\Desktop\teste\RenoDX\DLSS5-weights-only\WEIGHTS_HT_1033.bin"
project_model_dir = r"C:\Users\Deniz\Desktop\teste\models"

with open(weights_path, "rb") as f:
    data = f.read()

print(f"File size: {len(data)} bytes ({len(data)/1024/1024:.2f} MB)")

# Parse header
file_size = struct.unpack("<Q", data[0:8])[0]
first_name_len = struct.unpack("<Q", data[8:16])[0]
print(f"Header: file_size={file_size}, first_name_len={first_name_len}")

# Parse sequentially: [dir_entry][data(size-24)]...
offset = 16
entries = []
first_tensor = True
max_tensors = 200

for tensor_idx in range(max_tensors):
    if offset >= len(data) - 50:
        break

    if first_tensor:
        name_len = first_name_len
        first_tensor = False
    else:
        # Read name length
        if offset + 8 > len(data):
            break
        name_len = struct.unpack("<Q", data[offset:offset+8])[0]
        offset += 8

    # Validate name length
    if name_len < 10 or name_len > 100:
        print(f"  Invalid name_len={name_len} at tensor {tensor_idx}, offset {offset - (0 if first_tensor else 8)}")
        break

    # Read name
    if offset + name_len > len(data):
        break
    name_bytes = data[offset:offset+name_len]
    offset += name_len

    try:
        name = name_bytes.decode('ascii')
    except:
        name = name_bytes.decode('ascii', errors='replace')

    if not name.startswith("block"):
        print(f"  Name doesn't start with 'block': {name[:30]}")
        break

    # Read metadata (32 bytes)
    if offset + 32 > len(data):
        break

    size1 = struct.unpack("<Q", data[offset:offset+8])[0]
    size2 = struct.unpack("<Q", data[offset+8:offset+16])[0]
    size3 = struct.unpack("<Q", data[offset+16:offset+24])[0]
    const1 = struct.unpack("<I", data[offset+24:offset+28])[0]
    dtype_flags = struct.unpack("<I", data[offset+28:offset+32])[0]
    offset += 32

    # Validate metadata
    if not (size1 == size2 and size1 > 0 and size1 < 50_000_000 and const1 == 1):
        print(f"  Invalid metadata at tensor {tensor_idx}: size1={size1}, size2={size2}, const1={const1}")
        break

    # Parse block/layer
    m = re.match(r'block(\d+)\.layer(\d+)\.layer', name)
    if m:
        block_num = int(m.group(1))
        layer_num = int(m.group(2))
    else:
        block_num = -1
        layer_num = -1

    suffix_match = re.search(r'\.layer(.)$', name)
    suffix = suffix_match.group(1) if suffix_match else ""

    # Data starts at current offset (no alignment - packed)
    data_start = offset
    # Data size in file is size1 - 24 (24 bytes padding not stored)
    data_size_in_file = size1 - 24
    data_end = data_start + data_size_in_file

    if data_end > len(data):
        print(f"  Data exceeds file: {data_end} > {len(data)}")
        break

    entries.append({
        "name": name,
        "block": block_num,
        "layer": layer_num,
        "suffix": suffix,
        "size": size1,  # Full tensor size
        "size_in_file": data_size_in_file,
        "size3": size3,
        "dtype_flags": dtype_flags,
        "dir_offset": offset - 32 - name_len - (0 if first_tensor else 8),
        "data_offset": data_start,
    })

    # Next directory entry starts immediately after data (packed, no alignment)
    offset = data_end

print(f"\nParsed {len(entries)} tensors sequentially")

# Verify total
total_data = sum(e['size'] for e in entries)
total_in_file = sum(e['size_in_file'] for e in entries)
print(f"Total tensor size (full): {total_data} bytes ({total_data/1024/1024:.2f} MB)")
print(f"Total in file (minus 24/tensor): {total_in_file} bytes ({total_in_file/1024/1024:.2f} MB)")
print(f"Directory entries size: ~{len(entries) * 59} bytes")
print(f"Expected file size: {16 + total_in_file + len(entries) * 59} bytes")
print(f"Actual file size: {len(data)} bytes")

# dtype mapping (all fp16 based on audit)
dtype_map = {}
for e in entries:
    dtype_map[e['dtype_flags']] = "fp16"

# Build manifest for neural_inference.cpp
manifest = {
    "version": "310.8.3",
    "format": "openorbis_nr_v1",
    "num_tensors": len(entries),
    "tensors": []
}

for e in entries:
    dtype = "fp16"  # All tensors are fp16 per audit
    num_elements = e['size'] // 2  # fp16 = 2 bytes

    manifest["tensors"].append({
        "name": e['name'],
        "dtype": dtype,
        "dtype_flags": e['dtype_flags'],
        "size": e['size'],
        "num_elements": num_elements,
        "shape": [num_elements],  # 1D default, will be reshaped by execution planner
        "offset": e['data_offset'],
        "block": e['block'],
        "layer": e['layer'],
        "suffix": e['suffix'],
    })

# Save full manifest
manifest_path = r"C:\Users\Deniz\Desktop\teste\weights_manifest.json"
with open(manifest_path, "w") as f:
    json.dump(manifest, f, indent=2)
print(f"\nSaved manifest to {manifest_path}")

# Simple manifest for loader
simple_manifest = {
    "version": "310.8.3",
    "tensors": []
}
for e in entries:
    simple_manifest["tensors"].append({
        "name": e['name'],
        "dtype": "fp16",
        "size": e['size'],
        "offset": e['data_offset'],
    })

simple_path = r"C:\Users\Deniz\Desktop\teste\manifest.json"
with open(simple_path, "w") as f:
    json.dump(simple_manifest, f, indent=2)
print(f"Saved simple manifest to {simple_path}")

# Copy weights file to project models directory
os.makedirs(project_model_dir, exist_ok=True)
dest_weights = os.path.join(project_model_dir, "WEIGHTS_HT_1033.bin")
shutil.copy2(weights_path, dest_weights)
print(f"Copied weights to {dest_weights}")

# Copy manifest to models directory
dest_manifest = os.path.join(project_model_dir, "manifest.json")
shutil.copy2(simple_path, dest_manifest)
print(f"Copied manifest to {dest_manifest}")

# Print summary by block
blocks = {}
for e in entries:
    b = e['block']
    if b not in blocks:
        blocks[b] = []
    blocks[b].append(e)

print(f"\n=== Block Summary ({len(blocks)} blocks) ===")
for b in sorted(blocks.keys()):
    layers = blocks[b]
    layer_nums = sorted(set(e['layer'] for e in layers))
    total_size = sum(e['size'] for e in layers)
    print(f"  Block {b:3d}: {len(layers):2d} tensors, layers={layer_nums}, total={total_size/1024/1024:.2f} MB")

print(f"\nTotal: {len(entries)} tensors, {len(blocks)} blocks (0-{max(blocks.keys())})")
print(f"Total weight data: {total_data/1024/1024:.2f} MB")

# Verify against audit
print(f"\n=== Audit Verification ===")
print(f"Expected: 153 tensors, 71 blocks (0-70)")
print(f"Found: {len(entries)} tensors, {len(blocks)} blocks (0-{max(blocks.keys())})")

# Check ViT blocks (31-38 should have 4 layers each per audit, but we see 5)
for b in range(31, 39):
    if b in blocks:
        layer_count = len(blocks[b])
        layers = sorted(set(e['layer'] for e in blocks[b]))
        print(f"  Block {b}: {layer_count} layers {layers} (audit expects 4)")
    else:
        print(f"  Block {b}: MISSING")