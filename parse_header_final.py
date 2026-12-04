import struct
import json
import hashlib

with open('C:/Users/Deniz/Desktop/NR/models/test/weights.bin', 'rb') as f:
    data = f.read()

header = data[:5512]
payload = data[5512:]

magic = struct.unpack('<I', header[0:4])[0]
version = struct.unpack('<I', header[4:8])[0]
count = struct.unpack('<I', header[8:12])[0]
reserved = struct.unpack('<I', header[12:16])[0]
print(f'Header: magic=0x{magic:08x}, version={version}, count={count}, reserved={reserved}')

# Known tensor names from manifest (weight tensors only)
with open('C:/Users/Deniz/Desktop/NR/models/test/manifest.json') as f:
    manifest = json.load(f)

weight_tensors = [t for t in manifest['tensors'] if t.get('is_weight', False)]
weight_names = set(t['name'] for t in weight_tensors)
weight_sizes = {t['name']: t['size'] for t in weight_tensors}

print(f'Manifest weight tensors: {len(weight_tensors)}')

# Scan header for known tensor names
pos = 16
entries = []
found_names = set()

for i in range(count):
    if pos >= 5512:
        break

    # Search for known tensor names starting at pos
    found = False
    for name in weight_names:
        if name in found_names:
            continue
        name_bytes = name.encode('ascii')
        name_len = len(name_bytes)
        if pos + name_len <= 5512 and header[pos:pos+name_len] == name_bytes:
            # Check if followed by non-ASCII or null (end of string)
            end_pos = pos + name_len
            if end_pos < 5512 and (header[end_pos] == 0 or header[end_pos] < 32 or header[end_pos] > 126):
                # Found a match
                string_start = pos
                string_end = end_pos
                name = name_bytes.decode('ascii')

                after_start = string_end = end_pos
                # Skip any null bytes
                while string_end < 5512 and header[string_end] == 0:
                    string_end += 1
                after_start = string_end

                if after_start + 24 <= 5512:
                    try:
                        size = struct.unpack('<I', header[after_start:after_start+4])[0]
                        size2 = struct.unpack('<I', header[after_start+4:after_start+8])[0]
                        flags = struct.unpack('<I', header[after_start+8:after_start+12])[0]
                        dtype = header[after_start+12] if after_start+12 < 5512 else 0
                        layout = header[after_start+13] if after_start+13 < 5512 else 0
                        shape_info = struct.unpack('<H', header[after_start+14:after_start+16])[0]
                        pad = struct.unpack('<H', header[after_start+18:after_start+20])[0]
                        reserved2 = struct.unpack('<I', header[after_start+20:after_start+24])[0]

                        entries.append({
                            'index': len(entries),
                            'name': name,
                            'size': size,
                            'flags': flags,
                            'dtype': dtype,
                            'layout': layout,
                            'shape_info': shape_info
                        })
                        print(f'Entry {len(entries)}: {name}, size={size}, flags=0x{flags:08x}, dtype={dtype}, layout={layout}, shape_info=0x{shape_info:04x}')
                        found_names.add(name)
                        found = True
                    except Exception as e:
                        print(f'Parse error for {name}: {e}')

                if found:
                    pos = string_end + 1 + 24
                    break

    if not found:
        pos += 1
        while pos < 5512 and header[pos] == 0:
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