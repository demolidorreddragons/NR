#!/usr/bin/env python3
"""
Proper parser for DLSS 5 weights file format.
Format:
- Header: uint64 file_size, uint64 num_tensors (19 top-level blocks)
- Each tensor entry:
  - uint64 magic (0x13... or 0x14...)
  - ASCII name: "block{N}.layer{M}.layer{X}" (no null terminator, variable length)
  - Metadata (24 bytes):
    - uint64 size1
    - uint64 size2 (== size1)
    - uint64 size3 (padded size?)
    - uint32 const1 (always 1)
    - uint32 dtype_flags
  - Tensor data: size1 bytes
"""

import struct
import json
import re

weights_path = r"C:\Users\Deniz\Desktop\teste\RenoDX\DLSS5-weights-only\WEIGHTS_HT_1033.bin"

with open(weights_path, "rb") as f:
    data = f.read()

print(f"File size: {len(data)} bytes ({len(data)/1024/1024:.2f} MB)")

# Parse header
file_size = struct.unpack("<Q", data[0:8])[0]
num_tensors = struct.unpack("<Q", data[8:16])[0]
print(f"File size from header: {file_size}")
print(f"Num tensors (top-level blocks): {num_tensors}")

offset = 16
tensors = []

# Known layer suffixes from the audit
# The name format is "block{N}.layer{M}.layer{suffix}"
# suffix can be: (empty), h, X, x, etc.

for tensor_idx in range(num_tensors):
    if offset >= len(data):
        break

    # Read magic (8 bytes)
    if offset + 8 > len(data):
        break
    magic = struct.unpack("<Q", data[offset:offset+8])[0]
    offset += 8

    # Read name: "block{N}.layer{M}.layer{suffix}"
    # Find the end of the name by looking for the metadata pattern
    # The metadata starts with two identical uint64 values
    name_start = offset
    name_end = None

    # Search forward for the metadata pattern
    # We know the name starts with "block"
    # The metadata is 24 bytes: size1, size2, size3, const1, dtype_flags
    # where size1 == size2
    max_search = min(offset + 200, len(data) - 24)
    for search_pos in range(offset, max_search):
        # Check if this position has two identical uint64 followed by uint32=1
        if search_pos + 24 <= len(data):
            size1 = struct.unpack("<Q", data[search_pos:search_pos+8])[0]
            size2 = struct.unpack("<Q", data[search_pos+8:search_pos+16])[0]
            const1 = struct.unpack("<I", data[search_pos+16:search_pos+20])[0]
            if size1 == size2 and size1 > 0 and size1 < 50_000_000 and const1 == 1:
                # Found metadata start
                name_end = search_pos
                break

    if name_end is None:
        print(f"ERROR: Could not find metadata for tensor {tensor_idx} at offset {offset}")
        break

    name = data[name_start:name_end].decode('ascii')

    # Parse metadata
    meta_offset = name_end
    size1 = struct.unpack("<Q", data[meta_offset:meta_offset+8])[0]
    size2 = struct.unpack("<Q", data[meta_offset+8:meta_offset+16])[0]
    size3 = struct.unpack("<Q", data[meta_offset+16:meta_offset+24])[0]
    const1 = struct.unpack("<I", data[meta_offset+24:meta_offset+28])[0]
    dtype_flags = struct.unpack("<I", data[meta_offset+28:meta_offset+32])[0]

    data_start = meta_offset + 32
    data_end = data_start + size1

    if data_end > len(data):
        print(f"ERROR: Tensor data exceeds file bounds: {data_end} > {len(data)}")
        break

    # Extract block and layer numbers
    m = re.match(r'block(\d+)\.layer(\d+)\.layer(.*)', name)
    if m:
        block_num = int(m.group(1))
        layer_num = int(m.group(2))
        suffix = m.group(3)
    else:
        block_num = -1
        layer_num = -1
        suffix = ""

    tensors.append({
        "index": tensor_idx,
        "name": name,
        "block": block_num,
        "layer": layer_num,
        "suffix": suffix,
        "magic": magic,
        "size": size1,
        "size3": size3,
        "dtype_flags": dtype_flags,
        "data_offset": data_start,
        "data_end": data_end,
    })

    offset = data_end
    # Align to 8 bytes
    offset = (offset + 7) & ~7

print(f"\nParsed {len(tensors)} tensors")

# Group by block
blocks = {}
for t in tensors:
    b = t['block']
    if b not in blocks:
        blocks[b] = []
    blocks[b].append(t)

print(f"\nBlocks found: {len(blocks)}")
for b in sorted(blocks.keys()):
    layers = blocks[b]
    layer_info = {}
    for t in layers:
        l = t['layer']
        if l not in layer_info:
            layer_info[l] = []
        layer_info[l].append(t)
    layer_nums = sorted(layer_info.keys())
    print(f"  Block {b:3d}: {len(layers)} tensors, layers={layer_nums}")
    for l in layer_nums:
        for t in layer_info[l]:
            print(f"    {t['name']:35s} size={t['size']:10d} ({t['size']/1024/1024:.2f} MB) dtype=0x{t['dtype_flags']:08X}")

# dtype_flags analysis
print("\n--- dtype_flags analysis ---")
dtype_counts = {}
for t in tensors:
    dtype_counts[t['dtype_flags']] = dtype_counts.get(t['dtype_flags'], 0) + 1

for dtype, count in sorted(dtype_counts.items()):
    print(f"  0x{dtype:08X}: {count} tensors")

# Sample tensor data to infer dtypes
print("\n--- Tensor data samples (first 32 bytes as FP16) ---")
for i, t in enumerate(tensors[:5]):
    sample = data[t['data_offset']:t['data_offset']+32]
    if len(sample) == 32:
        fp16_vals = struct.unpack('<16e', sample)
        fp16_str = ', '.join(f'{v:.4f}' for v in fp16_vals[:8])
        print(f"  {t['name']:35s} FP16: [{fp16_str}...]")

# Total data size
total_data = sum(t['size'] for t in tensors)
print(f"\nTotal tensor data: {total_data} bytes ({total_data/1024/1024:.2f} MB)")
print(f"File size: {len(data)} bytes")
print(f"Overhead: {len(data) - total_data} bytes ({(len(data) - total_data)/1024/1024:.2f} MB)")

# Save manifest
manifest = {
    "version": "310.8.3",
    "file_size": file_size,
    "num_tensors": len(tensors),
    "num_blocks": len(blocks),
    "tensors": []
}

for t in tensors:
    # Infer dtype from flags
    dtype_map = {
        0x1F: "fp16",
        0x02: "fp16",  # or fp32?
        0x17: "fp16",
        0x58: "fp16",
        0x78: "fp16",
    }
    dtype = dtype_map.get(t['dtype_flags'], f"unknown_0x{t['dtype_flags']:X}")

    manifest["tensors"].append({
        "name": t['name'],
        "block": t['block'],
        "layer": t['layer'],
        "suffix": t['suffix'],
        "size": t['size'],
        "dtype": dtype,
        "dtype_flags": t['dtype_flags'],
        "data_offset": t['data_offset'],
    })

with open("weights_manifest.json", "w") as f:
    json.dump(manifest, f, indent=2)

print("\nSaved weights_manifest.json")

# Also create the format expected by neural_inference.hpp
# It expects: tensors array with name, shape, dtype, offset
# We need to infer shapes from sizes and block/layer structure
# For now, save raw manifest