#!/usr/bin/env python3
"""
Parse weights file as sequential tensor stream.
Format: name (block{N}.layer{M}.layer{X}), 32-byte metadata, data.
No null terminators - name has fixed pattern.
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
max_tensors = 200

for tensor_idx in range(max_tensors):
    if offset >= len(data) - 50:
        break

    # Parse name: "block{N}.layer{M}.layer{X}"
    # Find "block" at current offset
    if offset + 5 > len(data) or data[offset:offset+5] != b"block":
        print(f"  Expected 'block' at offset {offset}, got {data[offset:offset+20]}")
        # Try to find next "block"
        next_block = data.find(b"block", offset)
        if next_block == -1 or next_block > offset + 1000:
            break
        offset = next_block
        continue

    # Parse block number
    pos = offset + 5
    block_digits = []
    while pos < len(data) and 48 <= data[pos] <= 57:  # '0'-'9'
        block_digits.append(chr(data[pos]))
        pos += 1
    if not block_digits:
        break
    block_num = int(''.join(block_digits))

    # Expect ".layer"
    if pos + 6 > len(data) or data[pos:pos+6] != b".layer":
        print(f"  Expected '.layer' after block num at offset {pos}")
        break
    pos += 6

    # Parse layer number
    layer_digits = []
    while pos < len(data) and 48 <= data[pos] <= 57:  # '0'-'9'
        layer_digits.append(chr(data[pos]))
        pos += 1
    if not layer_digits:
        break
    layer_num = int(''.join(layer_digits))

    # Expect ".layer"
    if pos + 6 > len(data) or data[pos:pos+6] != b".layer":
        print(f"  Expected '.layer' after layer num at offset {pos}")
        break
    pos += 6

    # Suffix byte (1 byte)
    if pos >= len(data):
        break
    suffix_byte = data[pos]
    pos += 1

    # Suffix as char if printable, else hex
    suffix = chr(suffix_byte) if 32 <= suffix_byte < 127 else f"\\x{suffix_byte:02X}"

    name = f"block{block_num}.layer{layer_num}.layer{suffix}"

    # Metadata at pos (32 bytes)
    if pos + 32 > len(data):
        break

    size1 = struct.unpack("<Q", data[pos:pos+8])[0]
    size2 = struct.unpack("<Q", data[pos+8:pos+16])[0]
    size3 = struct.unpack("<Q", data[pos+16:pos+24])[0]
    const1 = struct.unpack("<I", data[pos+24:pos+28])[0]
    dtype_flags = struct.unpack("<I", data[pos+28:pos+32])[0]

    # Validate
    if not (size1 == size2 and size1 > 0 and size1 < 50_000_000 and const1 == 1):
        print(f"  Invalid metadata at tensor {tensor_idx}: size1={size1}, size2={size2}, const1={const1}")
        # Try to recover by searching for next "block"
        next_block = data.find(b"block", offset + 1)
        if next_block == -1:
            break
        offset = next_block
        continue

    data_start = pos + 32
    data_end = data_start + size1

    if data_end > len(data):
        print(f"  Tensor data exceeds file: {data_end} > {len(data)}")
        break

    tensors.append({
        "index": tensor_idx,
        "name": name,
        "block": block_num,
        "layer": layer_num,
        "suffix": suffix,
        "suffix_byte": suffix_byte,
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

print(f"\nBlocks found: {len(blocks)}")
for b in sorted(blocks.keys()):
    layers = blocks[b]
    layer_nums = sorted(set(t['layer'] for t in layers))
    total_size = sum(t['size'] for t in layers)
    print(f"  Block {b:3d}: {len(layers):2d} tensors, layers={layer_nums}, total={total_size/1024/1024:.2f} MB")

# Print all tensors
print("\n=== All Tensors ===")
for t in tensors:
    print(f"  {t['name']:35s} block={t['block']:3d} layer={t['layer']:2d} size={t['size']:10d} ({t['size']/1024/1024:.2f} MB) dtype=0x{t['dtype_flags']:04X}")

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

# Verify against audit: 153 tensors, 71 blocks (0-70), blocks 31-38 have 4 layers each
print(f"\n=== Audit Verification ===")
print(f"Expected: 153 tensors, 71 blocks (0-70)")
print(f"Found: {len(tensors)} tensors, {len(blocks)} blocks (0-{max(blocks.keys()) if blocks else -1})")

# Check blocks 31-38 for 4 layers
for b in range(31, 39):
    if b in blocks:
        layer_count = len(blocks[b])
        print(f"  Block {b}: {layer_count} layers (expected 4 for ViT blocks)")
    else:
        print(f"  Block {b}: MISSING")

# Save manifest
dtype_map = {
    0x1F: "fp16",
    0x02: "fp16",
    0x17: "fp16",
    0x58: "fp16",
    0x78: "fp16",
    0x28: "fp16",
}

manifest = {
    "version": "310.8.3",
    "file_size": file_size,
    "num_tensors": len(tensors),
    "num_blocks": len(blocks),
    "tensors": []
}

for t in tensors:
    dtype = dtype_map.get(t['dtype_flags'], f"unknown_0x{t['dtype_flags']:X}")
    manifest["tensors"].append({
        "name": t['name'],
        "block": t['block'],
        "layer": t['layer'],
        "suffix": t['suffix'],
        "suffix_byte": t['suffix_byte'],
        "size": t['size'],
        "dtype": dtype,
        "dtype_flags": t['dtype_flags'],
        "data_offset": t['data_offset'],
    })

with open("weights_manifest.json", "w") as f:
    json.dump(manifest, f, indent=2)

print("\nSaved weights_manifest.json")

# Block summary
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