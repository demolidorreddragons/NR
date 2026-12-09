"""Validate the GCN8 compute-shader workflow file (fail-closed)."""

import sys

WORKFLOW_PATH = '.github/workflows/build-gcn8-compute-shaders.yml'
REQUIRED_SECTIONS = (
    'Verify .sb', 'Disassemble GCN', 'Collect and validate',
    'Upload shader artifacts', 'Upload shader sources',
)

with open(WORKFLOW_PATH, 'r', encoding='utf-8') as f:
    content = f.read()

print('=== WORKFLOW VALIDATION ===')
print()

checks = [
    ('PSBC invoked with -n (PS4 Neo/GFX8)', '$PSBC_BIN -n -f' in content),
    ('Real .sb validator used', 'tools/validate_psbc_sb.py verify' in content),
    ('Validator self-test present', 'tools/validate_psbc_sb.py self-test' in content),
    ('No invented CPBS container check', '0x53425043' not in content),
    ('No CRC32C Castagnoli check', 'crc32c_castagnoli' not in content),
]
failures = 0
for label, ok in checks:
    print(f"{'OK' if ok else 'FAIL'}: {label}")
    failures += 0 if ok else 1

for section in REQUIRED_SECTIONS:
    count = content.count(section)
    if count == 1:
        print(f'OK: Unique: {section}')
    else:
        print(f'FAIL: "{section}" appears {count} times, expected 1')
        failures += 1

print()
print('=== WORKFLOW STATUS ===')
if failures:
    print(f'FAILED: {failures} check(s) failed.')
    sys.exit(1)
print('All workflow checks passed.')
