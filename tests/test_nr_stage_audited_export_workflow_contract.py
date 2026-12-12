#!/usr/bin/env python3
"""Contract for the audited-export staging workflow.

The workflow declares manifest_path/stage_path/live inputs; the
step must actually forward them to tools/stage_audited_export.py
(a previous revision forwarded neither, so nothing could ever be
staged), must pass them via env -- never interpolated into the
PowerShell script, where a quote in a path input would become code
on the privileged self-hosted runner -- must give the script
search roots so empty inputs auto-locate the stage, and must
upload the verdict even when staging fails.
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

steps = job["steps"]
stage_step = next(s for s in steps if "run" in s)
run_script = stage_step["run"]
# No input interpolation inside the script body: injection surface.
assert "${{ inputs" not in run_script, run_script
assert "${{" not in run_script, run_script
# Inputs arrive via env and are forwarded as data.
env = stage_step["env"]
assert env["NR_MANIFEST_PATH"] == "${{ inputs.manifest_path }}"
assert env["NR_STAGE_PATH"] == "${{ inputs.stage_path }}"
assert env["NR_LIVE"] == "${{ inputs.live }}"
assert env["NR_PS4_IP"] == "${{ inputs.ps4_ip }}"
assert "'--manifest', $env:NR_MANIFEST_PATH" in run_script
assert "'--stage', $env:NR_STAGE_PATH" in run_script
assert "$env:NR_LIVE -eq 'true'" in run_script
assert "'--live'" in run_script
assert "'--ps4-ip', $env:NR_PS4_IP" in run_script
# Auto-locate roots so a bare dispatch finds the stage itself.
assert "'--search-root', $root" in run_script
assert r"$env:USERPROFILE\Desktop\NR\models" in run_script
assert r"$env:USERPROFILE\Desktop\NR" in run_script
assert "tools/stage_audited_export.py" in run_script
assert "stage-audited-export-verdict.json" in run_script

upload_step = next(
    s for s in steps if s.get("uses", "").startswith("actions/upload"))
# Verdict uploads even on staging failure (it names the blocker).
assert upload_step["if"] == "always()"
# Only the metadata-only verdict is uploaded; no weights ever
# leave the runner as an artifact.
assert upload_step["with"]["path"] == "stage-audited-export-verdict.json"
assert upload_step["with"]["retention-days"] == 30

print("NR stage audited export workflow contract passed")
