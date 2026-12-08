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

# Let's dump the header in a structured way
pos = 16
for i in range(count):
    print(f'\n--- Entry {i} at offset {pos} ---')

    # Print 64 bytes from current position
    chunk = header[pos:pos+80]
    hex_str = ' '.join(f'{b:02x}' for b in chunk[:64])
    ascii_str = ''.join(chr(b) if 32 <= b < 127 else '.' for b in chunk[:64])
    print(f'  Raw: {hex_str}')
    print(f'  ASCII: {ascii_str}')

    # Try to parse the entry
    # Try different possible structures
    if pos + 4 <= len(header):
        field1 = struct.unpack('<I', header[pos:pos+4])[0]
        print(f'  Field1 (uint32): 0x{field1:08x} ({field1})')

    # Try to find string
    str_start = pos + 4
    if string_start < len(header) and header[string_start] != 0:
        end = string_start
        while end < len(header) and header[end] != 0:
            end += 1
        if end > string_start:
            name = header[string_start:end].decode('ascii', errors='ignore')
            print(f'  Name: {name}')
            after_start = end + 1
            if after_start + 24 <= len(header):
                after = header[after_start:after_start+24]
                try:
                    offset, size = struct.unpack('<QQ', header[after_start:after_start+16])
                    flags = struct.unpack('<I', header[after_start+16:after_start+20])[0]
                    print(f'  offset={offset}, size={size}, flags=0x{flags:08x}')
                except:
                    print(f'  raw after: {header[after_start:after_start+24].hex()}')

    # Move to next entry - estimate entry size
    # Try to find next string
    pos += 1
    while pos < 5512 and header[pos] == 0:
        pos += 1
    if pos >= 5512:
        break

    # Safety limit
    if pos > 5512:
        break
"