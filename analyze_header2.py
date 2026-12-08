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

# Let's scan the entire header for tensor names
pos = 16
tensor_count = 0
while pos < 5512:
    # Look for printable strings
    if header[pos] >= 32 and header[pos] < 127:
        # Find end of string
        end = pos
        while end < 5512 and header[end] >= 32 and header[end] < 127:
            end += 1
        if end > pos:
            name = header[pos:end].decode('ascii', errors='ignore')
            if name.startswith('block') or name.startswith('input_') or name.startswith('output_'):
                print(f'Found tensor name at offset {pos}: {name}')
                # Check what's before (4 bytes)
                if pos >= 4:
                    prev = struct.unpack('<I', header[pos-4:pos])[0]
                    print(f'  4 bytes before: 0x{prev:08x}')
                # Check after the string
                after_start = end + 1  # skip null terminator
                if after_start + 24 <= len(header):
                    after = header[after_start:after_start+24]
                    try:
                        offset, size = struct.unpack('<QQ', header[after_start:after_start+16])
                        flags = struct.unpack('<I', header[after_start+16:after_start+20])[0]
                        print(f'  offset={offset}, size={size}, flags=0x{flags:08x}')
                    except:
                        print(f'  raw after: {header[after_start:after_start+24].hex()}')
                tensor_count += 1
            pos = end + 1
        else:
            pos += 1

print(f'Total tensor entries found: {tensor_count}')