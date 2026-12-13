#!/usr/bin/env python3
"""Contract for offline inspection of PS4 installed/staged PKG evidence."""
from pathlib import Path

workflow = Path(".github/workflows/ps4-inspect-installed-pkgs.yml").read_text(encoding="utf-8")
script = Path("tools/inspect_ps4_installed_packages.ps1").read_text(encoding="utf-8")
collector = Path("tools/ps4-control-plane-preflight.ps1").read_text(encoding="utf-8")

assert 'workflows: ["PS4 Control Plane Preflight"]' in workflow
assert "types: [completed]" in workflow
assert "run-id: ${{ github.event.workflow_run.id }}" in workflow
assert "name: ps4-control-plane-preflight-${{ github.event.workflow_run.id }}" in workflow
assert "3de6da849b64a8ad0d5ba00dd4e8919934b868b0" in workflow
assert "actions: read" in workflow and "contents: read" in workflow
assert "retention-days: 30" in workflow
assert "Read collector commit from exact evidence manifest" in workflow
assert "ref: ${{ steps.manifest.outputs.collector_commit }}" in workflow
assert "path: NR-src" in workflow
assert "NR-src/tools/inspect_ps4_installed_packages.ps1" in workflow
assert "EXPECTED_COLLECTOR_COMMIT: ${{ steps.manifest.outputs.collector_commit }}" in workflow
assert "EXPECTED_COLLECTOR_COMMIT" in script
assert "Get-ListingEntry" in script and "Get-PluginListingSize" in script
assert "release_manifest_matches_current_prx" in script
assert "current_goldhen_prx_list_get_size_match" in script
assert "plugins_ini_registers_nr_prx" in script
assert "plugins_ini_snapshots" in script
assert "plugins_ini_variants_identical" in script
assert "goldhen_config_snapshot" in script
assert "/data/GoldHEN/plugins.ini.pne-tmp" in script
assert "/data/GoldHEN/plugins.ini.pne-backup" in script
assert "goldhen_prx_snapshots" in script
assert "matches_release_manifest" in script and "matches_installed_app_prx" in script
assert r'$_ -match ("\s" + $escaped + "\z")' in script
assert r"^\S+\s+\d+\s+\S+\s+\S+\s+(\d+)\s+" in script
assert r"(?m)^prx_sha256=([a-fA-F0-9]{64})" in script
assert r"([^\r\n]+)" in script
assert r"(?im)^\s*/data/GoldHEN/plugins/ps4_neural_engine\.prx\s*\z" in script
assert "/data/GoldHEN/plugins/ps4_neural_engine.prx.pne-tmp" in collector
assert "/data/GoldHEN/plugins/ps4_neural_engine.prx.pne-backup" in collector
assert "/data/GoldHEN/plugins/ps4_neural_engine.prx.pne-backup.001" in collector

# This inspector must only consume the preserved artifact; no console/network client is allowed.
for forbidden in ("FtpWebRequest", "HttpWebRequest", "curl.exe", "Invoke-WebRequest", "UploadFile", "DeleteFile", "RenameTo", "POST"):
    assert forbidden not in script, forbidden
assert "control-plane-preflight.json" in script
assert "EXPECTED_PREFLIGHT_RUN_ID" in script
assert "nr.ps4.control-plane-preflight.v3" in script
assert "EXPECTED_PREFLIGHT_RUN_ID: ${{ github.event.workflow_run.id }}" in workflow
assert "Get-EvidenceEntry" in script
assert "dotnet $env:PKGTOOL validate" in script
assert "dotnet $env:PKGTOOL extract" in script
assert "dotnet $env:PKGTOOL sfo read" in script
assert "installed_matches_app_json_source" in script
assert "staged_packages" in script
assert "installed_app_prx_matches_goldhen_prx" in script
assert "size_or_mutability_mismatch" in script
assert "$storageMatch" in script and "storage_type=$storageType" in script
assert "$expectedTitle" in script
assert "not_assumed_to_be_raw_file_sha256" in script
assert 'hardware_validation="not_performed"' in script

# Failure #139: the required-evidence throw must keep failing closed, but
# it must carry the collector verdict and the app-directory listing signal so
# "absent on the console" is distinguishable from "GET failed".
assert 'Required installed package evidence is unavailable: $($target.path) ($detail)' in script
assert "collector_result=$collectorResult" in script
assert "listed_in_app_directory=$listed" in script
assert "collector_result" in script and "collector_error" in script
assert "collector_attempts=" in script and "collector_attempt_errors=" in script
assert 'status="not_collected"' in script
assert '@("ok","size_or_mutability_mismatch","partial")' in script
assert '[pscustomobject]@{path="/user/app/PNEU00001/app.pkg";role="installed_app";required=$true}' in script
# Reaudit: the listing signal must be anchored to a LIST line ending
# with the bare file name. A substring match also reports "true" for
# app.pkg.bak (or any name merely containing app.pkg), hiding that
# the required file is actually absent on the console.
assert r"$_ -match '(^|[\s/])app\.pkg\s*$'" in script
assert '$listingText -match "app\\.pkg"' not in script
# listed=false must be auditable from the detail alone: listing verdict
# and entry names ride along, gate unchanged.
assert "app_listing_result=$listingResult" in script
assert "app_listing_entries=$listingEntries" in script

# The preflight collector provides the exact package and PRX files used by the offline inspector.
for path in (
    "/user/app/PNEU00001/app.pkg",
    "/user/data/pkg/PS4-Neural-Engine-015.pkg",
    "/data/pkg/PS4-Neural-Engine-015.pkg",
    "/data/GoldHEN/plugins/ps4_neural_engine.prx",
):
    assert path in collector
assert "preflight_run_id=$env:GITHUB_RUN_ID" in collector
# Inspection #264: reporter before validation, optional failures recorded.
assert script.index("function Write-FailureReport") < script.index("EVIDENCE_DIR is missing")
for _reason in ("evidence_dir_missing","evidence_manifest_missing","param_sfo_parser_failed"):
    assert f'Fail-Inspection "{_reason}"' in script
assert 'status="evidence_identity_mismatch"' in script
print("Installed/staged package offline inspection contract passed")
