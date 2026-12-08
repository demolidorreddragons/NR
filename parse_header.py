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

# Dump the entire header in a structured way
# Let's look at the raw bytes in groups
print("\n=== Full header dump (first 5512 bytes) ===")
for i in range(0, min(5512, 2048), 16):
    chunk = header[i:i+16]
    hex_str = ' '.join(f'{b:02x}' for b in chunk)
    ascii_str = ''.join(chr(b) if 32 <= b < 127 else '.' for b in chunk)
    print(f'{i:04x}: {hex_str:<48} {ascii_str}')