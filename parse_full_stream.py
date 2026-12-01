#!/usr/bin/env python3
"""
Parse the entire weights file as a sequential stream of tensor entries.
Each entry: null-terminated name, 32-byte metadata, tensor data.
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
num_tensors_header = struct.unpack("<Q", data[8:16])[0]
print(f"Header: file_size={file_size}, num_tensors={num_tensors_header}")

# Parse sequentially from offset 16
offset = 16
tensors = []
max_tensors = 200  # Safety limit

for tensor_idx in range(max_tensors):
    if offset >= len(data) - 50:
        break

    # Find null-terminated name
    null_pos = data.find(b'\x00', offset)
    if null_pos == -1:
        print(f"  No null terminator found at offset {offset}")
        break

    name_bytes = data[offset:null_pos]
    try:
        name = name_bytes.decode('ascii')
    except:
        name = name_bytes.decode('ascii', errors='replace')

    # Validate name format
    if not name.startswith("block"):
        # Skip non-tensor data
        offset = null_pos + 1
        continue

    # Parse metadata (32 bytes after null)
    meta_start = null_pos + 1
    if meta_start + 32 > len(data):
        print(f"  Metadata exceeds file at offset {meta_start}")
        break

    size1 = struct.unpack("<Q", data[meta_start:meta_start+8])[0]
    size2 = struct.unpack("<Q", data[meta_start+8:meta_start+16])[0]
    size3 = struct.unpack("<Q", data[meta_start+16:meta_start+24])[0]
    const1 = struct.unpack("<I", data[meta_start+24:meta_start+28])[0]
    dtype_flags = struct.unpack("<I", data[meta_start+28:meta_start+32])[0]

    # Validate metadata
    if not (size1 == size2 and size1 > 0 and size1 < 50_000_000 and const1 == 1):
        # Not a valid tensor entry, skip
        offset = null_pos + 1
        continue

    data_start = meta_start + 32
    data_end = data_start + size1

    if data_end > len(data):
        print(f"  Tensor data exceeds file: {data_end} > {len(data)}")
        break

    # Parse block/layer/suffix from name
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
        "size": size1,
        "size3": size3,
        "dtype_flags": dtype_flags,
        "data_offset": data_start,
        "data_end": data_end,
        "name_offset": offset,
    })

    # Move to next tensor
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

print(f"\nBlocks found: {len(blocks)} (0-{max(blocks.keys()) if blocks else -1})")
for b in sorted(blocks.keys()):
    layers = blocks[b]
    layer_nums = sorted(set(t['layer'] for t in layers))
    total_size = sum(t['size'] for t in layers)
    print(f"  Block {b:3d}: {len(layers):2d} tensors, layers={layer_nums}, total={total_size/1024/1024:.2f} MB")

# Print all tensors with details
print("\n=== All Tensors ===")
for t in tensors:
    print(f"  {t['name']:35s} block={t['block']:3d} layer={t['layer']:2d} suffix='{t['suffix']}' size={t['size']:10d} ({t['size']/1024/1024:.2f} MB) dtype=0x{t['dtype_flags']:04X}")

# dtype_flags analysis
print("\n--- dtype_flags analysis ---")
dtype_counts = {}
for t in tensors:
    dtype_counts[t['dtype_flags']] = dtype_counts.get(t['dtype_flags'], 0) + 1

for dtype, count in sorted(dtype_counts.items()):
    print(f"  0x{dtype:04X}: {count} tensors")

# Total data size
total_data = sum(t['size'] for t in tensors)
print(f"\nTotal tensor data: {total_data} bytes ({total_data/1024/1024:.2f} MB)")
print(f"File size: {len(data)} bytes ({len(data)/1024/1024:.2f} MB)")
print(f"Coverage: {total_data/len(data)*100:.1f}%")

# Save manifest
manifest = {
    "version": "310.8.3",
    "file_size": file_size,
    "num_tensors": len(tensors),
    "num_blocks": len(blocks),
    "tensors": []
}

# Infer dtype from flags
dtype_map = {
    0x1F: "fp16",
    0x02: "fp16",
    0x17: "fp16",
    0x58: "fp16",
    0x78: "fp16",
    0x28: "fp16",  # for '(' suffix
}

for t in tensors:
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

with open("weights_manifest_full.json", "w") as f:
    json.dump(manifest, f, indent=2)

print("\nSaved weights_manifest_full.json")

# Also create a summary by block for the neural inference system
block_summary = {}
for b in sorted(blocks.keys()):
    layers = blocks[b]
    block_summary[b] = {
        "num_layers": len(layers),
        "layers": {}
    }
    for t in layers:
        block_summary[b]["layers"][t['layer']] = {
            "name": t['name'],
            "size": t['size'],
            "dtype": dtype_map.get(t['dtype_flags'], f"unknown_0x{t['dtype_flags']:X}"),
            "dtype_flags": t['dtype_flags'],
            "data_offset": t['data_offset'],
            "suffix": t['suffix'],
        }

with open("block_summary.json", "w") as f:
    json.dump(block_summary, f, indent=2)

print("Saved block_summary.json")