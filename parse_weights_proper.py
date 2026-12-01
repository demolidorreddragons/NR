#!/usr/bin/env python3
"""
Proper parser for DLSS 5 weights file format.
"""

import struct
import json
import re

weights_path = r"C:\Users\Deniz\Desktop\teste\RenoDX\DLSS5-weights-only\WEIGHTS_HT_1033.bin"

with open(weights_path, "rb") as f:
    data = f.read()

print(f"File size: {len(data)} bytes ({len(data)/1024/1024:.2f} MB)")

# Header: 8 bytes file size
file_size = struct.unpack("<Q", data[0:8])[0]
print(f"File size from header: {file_size}")

# Parse tensor entries sequentially
offset = 16  # After header
tensors = []

while offset < len(data):
    # Find next "block" pattern
    block_pos = data.find(b"block", offset)
    if block_pos == -1 or block_pos >= len(data) - 20:
        break

    # Read null-terminated base name
    name_end = data.find(b'\x00', block_pos)
    if name_end == -1:
        break

    base_name = data[block_pos:name_end].decode('ascii')

    # After null terminator: tensor metadata (24 bytes minimum)
    meta_start = name_end + 1
    if meta_start + 24 > len(data):
        break

    # Parse metadata:
    # uint64: data_size (or offset)
    # uint64: data_size2 (padded size?)
    # uint32: constant (always 1?)
    # uint32: dtype_and_flags?
    size1 = struct.unpack("<Q", data[meta_start:meta_start+8])[0]
    size2 = struct.unpack("<Q", data[meta_start+8:meta_start+16])[0]
    const1 = struct.unpack("<I", data[meta_start+16:meta_start+20])[0]
    dtype_flags = struct.unpack("<I", data[meta_start+20:meta_start+24])[0]

    data_start = meta_start + 24

    # The base_name might be just "block0.layer0" and the full name includes layer suffix
    # But from the audit, tensor names are like "block0.layer0", "block1.layer0", etc.
    # Let's use base_name as the tensor name

    tensors.append({
        "name": base_name,
        "name_offset": block_pos,
        "meta_offset": meta_start,
        "data_offset": data_start,
        "size1": size1,
        "size2": size2,
        "const1": const1,
        "dtype_flags": dtype_flags,
    })

    # Next tensor starts after this tensor's data
    # The data size appears to be size1
    next_offset = data_start + size1

    # But we should also verify by finding next "block"
    next_block = data.find(b"block", meta_start + 1)
    if next_block != -1:
        # Use the earlier of calculated next_offset and next block
        offset = min(next_offset, next_block)
    else:
        offset = next_offset

    # Align to reasonable boundary
    offset = (offset + 7) & ~7  # 8-byte align

print(f"Parsed {len(tensors)} tensors")

# Verify against audit: 153 tensors, 71 blocks
blocks = {}
for t in tensors:
    m = re.match(r'block(\d+)\.layer(\d+)', t['name'])
    if m:
        block_num = int(m.group(1))
        layer_num = int(m.group(2))
        if block_num not in blocks:
            blocks[block_num] = []
        blocks[block_num].append(t)

print(f"\nBlocks found: {len(blocks)}")
for b in sorted(blocks.keys()):
    layers = sorted(set(int(re.match(r'block\d+\.layer(\d+)', t['name']).group(1)) for t in blocks[b]))
    print(f"  Block {b:3d}: {len(blocks[b])} tensors, layers={layers}")

# Print tensor details with sizes
print("\n--- Tensor details ---")
total_data = 0
for i, t in enumerate(tensors):
    actual_size = t['size1']
    total_data += actual_size
    if i < 10 or i >= len(tensors) - 5:
        print(f"  {t['name']:20s} size={actual_size:12d} bytes ({actual_size/1024/1024:.2f} MB)  dtype_flags=0x{t['dtype_flags']:08X}")

print(f"\nTotal tensor data: {total_data} bytes ({total_data/1024/1024:.2f} MB)")
print(f"File size: {len(data)} bytes")
print(f"Overhead: {len(data) - total_data} bytes ({(len(data) - total_data)/1024/1024:.2f} MB)")

# Now let's look at dtype_flags to understand data types
print("\n--- dtype_flags analysis ---")
dtype_counts = {}
for t in tensors:
    dtype_counts[t['dtype_flags']] = dtype_counts.get(t['dtype_flags'], 0) + 1

for dtype, count in sorted(dtype_counts.items()):
    print(f"  0x{dtype:08X}: {count} tensors")

# The audit says: FP16 weights, some FP32, some INT8
# Let's check the first few tensor data to infer dtype
print("\n--- First tensor data sample ---")
t0 = tensors[0]
sample = data[t0['data_offset']:t0['data_offset']+64]
print(f"  {t0['name']} data (first 64 bytes):")
for i in range(0, 64, 16):
    chunk = sample[i:i+16]
    hex_str = ' '.join(f'{b:02X}' for b in chunk)
    # Interpret as FP16
    if len(chunk) == 16:
        fp16_vals = struct.unpack('<8e', chunk)
        fp16_str = ', '.join(f'{v:.4f}' for v in fp16_vals)
        print(f"    {hex_str}  -> FP16: [{fp16_str}]")

# Save parsed manifest
manifest = {
    "version": "310.8.3",
    "file_size": file_size,
    "num_tensors": len(tensors),
    "num_blocks": len(blocks),
    "tensors": []
}

for t in tensors:
    manifest["tensors"].append({
        "name": t['name'],
        "size": t['size1'],
        "dtype_flags": t['dtype_flags'],
        "data_offset": t['data_offset'],
    })

with open("parsed_manifest.json", "w") as f:
    json.dump(manifest, f, indent=2)

print("\nSaved parsed_manifest.json")