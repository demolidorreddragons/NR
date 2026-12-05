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

# Parse each entry sequentially
pos = 16
for i in range(count):
    if pos >= 5512:
        break

    print(f'\n--- Entry {i} at offset {pos} ---')

    # Find the string (null-terminated)
    string_start = pos
    while string_start < 5512 and header[string_start] == 0:
        string_start += 1

    if string_start >= 5512:
        break

    string_end = string_start
    while string_end < 5512 and header[string_end] != 0:
        string_end += 1

    if string_end > string_start:
        name = header[string_start:string_end].decode('ascii', errors='ignore')
        print(f'  Name: {name}')

        after_start = string_end + 1
        if after_start + 24 <= 5512:
            # Try to parse: offset (8), size (8), flags (4), dtype (1), layout (1), pad (2)
            try:
                offset = struct.unpack('<Q', header[after_start:after_start+8])[0]
                size = struct.unpack('<Q', header[after_start+8:after_start+16])[0]
                flags = struct.unpack('<I', header[after_start+16:after_start+20])[0]
                dtype = header[after_start+20] if after_start+20 < 5512 else 0
                layout = header[after_start+21] if after_start+21 < 5512 else 0
                shape_info = struct.unpack('<H', header[after_start+22:after_start+24])[0]
                print(f'  offset={offset}, size={size}, flags=0x{flags:08x}, dtype={dtype}, layout={layout}, shape_info=0x{shape_info:04x}')
            except Exception as e:
                print(f'  Parse error: {e}')
                print(f'  Raw: {header[after_start:after_start+24].hex()}')

        # Move to next entry - find next non-zero byte
        pos = string_end + 1 + 24  # approximate
        while pos < 5512 and header[pos] == 0:
            pos += 1
    else:
        pos += 1

print(f'\nDone parsing {count} entries')