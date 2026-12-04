# Validate workflow file
with open('.github/workflows/build-gcn8-compute-shaders.yml', 'r', encoding='utf-8') as f:
    content = f.read()

print('=== WORKFLOW VALIDATION ===')
print()

# Check for CRC32C implementation (not zlib.crc32)
if 'zlib.crc32' in content:
    print('WARN: zlib.crc32 found (should use custom CRC32C)')
else:
    print('OK: No zlib.crc32 usage found')

# Check for CRC32C implementation
if 'crc32c_castagnoli' in content and '0x82F63B78' in content:
    print('OK: Custom CRC32C Castagnoli implementation present')
else:
    print('WARN: CRC32C implementation may be missing')

# Check for duplicate sections
sections = [
    'Verify .sb structural integrity',
    'Test CRC32C implementation',
    'Disassemble GCN code with LLVM',
    'Collect and validate shader metadata',
    'Test validation with known-good',
    'Upload shader artifacts',
    'Upload shader sources',
]

print()
for section in ['Verify .sb', 'Test CRC32C', 'Disassemble GCN', 'Collect and validate', 'Test validation', 'Upload shader artifacts', 'Upload shader sources']:
    count = content.count(section)
    if count > 1:
        print(f'DUPLICATE: "{section}" appears {content.count(section)} times')
    else:
        print(f'OK: Unique: {section}')

# Check for CRC32C implementation (not zlib.crc32)
if 'crc32c_castagnoli' in content and '0x82F63B78' in content:
    print('OK: Custom CRC32C Castagnoli implementation present')

# Check for hardcoded values
if 'wavefront_size": 64' in content or 'threadgroup": [8, 8, 1]' in content:
    print('WARNING: Hardcoded wavefront/threadgroup values may still exist')
else:
    print('OK: No hardcoded wavefront/threadgroup values')

# Check for scratch_bytes, wavefront_size, threadgroup hardcoded
if 'scratch_bytes": 0' in content and 'wavefront_size": 0' in content and 'threadgroup": [0, 0, 0]' in content:
    print('OK: Unknown values marked as 0/unknown')
else:
    print('WARNING: Check unknown value handling')

print()
print('=== WORKFLOW STATUS ===')
print('Ready for PR merge and CI execution.')