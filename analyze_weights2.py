#!/usr/bin/env python3
"""
Better analysis of DLSS 5 weights file format.
"""

import struct

weights_path = r"C:\Users\Deniz\Desktop\teste\RenoDX\DLSS5-weights-only\WEIGHTS_HT_1033.bin"

with open(weights_path, "rb") as f:
    data = f.read()

print(f"File size: {len(data)} bytes")

# Header
file_size = struct.unpack("<Q", data[0:8])[0]
print(f"File size from header: {file_size}")

# The header seems to be: 8 bytes file_size, then tensor entries
# Each tensor entry: null-terminated name, then tensor metadata + data

# Let's find all tensor names by scanning for "block" pattern
offset = 16
tensors = []

while offset < len(data):
    # Find "block" pattern
    block_pos = data.find(b"block", offset)
    if block_pos == -1:
        break

    # Read null-terminated name
    name_end = data.find(b'\x00', block_pos)
    if name_end == -1:
        break

    name_bytes = data[block_pos:name_end]
    try:
        name = name_bytes.decode('ascii')
    except:
        name = name_bytes.decode('ascii', errors='replace')

    data_start = name_end + 1

    # Parse tensor metadata at data_start
    # Format appears to be:
    # uint64: offset1 (or size1)
    # uint64: offset2 (or size2)
    # uint32: 1 (constant?)
    # uint32: name_suffix_length?
    # then name suffix

    if data_start + 24 <= len(data):
        # Read the metadata
        off1 = struct.unpack("<Q", data[data_start:data_start+8])[0]
        off2 = struct.unpack("<Q", data[data_start+8:data_start+16])[0]
        const1 = struct.unpack("<I", data[data_start+16:data_start+20])[0]
        suffix_len = struct.unpack("<I", data[data_start+20:data_start+24])[0]

        # Read suffix
        suffix_start = data_start + 24
        suffix_end = suffix_start + suffix_len
        if suffix_end <= len(data):
            suffix = data[suffix_start:suffix_end].decode('ascii', errors='ignore')
            full_name = name + suffix
        else:
            suffix = ""
            full_name = name

        tensors.append({
            "base_name": name,
            "suffix": suffix,
            "full_name": full_name,
            "name_offset": block_pos,
            "data_offset": data_start,
            "off1": off1,
            "off2": off2,
            "const1": const1,
            "suffix_len": suffix_len,
            "data_start": suffix_end
        })

    offset = block_pos + 1

print(f"Found {len(tensors)} tensor entries\n")

# Group by block
blocks = {}
for t in tensors:
    # Extract block number
    import re
    m = re.match(r'block(\d+)\.layer(\d+)', t['base_name'])
    if m:
        block_num = int(m.group(1))
        layer_num = int(m.group(2))
        if block_num not in blocks:
            blocks[block_num] = []
        blocks[block_num].append(t)

# Print block structure
for block_num in sorted(blocks.keys()):
    layers = blocks[block_num]
    layer_nums = sorted(set(re.match(r'block\d+\.layer(\d+)', t['base_name']).group(1) for t in layers if re.match(r'block\d+\.layer(\d+)', t['base_name'])))
    print(f"Block {block_num:3d}: {len(layers)} tensors, layers={layer_nums}")
    for t in layers:
        size = t['off1']  # Assuming off1 is size
        print(f"  {t['full_name']:40s} off1={t['off1']:12d} off2={t['off2']:12d} data_start={t['data_start']:12d} size={size:10d}")

# Now let's calculate actual tensor data sizes by looking at gaps
print("\n--- Tensor data sizes (from gaps) ---")
for i in range(len(tensors) - 1):
    t1 = tensors[i]
    t2 = tensors[i+1]
    data_size = t2['name_offset'] - t1['data_start']
    if data_size > 0 and data_size < 50_000_000:  # Sanity check
        print(f"{t1['full_name']:40s} data_size={data_size:10d} bytes ({data_size/1024/1024:.2f} MB)")

# Last tensor
last = tensors[-1]
last_size = len(data) - last['data_start']
print(f"{last['full_name']:40s} data_size={last_size:10d} bytes ({last_size/1024/1024:.2f} MB)")

# Check if off1 matches actual data size
print("\n--- Verify off1 == data_size ---")
for i in range(len(tensors) - 1):
    t1 = tensors[i]
    t2 = tensors[i+1]
    actual_size = t2['name_offset'] - t1['data_start']
    if t1['off1'] != actual_size:
        print(f"MISMATCH: {t1['full_name']} off1={t1['off1']} actual={actual_size}")

print("\nDone.")