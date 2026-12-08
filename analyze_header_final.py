import struct

with open('C:/Users/Deniz/Desktop/NR/models/test/weights.bin', 'rb') as f:
    data = f.read()

header = data[:5512]

# First 16 bytes: header magic/version/count
magic = struct.unpack('<I', header[0:4])[0]
version = struct.unpack('<I', header[4:8])[0]
count = struct.unpack('<I', header[8:12])[0]
reserved = struct.unpack('<I', header[12:16])[0]
print(f'Header: magic=0x{magic:08x}, version={version}, count={count}, reserved={reserved}')

# Try to parse each entry sequentially
pos = 16
for i in range(count):
    if pos >= 5512:
        break

    print(f'\n--- Entry {i} at offset {pos} ---')

    # Try to find a string starting at pos or pos+4
    # Check if there's a string at pos
    if pos < 5512 and 32 <= header[pos] < 127:
        string_start = pos
    elif pos + 4 < 5512 and 32 <= header[pos+4] < 127:
        string_start = pos + 4
    else:
        # Search for next printable string
        string_start = pos
        while string_start < 5512 and not (32 <= header[string_start] < 127):
            string_start += 1
        if string_start >= 5512:
            break

    # Find end of string
    string_end = string_start
    while string_end < 5512 and header[string_end] != 0:
        string_end += 1

    if string_end > string_start:
        name = header[string_start:string_end].decode('ascii', errors='ignore')
        print(f'  Name: {name}')

        # Check what's after the string (skip null terminator)
        after_start = string_end + 1
        if after_start + 24 <= 5512:
            after = header[after_start:string_end+25]
            try:
                offset, size = struct.unpack('<QQ', header[after_start:after_start+16])
                flags = struct.unpack('<I', header[after_start+16:after_start+20])[0]
                dtype = header[after_start+20] if after_start+20 < 5512 else 0
                layout = header[after_start+21] if after_start+21 < 5512 else 0
                print(f'  offset={offset}, size={size}, flags=0x{flags:08x}, dtype={dtype}, layout={layout}')
            except Exception as e:
                print(f'  Parse error: {e}')
                print(f'  Raw after: {header[after_start:after_start+24].hex()}')

    # Advance pos - estimate entry size
    # Look for next string
    next_pos = pos + 1
    while next_pos < 5512 and not (32 <= header[next_pos] < 127):
        next_pos += 1
    if next_pos >= 5512:
        break
    pos = next_pos

print(f'\nDone parsing {count} entries')