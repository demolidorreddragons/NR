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
            try:
                offset = struct.unpack('<Q', header[after_start:after_start+8])[0]
                size = struct.unpack('<Q', header[after_start+8:after_start+16])[0]
                flags = struct.unpack('<I', header[after_start+16:after_start+20])[0]
                dtype = header[after_start+20] if after_start+20 < 5512 else 0
                layout = header[after_start+21] if after_start+21 < 5512 else 0
                shape_info = struct.unpack('<H', header[after_start+22:after_start+24])[0]

                entries.append({
                    'index': i,
                    'name': name,
                    'offset': offset,
                    'size': size,
                    'flags': flags,
                    'dtype': dtype,
                    'layout': layout,
                    'shape_info': shape_info
                })
                print(f'Entry {i}: {name}, offset={offset}, size={size}, flags=0x{flags:08x}, dtype={dtype}, layout={layout}, shape_info=0x{shape_info:04x}')
            except Exception as e:
                print(f'Parse error for {name}: {e}')
                print(f'  Raw bytes: {header[after_start:after_start+24].hex()}')

        # Move to next entry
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

# Match entries to manifest tensors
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
payload_sha = hashlib.sha256(payload).hexdigest()
print(f'\nPayload SHA256: {payload_sha}')

# Check if we can extract the full payload correctly
expected_payload_size = 147689898
print(f'Payload size: {len(payload)} bytes')
print(f'Expected: {expected_payload_size} bytes')
print(f'Match: {len(payload) == expected_payload_size}')

# The 5,512 bytes header contains an index of 19 weight tensors
# The payload is the concatenated weight data
# The manifest has 157 tensors but only some are weights
# The binary weights.bin contains only the weight tensors (19 of them)

# Let's verify the payload matches the expected weight data
print('\n--- Verifying payload data ---')
for entry in entries:
    if entry['offset'] < len(payload) and entry['offset'] + entry['size'] <= len(payload):
        weight_data = payload[entry['offset']:entry['offset']+entry['size']]
        actual_sha = hashlib.sha256(weight_data).hexdigest()
        print(f'{entry["name"]}: offset={entry["offset"]}, size={entry["size"]}, sha256={actual_sha[:16]}...')
    else:
        print(f'INVALID OFFSET/SIZE: {entry["name"]} - offset={entry["offset"]}, size={entry["size"]}, payload_len={len(payload)}')