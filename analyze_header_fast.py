import struct
import re

with open('C:/Users/Deniz/Desktop/NR/models/test/weights.bin', 'rb') as f:
    data = f.read()

header = data[:5512]

# First 16 bytes: header magic/version/count
magic = struct.unpack('<I', header[0:4])[0]
version = struct.unpack('<I', header[4:8])[0]
count = struct.unpack('<I', header[8:12])[0]
reserved = struct.unpack('<I', header[12:16])[0]
print(f'Header: magic=0x{magic:08x}, version={version}, count={count}, reserved={reserved}')

# Use regex to find all tensor names in the header
header_bytes = bytes(header)
# Find all ASCII strings that look like tensor names
pattern = rb'(block\d+(\.layer\d+)*\.layer|input_\w+|output_\w+)'
matches = list(re.finditer(pattern, header_bytes))

print(f'Found {len(matches)} tensor name matches')

for match in matches[:10]:  # First 10
    pos = match.start()
    name = match.group().decode('ascii')
    print(f'Found tensor name at offset {pos}: {name}')

    # Check what's before (4 bytes)
    if pos >= 4:
        prev = struct.unpack('<I', header[pos-4:pos])[0]
        print(f'  4 bytes before: 0x{prev:08x}')

    # Check after the string
    end = match.end()
    after_start = end + 1  # skip null terminator
    if after_start + 24 <= len(header):
        after = header[after_start:after_start+24]
        try:
            offset, size = struct.unpack('<QQ', header[after_start:after_start+16])
            flags = struct.unpack('<I', header[after_start+16:after_start+20])[0]
            print(f'  offset={offset}, size={size}, flags=0x{flags:08x}')
        except:
            print(f'  raw after: {header[after_start:after_start+24].hex()}')
    print()

print(f'\nTotal tensor entries found: {len(matches)}')