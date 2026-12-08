import struct

with open('models/test/weights.bin', 'rb') as f:
    data = f.read()

header = data[:5512]

print('Bytes 0x10-0x3a:')
for i in range(0x10, 0x3b):
    b = header[i]
    if 32 <= b < 127:
        char = chr(b)
    else:
        char = '\\x{:02x}'.format(b)
    print('  0x{:02x}: 0x{:02x} ({})'.format(i, b, char))