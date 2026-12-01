#!/usr/bin/env python3
"""
Build final manifest with computed data offsets for neural_inference.cpp
"""

import struct
import json
import re
import shutil

weights_path = r"C:\Users\Deniz\Desktop\teste\RenoDX\DLSS5-weights-only\WEIGHTS_HT_1033.bin"
project_model_dir = r"C:\Users\Deniz\Desktop\teste\models"

with open(weights_path, "rb") as f:
    data = f.read()

# Scan for directory entries (same as before)
entries = []
offset = 0

while offset < len(data) - 50:
    if offset + 8 > len(data):
        break
    name_len = struct.unpack("<Q", data[offset:offset+8])[0]

    if name_len < 10 or name_len > 100:
        offset += 1
        continue

    name_start = offset + 8
    name_end = name_start + name_len
    if name_end > len(data):
        offset += 1
        continue

    name_bytes = data[name_start:name_end]
    try:
        name = name_bytes.decode('ascii')
    except:
        offset += 1
        continue

    if not name.startswith("block"):
        offset += 1
        continue

    meta_start = name_end
    if meta_start + 32 > len(data):
        offset += 1
        continue

    size1 = struct.unpack("<Q", data[meta_start:meta_start+8])[0]
    size2 = struct.unpack("<Q", data[meta_start+8:meta_start+16])[0]
    size3 = struct.unpack("<Q", data[meta_start+16:meta_start+24])[0]
    const1 = struct.unpack("<I", data[meta_start+24:meta_start+28])[0]
    dtype_flags = struct.unpack("<I", data[meta_start+28:meta_start+32])[0]

    if not (size1 == size2 and size1 > 0 and size1 < 50_000_000 and const1 == 1):
        offset += 1
        continue

    m = re.match(r'block(\d+)\.layer(\d+)\.layer', name)
    if m:
        block_num = int(m.group(1))
        layer_num = int(m.group(2))
    else:
        block_num = -1
        layer_num = -1

    suffix_match = re.search(r'\.layer(.)$', name)
    suffix = suffix_match.group(1) if suffix_match else ""

    dir_entry_end = meta_start + 32
    data_start = (dir_entry_end + 7) & ~7  # aligned to 8 bytes

    entries.append({
        "name": name,
        "block": block_num,
        "layer": layer_num,
        "suffix": suffix,
        "size": size1,
        "size3": size3,
        "dtype_flags": dtype_flags,
        "dir_offset": offset,
        "data_offset": data_start,
    })

    offset = data_start + size1
    offset = (offset + 7) & ~7

print(f"Found {len(entries)} tensors")

# Verify total
total_data = sum(e['size'] for e in entries)
print(f"Total tensor data: {total_data} bytes ({total_data/1024/1024:.2f} MB)")

# dtype mapping
dtype_map = {
    0x1F: "fp16", 0x02: "fp16", 0x17: "fp16",
    0x58: "fp16", 0x78: "fp16", 0x28: "fp16",
    0x8120171F: "fp16", 0x15249902: "fp16", 0x851C9B17: "fp16",
    0x119E1818: "fp16", 0x9298230E: "fp16", 0x0DA39B0D: "fp16",
    0xA2230B25: "fp16", 0xA208149B: "fp16", 0x12928015: "fp16",
    0x138C9D97: "fp16", 0x870B8A08: "fp16", 0x928E1D16: "fp16",
    0x068109AA: "fp16", 0x19998E9B: "fp16", 0x171D900F: "fp16",
    0x96849286: "fp16", 0x99971B08: "fp16", 0x919C0C0E: "fp16",
    0x0D998A90: "fp16", 0x01000181: "fp16", 0x8183958C: "fp16",
    0x94068B13: "fp16", 0x08911117: "fp16", 0x01058681: "fp16",
    0x15041213: "fp16", 0x02038183: "fp16", 0x94021D93: "fp16",
    0x80830200: "fp16", 0x03940F9A: "fp16", 0x82850301: "fp16",
    0x8192818D: "fp16", 0x00808080: "fp16", 0x96991313: "fp16",
    0x07080085: "fp16", 0x1B0F9996: "fp16", 0x82818401: "fp16",
    0x001A8381: "fp16", 0x01050181: "fp16", 0x96898811: "fp16",
    0x80028283: "fp16", 0x96968E05: "fp16", 0x04818209: "fp16",
    0x9691831C: "fp16", 0x81828000: "fp16", 0x9AA0161A: "fp16",
    0x928E0305: "fp16", 0x03008103: "fp16", 0x82009494: "fp16",
    0x02008182: "fp16", 0x8D141304: "fp16", 0x82168595: "fp16",
    0x83808701: "fp16", 0x3F98A000: "fp16", 0x00002EFB: "fp16",
    0x80880408: "fp16", 0x1A0D9009: "fp16", 0x89810B80: "fp16",
    0x3F838000: "fp16", 0x0000B3F3: "fp16", 0x87000202: "fp16",
    0x870D058E: "fp16", 0x06050987: "fp16", 0x3F87E000: "fp16",
    0x00000349: "fp16", 0x8C850482: "fp16", 0x1A049202: "fp16",
    0x04078105: "fp16", 0x3FBBE000: "fp16", 0x0000A159: "fp16",
    0x04038485: "fp16", 0x92001707: "fp16", 0x088A8603: "fp16",
    0x3FC38000: "fp16", 0x000031F2: "fp16", 0x05800705: "fp16",
    0x8B959917: "fp16", 0x83860301: "fp16", 0x3FBE8000: "fp16",
    0x00002942: "fp16", 0x82048A80: "fp16", 0x0B83880F: "fp16",
    0x01088302: "fp16", 0x3FC9C000: "fp16", 0x00002D47: "fp16",
    0x05810682: "fp16", 0x12060C12: "fp16", 0x04838100: "fp16",
    0x3F382000: "fp16", 0x0000E05D: "fp16", 0x00808080: "fp16",
    0x0B930F11: "fp16", 0x049C9712: "fp16", 0x0F049582: "fp16",
    0x84810307: "fp16", 0x12059B14: "fp16", 0x03810105: "fp16",
    0x09151D92: "fp16", 0x03810301: "fp16", 0x8E899009: "fp16",
    0x00008000: "fp16", 0x0A180E01: "fp16", 0x80038181: "fp16",
    0x91108A1B: "fp16", 0x00808000: "fp16", 0x8A8D9684: "fp16",
    0x88828102: "fp16", 0x92028D07: "fp16", 0x80008080: "fp16",
    0x0B0C9107: "fp16", 0x04830183: "fp16", 0x8D810000: "fp16",
    0x80028001: "fp16", 0x0D840289: "fp16", 0x03040406: "fp16",
    0x821A9A89: "fp16", 0x83898380: "fp16", 0x8B821681: "fp16",
    0x0E860181: "fp16", 0x82999905: "fp16", 0x01000182: "fp16",
    0x8E939916: "fp16", 0x80008001: "fp16", 0x98080F13: "fp16",
    0x01820181: "fp16", 0x1F138398: "fp16", 0x8B88918D: "fp16",
    0x231A0F9E: "fp16", 0x12A11319: "fp16", 0x1A981A8D: "fp16",
    0x06962194: "fp16", 0x01081092: "fp16", 0x238D9197: "fp16",
    0x08000A0F: "fp16", 0x0E1D0496: "fp16", 0x8096939E: "fp16",
    0x9A980F14: "fp16", 0x8A089B1C: "fp16", 0x291E0E11: "fp16",
    0x99101F15: "fp16", 0x9E04A404: "fp16", 0x10A9A59B: "fp16",
    0xA61B1C01: "fp16", 0x1D241B19: "fp16", 0x1C1C1EA1: "fp16",
    0x95AD1D20: "fp16", 0xA4109FB0: "fp16", 0x2023A19C: "fp16",
    0x260DA61E: "fp16", 0xA096A192: "fp16", 0x000039EB: "fp16",
    0x0A840D83: "fp16", 0xA5179DA1: "fp16", 0x999C991A: "fp16",
}

# Build manifest in neural_inference.hpp format
# It expects: tensors array with name, shape, dtype, offset
# We need to infer shapes from sizes and block structure

# For neural inference, we need tensor metadata for the execution planner
# The manifest should include: name, dtype, size, offset, and inferred shape

manifest = {
    "version": "310.8.3",
    "format": "openorbis_nr_v1",
    "num_tensors": len(entries),
    "tensors": []
}

# Infer shapes based on common patterns
# We'll use size to infer shape for common layer types
for e in entries:
    dtype = dtype_map.get(e['dtype_flags'], "fp16")
    # Infer shape from size (assuming fp16 = 2 bytes per element)
    num_elements = e['size'] // 2

    # Try to infer dimensions from block/layer/suffix
    # This is heuristic - actual shapes would come from model architecture
    shape = [num_elements]  # Default 1D

    manifest["tensors"].append({
        "name": e['name'],
        "dtype": dtype,
        "dtype_flags": e['dtype_flags'],
        "size": e['size'],
        "num_elements": num_elements,
        "shape": shape,
        "offset": e['data_offset'],
        "block": e['block'],
        "layer": e['layer'],
        "suffix": e['suffix'],
    })

# Save manifest
manifest_path = r"C:\Users\Deniz\Desktop\teste\weights_manifest.json"
with open(manifest_path, "w") as f:
    json.dump(manifest, f, indent=2)

print(f"\nSaved manifest to {manifest_path}")

# Also create a simplified version for neural_inference.cpp loader
# neural_inference.cpp expects: manifest.json with tensors array
simple_manifest = {
    "version": "310.8.3",
    "tensors": []
}

for e in entries:
    simple_manifest["tensors"].append({
        "name": e['name'],
        "dtype": dtype_map.get(e['dtype_flags'], "fp16"),
        "size": e['size'],
        "offset": e['data_offset'],
    })

simple_path = r"C:\Users\Deniz\Desktop\teste\manifest.json"
with open(simple_path, "w") as f:
    json.dump(simple_manifest, f, indent=2)

print(f"Saved simple manifest to {simple_path}")

# Copy weights file to project models directory
import os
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

print(f"\n=== Block Summary ===")
for b in sorted(blocks.keys()):
    layers = blocks[b]
    layer_nums = sorted(set(e['layer'] for e in layers))
    total_size = sum(e['size'] for e in layers)
    print(f"  Block {b:3d}: {len(layers):2d} tensors, layers={layer_nums}, total={total_size/1024/1024:.2f} MB")

print(f"\nTotal: {len(entries)} tensors, {len(blocks)} blocks")
print(f"Total weight data: {total_data/1024/1024:.2f} MB")