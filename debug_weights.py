#!/usr/bin/env python3
"""
Debug the weights file format by examining raw bytes around tensor entries.
"""

import struct

weights_path = r"C:\Users\Deniz\Desktop\teste\RenoDX\DLSS5-weights-only\WEIGHTS_HT_1033.bin"

with open(weights_path, "rb") as f:
    data = f.read()

print(f"File size: {len(data)} bytes")

# Let's look at the first few "block" occurrences
positions = []
offset = 0
while True:
    pos = data.find(b"block", offset)
    if pos == -1:
        break
    positions.append(pos)
    offset = pos + 1
    if len(positions) > 20:
        break

print(f"\nFound 'block' at positions: {positions[:20]}")

# Examine each position
for i, pos in enumerate(positions[:10]):
    print(f"\n=== Position {pos} (tensor {i}) ===")
    # Show 100 bytes around this position
    start = max(0, pos - 8)
    end = min(len(data), pos + 120)
    chunk = data[start:end]

    # Hex dump
    for j in range(0, len(chunk), 16):
        line = chunk[j:j+16]
        hex_str = ' '.join(f'{b:02X}' for b in line)
        ascii_str = ''.join(chr(b) if 32 <= b < 127 else '.' for b in line)
        print(f"  {start+j:08X}: {hex_str:<48} {ascii_str}")

# Now let's look at the header more carefully
print("\n=== HEADER (first 32 bytes) ===")
header = data[0:32]
for j in range(0, 32, 16):
    line = header[j:j+16]
    hex_str = ' '.join(f'{b:02X}' for b in line)
    print(f"  {j:08X}: {hex_str}")

# Parse header
file_size = struct.unpack("<Q", data[0:8])[0]
num_tensors = struct.unpack("<Q", data[8:16])[0]
print(f"File size: {file_size}")
print(f"Num tensors: {num_tensors}")

# Look at what comes after header
print("\n=== Bytes at offset 16-80 ===")
chunk = data[16:80]
hex_str = ' '.join(f'{b:02X}' for b in chunk)
print(f"  {hex_str}")

# Try to find the actual structure - maybe there's a table of contents?
# Let's search for patterns
print("\n=== Searching for tensor table ===")
# Look for sequences that might be offsets/sizes
for i in range(16, min(500, len(data)), 8):
    val = struct.unpack("<Q", data[i:i+8])[0]
    if val == file_size:
        print(f"  Found file_size at offset {i}")

# Look for the first tensor name properly
print("\n=== First tensor name search ===")
first_block = data.find(b"block0")
print(f"First 'block0' at offset: {first_block}")

# Show bytes before block0
if first_block > 32:
    chunk = data[16:first_block]
    print(f"Bytes between header and block0 ({len(chunk)} bytes):")
    for j in range(0, len(chunk), 16):
        line = chunk[j:j+16]
        hex_str = ' '.join(f'{b:02X}' for b in line)
        ascii_str = ''.join(chr(b) if 32 <= b < 127 else '.' for b in line)
        print(f"  {16+j:08X}: {hex_str:<48} {ascii_str}")