#!/usr/bin/env python3
"""Contract for the audited-export staging workflow.

The workflow declares manifest_path/stage_path/live inputs; the
step must actually forward them to tools/stage_audited_export.py.
A previous revision called the script with neither --manifest nor
--stage and without --live, so every dispatch failed closed with
"locate requires exactly one of --manifest/--stage" and nothing
could ever be staged, live or not.
"""
from pathlib import Path

import yaml

workflow_path = Path(".github/workflows/nr-stage-audited-export.yml")
workflow = workflow_path.read_text(encoding="utf-8")

parsed = yaml.safe_load(workflow)
assert parsed["name"] == "NR stage audited export (manual)"
assert parsed[True]["workflow_dispatch"]["inputs"]["live"]["default"] is False
inputs = parsed[True]["workflow_dispatch"]["inputs"]
assert set(inputs) == {"manifest_path", "stage_path", "live", "ps4_ip"}
job = parsed["jobs"]["stage-audited-export"]
assert job["runs-on"] == ["self-hosted", "Windows", "X64", "ps4-lan"]
assert parsed["concurrency"]["group"] == "nr-stage-audited-export"

assert "'${{ inputs.manifest_path }}'" in workflow
assert "'${{ inputs.stage_path }}'" in workflow
assert "'${{ inputs.live }}' -eq 'true'" in workflow
assert "'--manifest', '${{ inputs.manifest_path }}'" in workflow
assert "'--stage', '${{ inputs.stage_path }}'" in workflow
assert "'--live'" in workflow
assert "tools/stage_audited_export.py" in workflow
assert "stage-audited-export-verdict.json" in workflow
# Only the metadata-only verdict is uploaded; no weights ever
# leave the runner as an artifact.
assert "if-no-files-found: error" in workflow
assert "retention-days: 30" in workflow

print("NR stage audited export workflow contract passed")
