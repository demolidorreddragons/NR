#!/usr/bin/env python3
"""
Analyze DLSS 5 weights file (WEIGHTS_HT_1033.bin) to extract manifest.
"""

import struct
import json

weights_path = r"C:\Users\Deniz\Desktop\teste\RenoDX\DLSS5-weights-only\WEIGHTS_HT_1033.bin"

with open(weights_path, "rb") as f:
    data = f.read()

print(f"File size: {len(data)} bytes ({len(data)/1024/1024:.2f} MB)")

# Parse header
magic = struct.unpack("<Q", data[0:8])[0]
print(f"Magic/Size: 0x{magic:X} = {magic}")

num_tensors = struct.unpack("<Q", data[8:16])[0]
print(f"Num tensors (from header): {num_tensors}")

# Parse tensor entries
offset = 16
tensors = []

while offset < len(data):
    # Find null-terminated name
    name_end = data.find(b'\x00', offset)
    if name_end == -1:
        break

    name = data[offset:name_end].decode('ascii', errors='ignore')
    data_start = name_end + 1

    # Next tensor name starts at next null-terminated string
    # But we need to find where this tensor's data ends
    # Look ahead for next valid tensor name pattern

    # For now, just collect names
    if name.startswith("block") and ".layer" in name:
        tensors.append({"name": name, "name_offset": offset, "data_offset": data_start})

    # Move to next potential name
    offset = name_end + 1

    # Skip data - find next "block" pattern
    next_block = data.find(b"block", offset)
    if next_block == -1:
        break
    offset = next_block

print(f"Found {len(tensors)} tensor entries")

# Show first 20
for t in tensors[:20]:
    print(f"  {t['name']:30s} name_off={t['name_offset']:10d} data_off={t['data_offset']:10d}")

# Now parse the actual tensor data structure
# After each name, there should be: dtype, shape, then raw data
# Let's examine the binary format more carefully

print("\n--- Detailed parsing of first few tensors ---")
offset = 16
for i in range(min(5, len(tensors))):
    t = tensors[i]
    print(f"\nTensor {i}: {t['name']}")
    print(f"  Name at offset {t['name_offset']}")
    print(f"  Data starts at {t['data_offset']}")

    # Look at bytes around data start
    start = t['data_offset']
    chunk = data[start:start+64]
    hex_str = ' '.join(f'{b:02X}' for b in chunk)
    print(f"  First 64 bytes: {hex_str}")

    # Try to parse as: dtype (4 bytes?), ndim (4 bytes?), dims...
    if len(chunk) >= 16:
        # Common format: uint32 dtype, uint32 ndim, then dims
        dtype_val = struct.unpack("<I", chunk[0:4])[0]
        ndim = struct.unpack("<I", chunk[4:8])[0]
        print(f"  dtype={dtype_val}, ndim={ndim}")
        if ndim > 0 and ndim <= 8 and len(chunk) >= 8 + ndim*4:
            dims = struct.unpack(f"<{ndim}I", chunk[8:8+ndim*4])
            print(f"  dims={dims}")

# Save tensor list for reference
with open("tensor_names.json", "w") as f:
    json.dump([t['name'] for t in tensors], f, indent=2)
print("\nSaved tensor_names.json")