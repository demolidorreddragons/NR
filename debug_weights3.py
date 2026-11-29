#!/usr/bin/env python3
"""
Debug the weights file format - find all tensor boundaries.
"""

import struct

weights_path = r"C:\Users\Deniz\Desktop\teste\RenoDX\DLSS5-weights-only\WEIGHTS_HT_1033.bin"

with open(weights_path, "rb") as f:
    data = f.read()

# Find all "layer" occurrences
positions = []
offset = 0
while True:
    pos = data.find(b"layer", offset)
    if pos == -1:
        break
    positions.append(pos)
    offset = pos + 1
    if len(positions) > 200:
        break

print(f"Found 'layer' at {len(positions)} positions")
for i, pos in enumerate(positions[:50]):
    # Show context
    start = max(0, pos - 20)
    end = min(len(data), pos + 30)
    chunk = data[start:end]
    ascii_str = ''.join(chr(b) if 32 <= b < 127 else '.' for b in chunk)
    print(f"  {i:3d}: pos={pos:10d} (0x{pos:X})  ...{ascii_str}...")

# Now let's look at the block structure
# The header says 19 blocks. Let's find where each block starts.
# Block N starts with "blockN" pattern
print("\n=== Block starts ===")
block_starts = []
for n in range(20):
    pattern = f"block{n}".encode()
    pos = data.find(pattern)
    if pos != -1:
        block_starts.append((n, pos))
        print(f"  Block {n:2d}: offset {pos:10d} (0x{pos:X})")
    else:
        print(f"  Block {n:2d}: NOT FOUND")

# Sort by position
block_starts.sort(key=lambda x: x[1])
print("\n=== Blocks in file order ===")
for n, pos in block_starts:
    print(f"  Block {n:2d}: offset {pos:10d} (0x{pos:X})")

# Now examine each block start in detail
print("\n=== Block detail ===")
for n, pos in block_starts[:5]:
    print(f"\n--- Block {n} at {pos} ---")
    # Show 200 bytes
    chunk = data[pos:pos+200]
    for i in range(0, min(200, len(chunk)), 16):
        line = chunk[i:i+16]
        hex_str = ' '.join(f'{b:02X}' for b in line)
        ascii_str = ''.join(chr(b) if 32 <= b < 127 else '.' for b in line)
        print(f"  {pos+i:08X}: {hex_str:<48} {ascii_str}")

# The key insight: each block contains multiple tensors
# Let's look at block 0 more carefully to find tensor boundaries within it
print("\n=== Block 0 tensor search ===")
block0_start = 16
# Search for "layer" within block 0 region (up to block 1 start)
block1_start = 21787
block0_data = data[block0_start:block1_start]
print(f"Block 0 size: {len(block0_data)} bytes")

# Find all "layer" in block 0
layer_positions = []
offset = 0
while True:
    pos = block0_data.find(b"layer", offset)
    if pos == -1:
        break
    layer_positions.append(pos)
    offset = pos + 1

print(f"Found 'layer' {len(layer_positions)} times in block 0")
for i, pos in enumerate(layer_positions):
    abs_pos = block0_start + pos
    # Show context
    start = max(0, pos - 10)
    end = min(len(block0_data), pos + 40)
    chunk = block0_data[start:end]
    ascii_str = ''.join(chr(b) if 32 <= b < 127 else '.' for b in chunk)
    print(f"  {i:2d}: rel={pos:6d} abs={abs_pos:10d}  ...{ascii_str}...")

# The tensors within a block seem to be sequentially laid out
# Each tensor: name (null-terminated), metadata (32 bytes), data
# Let's parse block 0 sequentially
print("\n=== Parsing block 0 sequentially ===")
offset = 0  # relative to block 0 start
tensor_count = 0
while offset < len(block0_data) - 50:
    # Find next null-terminated name starting with "block" or "layer"
    # Actually, tensor names within block continue the pattern
    # Look for null terminator
    null_pos = block0_data.find(b'\x00', offset)
    if null_pos == -1:
        break

    name = block0_data[offset:null_pos]
    try:
        name_str = name.decode('ascii')
    except:
        name_str = name.decode('ascii', errors='replace')

    # Check if this looks like a tensor name
    if "layer" in name_str or "block" in name_str:
        meta_start = null_pos + 1
        if meta_start + 32 <= len(block0_data):
            size1 = struct.unpack("<Q", block0_data[meta_start:meta_start+8])[0]
            size2 = struct.unpack("<Q", block0_data[meta_start+8:meta_start+16])[0]
            size3 = struct.unpack("<Q", block0_data[meta_start+16:meta_start+24])[0]
            const1 = struct.unpack("<I", block0_data[meta_start+24:meta_start+28])[0]
            dtype_flags = struct.unpack("<I", block0_data[meta_start+28:meta_start+32])[0]

            if size1 == size2 and size1 > 0 and size1 < 50_000_000 and const1 == 1:
                data_start = meta_start + 32
                data_end = data_start + size1

                print(f"  Tensor {tensor_count}: '{name_str}' size={size1} dtype=0x{dtype_flags:04X} data@[{data_start}:{data_end}]")
                tensor_count += 1
                offset = data_end
                continue

    offset = null_pos + 1

print(f"\nTotal tensors in block 0: {tensor_count}")