#!/usr/bin/env python3
"""
Scan the entire file for directory entries.
Each entry: name_len (8), name (name_len), metadata (32).
"""

import struct
import re

weights_path = r"C:\Users\Deniz\Desktop\teste\RenoDX\DLSS5-weights-only\WEIGHTS_HT_1033.bin"

with open(weights_path, "rb") as f:
    data = f.read()

print(f"File size: {len(data)} bytes")

# Scan for valid directory entries
entries = []
offset = 0

while offset < len(data) - 50:
    # Read potential name_len
    if offset + 8 > len(data):
        break
    name_len = struct.unpack("<Q", data[offset:offset+8])[0]

    # Validate name_len
    if name_len < 10 or name_len > 100:
        offset += 1
        continue

    # Check name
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

    # Must start with "block"
    if not name.startswith("block"):
        offset += 1
        continue

    # Check metadata
    meta_start = name_end
    if meta_start + 32 > len(data):
        offset += 1
        continue

    size1 = struct.unpack("<Q", data[meta_start:meta_start+8])[0]
    size2 = struct.unpack("<Q", data[meta_start+8:meta_start+16])[0]
    size3 = struct.unpack("<Q", data[meta_start+16:meta_start+24])[0]
    const1 = struct.unpack("<I", data[meta_start+24:meta_start+28])[0]
    dtype_flags = struct.unpack("<I", data[meta_start+28:meta_start+32])[0]

    # Validate metadata
    if not (size1 == size2 and size1 > 0 and size1 < 50_000_000 and const1 == 1):
        offset += 1
        continue

    # Valid entry found
    m = re.match(r'block(\d+)\.layer(\d+)\.layer', name)
    if m:
        block_num = int(m.group(1))
        layer_num = int(m.group(2))
    else:
        block_num = -1
        layer_num = -1

    suffix_match = re.search(r'\.layer(.)$', name)
    suffix = suffix_match.group(1) if suffix_match else ""

    entries.append({
        "offset": offset,
        "name_len": name_len,
        "name": name,
        "block": block_num,
        "layer": layer_num,
        "suffix": suffix,
        "size": size1,
        "size3": size3,
        "dtype_flags": dtype_flags,
        "meta_offset": meta_start,
    })

    # Move past this entry
    offset = meta_start + 32
    # Align
    offset = (offset + 7) & ~7

print(f"Found {len(entries)} directory entries")

# Group by block
blocks = {}
for e in entries:
    b = e['block']
    if b not in blocks:
        blocks[b] = []
    blocks[b].append(e)

print(f"\nBlocks found: {len(blocks)}")
for b in sorted(blocks.keys()):
    layers = blocks[b]
    layer_nums = sorted(set(e['layer'] for e in layers))
    total_size = sum(e['size'] for e in layers)
    print(f"  Block {b:3d}: {len(layers):2d} tensors, layers={layer_nums}, total={total_size/1024/1024:.2f} MB")

# Print all entries
print("\n=== All Directory Entries ===")
for e in entries:
    print(f"  0x{e['offset']:08X}: {e['name']:35s} block={e['block']:3d} layer={e['layer']:2d} size={e['size']:10d} ({e['size']/1024/1024:.2f} MB) dtype=0x{e['dtype_flags']:08X}")

# Check gaps between entries
print("\n=== Gaps between entries ===")
for i in range(len(entries)-1):
    gap = entries[i+1]['offset'] - (entries[i]['offset'] + 8 + entries[i]['name_len'] + 32)
    if gap > 100:
        print(f"  Entry {i} -> {i+1}: gap = {gap} bytes")

# Total data size
total_data = sum(e['size'] for e in entries)
print(f"\nTotal tensor data: {total_data} bytes ({total_data/1024/1024:.2f} MB)")

# Verify audit
print(f"\n=== Audit Verification ===")
print(f"Expected: 153 tensors, 71 blocks (0-70)")
print(f"Found: {len(entries)} tensors, {len(blocks)} blocks (0-{max(blocks.keys()) if blocks else -1})")

for b in range(31, 39):
    if b in blocks:
        layer_count = len(blocks[b])
        print(f"  Block {b}: {layer_count} layers (expected 4 for ViT blocks)")
    else:
        print(f"  Block {b}: MISSING")

# Save
import json
dtype_map = {
    0x1F: "fp16", 0x02: "fp16", 0x17: "fp16",
    0x58: "fp16", 0x78: "fp16", 0x28: "fp16",
    0x8120171F: "fp16", 0x8100001F: "fp16",
}

manifest = {
    "version": "310.8.3",
    "file_size": len(data),
    "num_tensors": len(entries),
    "num_blocks": len(blocks),
    "tensors": []
}

for e in entries:
    dtype = dtype_map.get(e['dtype_flags'], f"unknown_0x{e['dtype_flags']:X}")
    manifest["tensors"].append({
        "name": e['name'],
        "block": e['block'],
        "layer": e['layer'],
        "suffix": e['suffix'],
        "size": e['size'],
        "dtype": dtype,
        "dtype_flags": e['dtype_flags'],
        "dir_offset": e['offset'],
    })

with open("weights_manifest.json", "w") as f:
    json.dump(manifest, f, indent=2)

print("\nSaved weights_manifest.json")

block_summary = {}
for b in sorted(blocks.keys()):
    layers = blocks[b]
    block_summary[b] = {
        "num_layers": len(layers),
        "layers": {}
    }
    for e in layers:
        block_summary[b]["layers"][e['layer']] = {
            "name": e['name'],
            "size": e['size'],
            "dtype": dtype_map.get(e['dtype_flags'], f"unknown_0x{e['dtype_flags']:X}"),
            "dtype_flags": e['dtype_flags'],
            "dir_offset": e['offset'],
            "suffix": e['suffix'],
        }

with open("block_summary.json", "w") as f:
    json.dump(block_summary, f, indent=2)

print("Saved block_summary.json")