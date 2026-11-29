#!/usr/bin/env python3
"""
Debug the weights file format - examine first tensor in detail.
"""

import struct

weights_path = r"C:\Users\Deniz\Desktop\teste\RenoDX\DLSS5-weights-only\WEIGHTS_HT_1033.bin"

with open(weights_path, "rb") as f:
    data = f.read()

# First tensor starts at offset 16 (after header)
# At offset 16: magic (8 bytes) = 0x1300000000000000
# At offset 24: name starts

print("=== First tensor detailed ===")
offset = 16
magic = struct.unpack("<Q", data[offset:offset+8])[0]
print(f"Magic at {offset}: 0x{magic:016X}")

offset = 24  # name starts here
print(f"\nName bytes from offset {offset}:")
for i in range(80):
    b = data[offset + i]
    char = chr(b) if 32 <= b < 127 else f'\\x{b:02X}'
    print(f"  [{offset+i:08X}] = 0x{b:02X} '{char}'")
    if i > 50 and b == 0:
        print("  ^ NULL TERMINATOR FOUND")
        break

# Let's look at the metadata area
print("\n=== Metadata area (offset 48-80) ===")
for i in range(48, 80, 4):
    val32 = struct.unpack("<I", data[i:i+4])[0]
    val64 = struct.unpack("<Q", data[i:i+8])[0] if i+8 <= len(data) else 0
    print(f"  [{i:08X}] uint32={val32:10d} (0x{val32:08X})  uint64={val64} (0x{val64:016X})")

# The name seems to be "block0.layer0.layer" + some suffix bytes
# Let's check where the null terminator is
null_pos = data.find(b'\x00', 24)
print(f"\nFirst null after offset 24: {null_pos}")

if null_pos != -1:
    name = data[24:null_pos].decode('ascii')
    print(f"Name: '{name}'")

    # Metadata starts after null
    meta_start = null_pos + 1
    print(f"\nMetadata at offset {meta_start}:")
    for i in range(0, 32, 4):
        val32 = struct.unpack("<I", data[meta_start+i:meta_start+i+4])[0]
        val64 = struct.unpack("<Q", data[meta_start+i:meta_start+i+8])[0]
        print(f"  +{i:2d}: uint32={val32:10d} (0x{val32:08X})  uint64={val64} (0x{val64:016X})")

# Let's check all tensor entry points
print("\n=== All tensor entry points ===")
positions = [16, 21787, 42534, 239794, 437054, 634314, 831574, 1061586, 1750894, 2440202, 3129510, 3818818, 4508126, 4528873, 5218181, 5907489, 6727489, 7252217, 7515461, 8433105]
for i, pos in enumerate(positions):
    magic = struct.unpack("<Q", data[pos:pos+8])[0]
    null_pos = data.find(b'\x00', pos+8)
    if null_pos != -1:
        name = data[pos+8:null_pos].decode('ascii', errors='replace')
        print(f"  Tensor {i}: pos={pos} magic=0x{magic:016X} name='{name}' null_at={null_pos}")
    else:
        print(f"  Tensor {i}: pos={pos} magic=0x{magic:016X} NO NULL FOUND")

# Check the gap between tensors
print("\n=== Tensor gaps ===")
for i in range(len(positions)-1):
    gap = positions[i+1] - positions[i]
    print(f"  Tensor {i} -> {i+1}: gap = {gap} bytes")