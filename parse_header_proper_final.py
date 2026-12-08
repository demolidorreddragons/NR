import struct
import json
import hashlib

with open('C:/Users/Deniz/Desktop/NR/models/test/weights.bin', 'rb') as f:
    data = f.read()

header = data[:5512]
payload = data[5512:]

# First 16 bytes: header magic/version/count
magic = struct.unpack('<I', header[0:4])[0]
version = struct.unpack('<I', header[4:8])[0]
count = struct.unpack('<I', header[8:12])[0]
reserved = struct.unpack('<I', header[12:16])[0]
print(f'Header: magic=0x{magic:08x}, version={version}, count={count}, reserved={reserved}')

# Parse each entry sequentially
pos = 16
entries = []

for i in range(count):
    if pos >= 5512:
        break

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

        after_start = string_end + 1
        if after_start + 24 <= 5512:
            # Format: size(4), size2(4), flags(4), dtype(1), layout(1), shape_info(2), pad(2) = 24 bytes
            size = struct.unpack('<I', header[after_start:after_start+4])[0]
            size2 = struct.unpack('<I', header[after_start+4:after_start+8])[0]
            flags = struct.unpack('<I', header[after_start+8:after_start+12])[0]
            dtype = header[after_start+12] if after_start+12 < 5512 else 0
            layout = header[after_start+13] if after_start+13 < 5512 else 0
            shape_info = struct.unpack('<H', header[after_start+14:after_start+16])[0]
            pad = struct.unpack('<H', header[after_start+18:after_start+20])[0]
            reserved2 = struct.unpack('<I', header[after_start+20:after_start+24])[0]

            entries.append({
                'index': i,
                'name': name,
                'size': size,
                'flags': flags,
                'dtype': dtype,
                'layout': layout,
                'shape_info': shape_info
            })
            print(f'Entry {i}: {name}, size={size}, flags=0x{flags:08x}, dtype={dtype}, layout={layout}, shape_info=0x{shape_info:04x}')
        except Exception as e:
            print(f'Parse error for {name}: {e}')
            print(f'  Raw bytes: {header[after_start:after_start+24].hex()}')

        # Move to next entry (24 bytes after string)
        pos = string_end + 1 + 24
        while pos < 5512 and header[pos] == 0:
            pos += 1
    else:
        pos += 1

print(f'\nTotal entries parsed: {len(entries)}')

# Validate against manifest
with open('C:/Users/Deniz/Desktop/NR/models/test/manifest.json') as f:
    manifest = json.load(f)

weight_tensors = [t for t in manifest['tensors'] if t.get('is_weight', False)]
print(f'\nManifest weight tensors: {len(weight_tensors)}')

matched = 0
for entry in entries:
    for t in weight_tensors:
        if t['name'] == entry['name']:
            if t['size'] == entry['size']:
                matched += 1
                print(f'MATCH: {entry["name"]} - size {entry["size"]} matches')
            else:
                print(f'SIZE MISMATCH: {entry["name"]} - manifest={t["size"]}, binary={entry["size"]}')
            break
    else:
        print(f'NOT FOUND IN MANIFEST: {entry["name"]}')

print(f'\nMatched: {matched}/{len(entries)}')

# Verify payload integrity
payload = data[5512:]
payload_sha = hashlib.sha256(payload).hexdigest()
print(f'\nPayload SHA256: {hashlib.sha256(payload).hexdigest()}')

expected_payload_size = 147689898
print(f'Payload size: {len(payload)} bytes')
print(f'Expected: {expected_payload_size} bytes')
print(f'Match: {len(payload) == expected_payload_size}')

# The offsets in payload are IMPLICIT - sequential accumulation of sizes
print('\n--- Computing implicit payload offsets ---')
current_offset = 0
for entry in entries:
    entry['payload_offset'] = current_offset
    print(f'{entry["name"]}: payload_offset={current_offset}, size={entry["size"]}')
    current_offset += entry['size']

print(f'\nTotal accumulated size: {current_offset}')
print(f'Expected: {expected_payload_size}')
print(f'Match: {current_offset == expected_payload_size}')

# Verify each tensor can be extracted correctly
print('\n--- Verifying payload extraction ---')
for entry in entries:
    offset = entry['payload_offset']
    size = entry['size']
    if offset + size <= len(payload):
        weight_data = payload[offset:offset+size]
        actual_sha = hashlib.sha256(payload[offset:offset+size]).hexdigest()
        print(f'{entry["name"]}: OK, sha256={hashlib.sha256(payload[offset:offset+size]).hexdigest()[:16]}...')
    else:
        print(f'INVALID: {entry["name"]} - offset={entry["payload_offset"]}, size={entry["size"]}')

print(f'\nTotal accumulated size: {current_offset}')
print(f'Expected: {expected_payload_size}')
print(f'Match: {current_offset == expected_payload_size}')