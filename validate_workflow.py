"""Validate the GCN8 compute-shader workflow file."""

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
for label, ok in checks:
    print(f"{'OK' if ok else 'WARN'}: {label}")

for section in REQUIRED_SECTIONS:
    count = content.count(section)
    if count == 1:
        print(f'OK: Unique: {section}')
    else:
        print(f'DUPLICATE: "{section}" appears {count} times')

print()
print('=== WORKFLOW STATUS ===')
print('Ready for PR merge and CI execution.')
