#!/usr/bin/env python3
"""
Parse the directory section of the weights file.
The file appears to have a directory at the start (~10MB) with all tensor metadata,
followed by a data section with all tensor data packed sequentially.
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
first_name_len = struct.unpack("<Q", data[8:16])[0]
print(f"Header: file_size={file_size}, first_name_len={first_name_len}")

# Parse directory entries sequentially from offset 16
offset = 16
tensors = []
max_tensors = 200
first_tensor = True
directory_end = 0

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
    if name_len == 0 or name_len > 100:
        print(f"  Invalid name_len={name_len} at tensor {tensor_idx}, offset {offset - (0 if first_tensor else 8)}")
        # End of directory
        directory_end = offset - (0 if first_tensor else 8)
        break

    # Read name
    if offset + name_len > len(data):
        directory_end = offset
        break
    name_bytes = data[offset:offset+name_len]
    offset += name_len

    try:
        name = name_bytes.decode('ascii')
    except:
        name = name_bytes.decode('ascii', errors='replace')

    # Read metadata (32 bytes)
    if offset + 32 > len(data):
        directory_end = offset
        break

    size1 = struct.unpack("<Q", data[offset:offset+8])[0]
    size2 = struct.unpack("<Q", data[offset+8:offset+16])[0]
    size3 = struct.unpack("<Q", data[offset+16:offset+24])[0]
    const1 = struct.unpack("<I", data[offset+24:offset+28])[0]
    dtype_flags = struct.unpack("<I", data[offset+28:offset+32])[0]
    offset += 32

    # Validate metadata
    if not (size1 == size2 and size1 > 0 and size1 < 50_000_000 and const1 == 1):
        print(f"  Invalid metadata at tensor {tensor_idx}: size1={size1}, size2={size2}, const1={const1}, dtype=0x{dtype_flags:X}")
        directory_end = offset - 32
        break

    # Parse block/layer from name
    m = re.match(r'block(\d+)\.layer(\d+)\.layer', name)
    if m:
        block_num = int(m.group(1))
        layer_num = int(m.group(2))
    else:
        block_num = -1
        layer_num = -1

    suffix_match = re.search(r'\.layer(.)$', name)
    suffix = suffix_match.group(1) if suffix_match else ""

    tensors.append({
        "index": tensor_idx,
        "name": name,
        "block": block_num,
        "layer": layer_num,
        "suffix": suffix,
        "size": size1,
        "size3": size3,
        "dtype_flags": dtype_flags,
        "dir_offset": offset - 32 - name_len - (0 if first_tensor else 8),
    })

    # Next directory entry starts immediately (no alignment for directory)
    # But align to 8 bytes for safety
    offset = (offset + 7) & ~7

directory_end = offset
print(f"\nParsed {len(tensors)} directory entries")
print(f"Directory ends at offset: {directory_end} (0x{directory_end:X})")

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
print("\n=== All Tensors (Directory) ===")
for t in tensors:
    print(f"  {t['name']:35s} block={t['block']:3d} layer={t['layer']:2d} size={t['size']:10d} ({t['size']/1024/1024:.2f} MB) dtype=0x{t['dtype_flags']:04X}")

# dtype_flags analysis
print("\n--- dtype_flags analysis ---")
dtype_counts = {}
for t in tensors:
    dtype_counts[t['dtype_flags']] = dtype_counts.get(t['dtype_flags'], 0) + 1

for dtype, count in sorted(dtype_counts.items()):
    print(f"  0x{dtype:04X}: {count} tensors")

# Total data size from directory
total_data = sum(t['size'] for t in tensors)
print(f"\nTotal tensor data (from directory): {total_data} bytes ({total_data/1024/1024:.2f} MB)")

# Data section should start at directory_end (aligned)
data_section_start = (directory_end + 7) & ~7
print(f"Data section starts at: {data_section_start} (0x{data_section_start:X})")
print(f"Data section size: {len(data) - data_section_start} bytes ({(len(data) - data_section_start)/1024/1024:.2f} MB)")

# Verify data section size matches total_data
if abs((len(data) - data_section_start) - total_data) < 1024:
    print("  >> Data section size matches total tensor data!")
else:
    print(f"  >> Mismatch: diff = {(len(data) - data_section_start) - total_data} bytes")

# Now let's verify by checking the data section
# The data should be packed sequentially in the same order as directory
print("\n--- Verifying data section ---")
data_offset = data_section_start
for i, t in enumerate(tensors[:5]):
    expected_end = data_offset + t['size']
    if expected_end <= len(data):
        sample = data[data_offset:data_offset+32]
        if len(sample) == 32:
            fp16_vals = struct.unpack('<16e', sample)
            fp16_str = ', '.join(f'{v:.4f}' for v in fp16_vals[:8])
            print(f"  Tensor {i} ({t['name']}): data@0x{data_offset:X} FP16: [{fp16_str}...]")
        data_offset = expected_end
    else:
        print(f"  Tensor {i}: data exceeds file bounds")
        break

# Verify audit
print(f"\n=== Audit Verification ===")
print(f"Expected: 153 tensors, 71 blocks (0-70)")
print(f"Found: {len(tensors)} tensors, {len(blocks)} blocks (0-{max(blocks.keys()) if blocks else -1})")

for b in range(31, 39):
    if b in blocks:
        layer_count = len(blocks[b])
        print(f"  Block {b}: {layer_count} layers (expected 4 for ViT blocks)")
    else:
        print(f"  Block {b}: MISSING")

# Save manifest with data offsets
dtype_map = {
    0x1F: "fp16",
    0x02: "fp16",
    0x17: "fp16",
    0x58: "fp16",
    0x78: "fp16",
    0x28: "fp16",
}

# Compute data offsets
data_offset = data_section_start
for t in tensors:
    t['data_offset'] = data_offset
    data_offset += t['size']

manifest = {
    "version": "310.8.3",
    "file_size": file_size,
    "num_tensors": len(tensors),
    "num_blocks": len(blocks),
    "data_section_start": data_section_start,
    "tensors": []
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