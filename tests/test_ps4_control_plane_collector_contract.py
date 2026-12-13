#!/usr/bin/env python3
"""Static safety contract for the PS4 control-plane read-only collector."""
from pathlib import Path
import re

script = Path("tools/ps4-control-plane-preflight.ps1").read_text(encoding="utf-8")
workflow = Path(".github/workflows/ps4-control-plane-preflight.yml").read_text(encoding="utf-8")

# The privileged workflow must use the existing Windows LAN runner and reviewed default-branch source.
assert "runs-on: [self-hosted, Windows, X64, ps4-lan]" in workflow
assert "ref: ${{ github.sha }}" in workflow
assert "COLLECTOR_COMMIT: ${{ github.sha }}" in workflow
assert "COLLECTOR_REF: main" in workflow
assert "shell: powershell -NoProfile -ExecutionPolicy Bypass -File {0}" in workflow
assert "ps4-control-plane-preflight-${{ github.run_id }}" in workflow
assert "GITHUB_RUN_ID" in script and "COLLECTOR_COMMIT" in script and "COLLECTOR_REF" in script
assert "collector_commit=$env:COLLECTOR_COMMIT" in script
assert "collector_ref=$env:COLLECTOR_REF" in script
assert "preflight_run_id=$env:GITHUB_RUN_ID" in script
assert "workflow_run:" in workflow and 'workflows: ["PS4 PRX and PKG build"]' in workflow
assert "timeout-minutes: 30" in workflow
assert r"PS4_IP: ${{ vars.PS4_IP }}" in workflow

# Network target is constrained to a literal IPv4 and all run/provenance identifiers are required.
assert "[System.Net.IPAddress]::TryParse" in script
assert "AddressFamily]::InterNetwork" in script

assert workflow.count("Collect read-only PS4 control-plane inventory") == 1
assert script.count("$root = Join-Path") == 1
assert script.rstrip().endswith('Write-Host "CONTROL_PLANE_READ_ONLY_COMPLETE"')
# Only the three explicitly read-only FTP verbs may be assigned to requests.
ftp_methods = set(re.findall(r"\[System\.Net\.WebRequestMethods\+Ftp\]::(\w+)", script))
assert ftp_methods == {"ListDirectoryDetails", "GetFileSize", "DownloadFile"}, ftp_methods
assert not re.search(r"WebRequestMethods\+Ftp\]::(?:UploadFile|DeleteFile|Rename|MakeDirectory|RemoveDirectory)", script)

# LIST evidence must remain byte-for-byte and must not be decoded/re-encoded.
assert "ListDirectoryDetails" in script
assert "$sourceStream.CopyTo($output)" in script
assert ".raw.bin" in script
listing_section = script.split("# Safe RPI fingerprint:")[0]
assert "StreamReader" not in listing_section
assert "WriteAllText($destination" not in script
assert "[IO.FileMode]::CreateNew" in script
assert "$output.Flush($true)" in script
assert '".partial"' in script and 'result="partial"' in script

# GET snapshots need pre/post remote size, local size/hash, and timestamp provenance.
assert script.count("GetFileSize") >= 2
assert "remote_bytes_before=$remoteBefore" in script
assert "remote_bytes_after=$remoteAfter" in script
assert "size_stable=$stable" in script
for remote in (
    "/data/GoldHEN/ps4_neural_engine_install.log",
    "/data/GoldHEN/plugins/ps4_neural_engine.prx.pne-release.ini",
    "/data/GoldHEN/plugins/ps4_neural_engine.prx.pne-tmp",
    "/data/GoldHEN/plugins/ps4_neural_engine.prx.pne-backup",
    "/data/GoldHEN/plugins/ps4_neural_engine.prx.pne-backup.001",
    "/user/app/PNEU00001/app.pkg",
    "/user/app/PNEU00004/app.pkg",
    "/user/data/pkg/PS4-Neural-Engine-015.pkg",
    "/data/pkg/PS4-Neural-Engine-015.pkg",
    "/data/pkg/PS4-Neural-Engine-015-7609b5d2b536.pkg",
    "/data/pkg/PS4-Neural-Engine-015-089684400316.pkg",
    "/data/pkg/PS4-Neural-Engine-006-dfda3a974df8.pkg",
    "/data/pkg/PS4-Neural-Engine-006-eb68c632848b.pkg",
    "/data/pkg/PS4-Neural-Engine-006-a3c9eb2b185e.pkg",
    "/data/pkg/PS4-Neural-Engine-006-0f0e7060fc3d.pkg",
    "/data/pkg/PS4-Neural-Engine-006-8d95e10d45e9.pkg",
):
    assert remote in script
assert 'schema="nr.ps4.control-plane-preflight.v3"' in script
assert "16777216" in script, "large files must be bounded before GET"
assert "Get-FileHash" in script
assert "started_utc=$started" in script and "completed_utc=" in script

# Failure #139: a single transient FTP failure (or a refused SIZE probe) on
# the required installed app.pkg used to end the offline inspection with no
# usable evidence. The collector must retry a bounded number of times and
# must not let a failed size probe discard a downloadable file.
assert "MaxFtpSnapshotAttempts" in script
assert "while($attempt -lt $maxAttempts)" in script
assert "Save-BoundedDownload" in script
assert '$sizeProbe="getsize_unavailable"' in script
assert 'stability_proof="double_get_sha256_match"' in script
assert "exceeds the 16777216-byte evidence cap" in script
assert 'result="skipped_size_limit"' in script
# Reaudit: a size/mutability mismatch is a failed attempt, not a
# verdict. Both snapshot paths retry while attempts remain and only
# record size_or_mutability_mismatch once the bounded retries are
# exhausted -- otherwise one transient mid-transfer change still
# ends the inspection with no usable evidence, the same failure
# #139 class the retry loop was added for.
assert script.count("size_or_mutability_mismatch") >= 2
assert "if(-not $stable -and $attempt -lt $maxAttempts)" in script
# Reaudit: the normal path must stream through the capped
# downloader. The previous uncapped CopyTo let a file growing
# past the evidence cap mid-download bypass the cap entirely.
assert "$downloaded=Save-BoundedDownload $remotePath $destination" in script
assert "size_probe=$sizeProbe" in script
# Reaudit: LIST evidence gets the same bounded retry. The offline
# inspector's "absent on the console" diagnosis depends on the
# /user/app/ listing, and a single transient LIST failure used to
# record it unavailable with no retry.
assert "while($listAttempt -lt $script:MaxFtpSnapshotAttempts)" in script
assert "if($listAttempt -ge $script:MaxFtpSnapshotAttempts)" in script
# The retry bounds must be defined before first use: Save-Listing
# runs before the snapshot loop, so the constants cannot live
# below it.
list_def = script.index("$script:MaxFtpSnapshotAttempts = 3")
assert list_def < script.index("function Save-Listing")
assert list_def < script.index("foreach($remotePath in $directories)")
# The fallback still reads only the exact remote path, under the same cap,
# and proves stability with two consecutive GETs of that same path.
assert "Save-BoundedDownload $remotePath $destination" in script
assert "$first.sha256 -eq $second.sha256" in script
assert 'size_probe=$sizeProbe' in script
# No substitution: the required installed entry is never satisfied from the
# staged or app.json source PKG; its bytes still come from its own path.
assert '"/user/app/PNEU00001/app.pkg"' in script
assert "Save-RemoteFile" in script

# Inspection #268: required app.pkg still not_collected/FTP550 after #139.
# Immediate retries stayed inside the same GoldHEN FTP refusal window, the
# required GET ran after dozens of optional connections, and a SIZE refused
# after a successful GET discarded the downloaded bytes. Backoff, required
# first with more attempts, after-download SIZE fallback to double-GET, and
# per-attempt diagnostics; the inspector gate itself is unchanged.
assert "$script:MaxRequiredFtpSnapshotAttempts = 5" in script
assert "function Wait-FtpRetry" in script and "Start-Sleep -Seconds" in script
assert script.count("Wait-FtpRetry $attempt") >= 4
assert "Wait-FtpRetry $listAttempt" in script
assert '$sizeProbe="getsize_after_unavailable"' in script
assert "attempt_errors=@($attemptErrors)" in script
assert "attempts=$attempt" in script
# Inspection #273/#275 stayed red after #178: the required GET was only
# first among files -- nine retried LISTs still ran before it, and every
# attempt still opened with a SIZE probe on the documented 550 class.
# The required snapshot must now be the first FTP operation of the run,
# GET-first with stability proven by post-download SIZE or double GET.
required_call = 'Save-RemoteFile "/user/app/PNEU00001/app.pkg" $script:MaxRequiredFtpSnapshotAttempts -GetFirst'
assert required_call in script
assert script.index(required_call) < script.index("foreach($remotePath in $directories)")
assert script.index(required_call) < script.index("$files=@(")
assert "[switch]$GetFirst" in script
assert '$sizeProbe=$(if($GetFirst){"get_first"}else{"getsize"})' in script
assert "if(-not $GetFirst)" in script
assert "attempt ${attempt} stage=${stage}:" in script
# Still exactly one required path entry, never substituted.
assert script.count('"/user/app/PNEU00001/app.pkg"') == 1  # the required-first call only

# RPI fingerprint remains GET-only; no BinLoader payload or mutating HTTP request.
assert '$request.Method="GET"' in script
assert "POST" not in script.upper()
assert "UploadFile" not in script and "DeleteFile" not in script and "Rename" not in script
assert "CONTROL_PLANE_READ_ONLY_COMPLETE" in script
assert not Path(".github/workflows/ps4-bridge-test.yml").exists(), "legacy auto-staging workflow must stay retired"
for number in ("004", "005"):
    qa = Path(f".github/workflows/ps4-base-pkg-qa-{number}.yml").read_text(encoding="utf-8")
    assert f"QA_SKIPPED_PACKAGE_NOT_PRESENT={number}" in qa
    assert "if (-not (Test-Path -LiteralPath $pkg))" in qa
    assert "exit 0" in qa

assert "/data/GoldHEN/plugins.ini.pne-tmp" in script
assert "/data/GoldHEN/plugins.ini.pne-backup" in script
assert "Get-SafeGoldHENConfigSnapshot" in script
assert 'operation="SAFE_CONFIG_GET"' in script
assert "raw_config_preserved=$false" in script
assert "goldhen_config_snapshot=$goldhenConfigSnapshot" in script
assert 'Get-SafeGoldHENConfigSnapshot "/data/GoldHEN/config.ini"' in script
files_section = script.split("$files=@(", 1)[1].split("foreach($remotePath in $files)", 1)[0]
assert "/data/GoldHEN/config.ini" not in files_section, "raw GoldHEN config must not be uploaded"
assert "Remove-Item -LiteralPath $destination -Force" in script
print("PS4 control-plane collector safety and evidence-integrity contract passed")

assert "git rev-parse" not in workflow