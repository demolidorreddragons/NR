#!/usr/bin/env python3
"""Contract for the observe-only PRX deploy workflow.

The final LIST-size check is the last gate before the run
reports success, and FTP GET of a registered .prx may return
decrypted bytes, so the check itself is LIST-size only. A
failed final check must actually roll the active path back
to the pre-swap PRX -- throwing while leaving the unverified
new PRX active is not fail-closed -- and the rollback must be
proven against the pre-swap LIST size captured before the
swap. The same proof applies to a failed swap rename, and a
LIST error inside the final check itself must roll back too:
an unprovable new PRX is not left active just because the
check could not run.

plugins.ini is fixed only after the PRX swap is verified, so
a PRX failure can never leave a modified plugins.ini behind.
If the plugins.ini fix itself fails after the swap, the PRX
is rolled back and plugins.ini is restored from its console
backup and proven by SHA-256 against the pre-fix file.
"""
from pathlib import Path

import yaml

workflow_path = Path(".github/workflows/nr-prx-deploy-observeonly.yml")
workflow = workflow_path.read_text(encoding="utf-8")

parsed = yaml.safe_load(workflow)
assert parsed["name"] == "NR PRX deploy (observe-only)"
assert parsed[True] == {"workflow_dispatch": None}
job = parsed["jobs"]["deploy-observeonly"]
assert job["runs-on"] == ["self-hosted", "Windows", "X64", "ps4-lan"]
assert parsed["concurrency"]["group"] == "nr-prx-deploy-observeonly"
assert len(job["steps"]) == 2

assert "runs-on: [self-hosted, Windows, X64, ps4-lan]" in workflow
assert "workflow_dispatch:" in workflow

# Artifact identity is still verified by SHA-256 before any
# console mutation; the stage readback is still hash-checked
# before the swap. No gate is relaxed by the rollback fix.
assert "ARTIFACT_PRX_HASH_MISMATCH" in workflow
assert "STAGE_INTEGRITY_MISMATCH_ACTIVE_PRX_UNTOUCHED" in workflow
assert "BACKUP_RENAME_FAILED_ACTIVE_PRX_UNTOUCHED" in workflow
assert "SWAP_FAILED_AND_ROLLBACK_FAILED_MANUAL_RESTORE_FROM_$backup" in workflow
assert "SWAP_RENAME_FAILED_ROLLED_BACK" in workflow

# The SHA256SUMS PRX entry must be unambiguous: duplicate
# entries used to resolve last-wins with no error.
assert "SHA256SUMS_PRX_ENTRY_AMBIGUOUS" in workflow
assert "$prxEntryCount" in workflow

# Pre-swap LIST size is captured before the swap and the swap
# is refused when it cannot be read: without it a later
# rollback could not be verified.
assert "Get-ListedSize" in workflow
assert "$preSwapListedSize = Get-ListedSize $listing $active" in workflow
assert "PRE_SWAP_LIST_SIZE_UNREADABLE_REFUSING_SWAP" in workflow

# The rollback helper renames the backup back and proves the
# restored size; it distinguishes a proven rollback from a
# failed rename and from an unverifiable one (rename ok, but
# the proving LIST itself errored).
assert "function Invoke-RollbackPrx" in workflow
assert "Invoke-Rename $backup $active" in workflow
assert "$restoredSize -eq $preSwapListedSize" in workflow
assert '"rollback_unverified"' in workflow
assert "SWAP_FAILED_AND_ROLLBACK_UNVERIFIED_MANUAL_RESTORE_FROM_$backup" in workflow

# The final check uses the shared LIST-size parser inside a
# try/catch, so a LIST error in the check itself still rolls
# back instead of propagating with the new PRX active. Every
# failure reason (missing entry, size mismatch, LIST error)
# attempts the rollback and the run still fails either way.
assert "$remoteSize = Get-ListedSize $finalListing $active" in workflow
assert "FINAL_CHECK_FAILED_ATTEMPTING_ROLLBACK" in workflow
assert "FINAL_LIST_FAILED" in workflow
assert "FINAL_LIST_SIZE_MISMATCH" in workflow
assert "FINAL_LIST_ACTIVE_PRX_MISSING_OR_UNREADABLE" in workflow
# The three failure reasons share one rollback report: the
# reason is composed into the throw, so pin the composition
# instead of a literal per-reason message.
assert '"${finalError}_ROLLED_BACK_TO_$backup"' in workflow
assert '"${finalError}_AND_ROLLBACK_FAILED_MANUAL_RESTORE_FROM_$backup"' in workflow
assert '"${finalError}_AND_ROLLBACK_UNVERIFIED_MANUAL_RESTORE_FROM_$backup"' in workflow
final_block = workflow.split("FINAL_CHECK_FAILED_ATTEMPTING_ROLLBACK", 1)[1]
assert "throw" in final_block
# The old throws named a rollback that never ran.
assert "FINAL_LIST_SIZE_MISMATCH_ROLLBACK_FROM_$backup" not in workflow
assert "ACTIVE_PRX_MISSING_IN_FINAL_LIST_ROLLBACK_FROM_$backup" not in workflow
assert "FINAL_LIST_LINE_UNREADABLE" not in workflow

# plugins.ini is fixed only AFTER the PRX swap passes its
# final check, and a failure of that fix rolls the PRX back
# and restores plugins.ini from its console backup, proven by
# SHA-256 against the pre-fix file.
ini_pos = workflow.index("PLUGINS_INI_FIX_NEEDED")
final_pos = workflow.index("FINAL_CHECK_FAILED_ATTEMPTING_ROLLBACK")
swap_pos = workflow.index("SWAP_RENAME_FAILED_ATTEMPTING_ROLLBACK")
success_pos = workflow.index("OBSERVEONLY_DEPLOY_VERIFIED")
assert swap_pos < final_pos < ini_pos < success_pos, (
    "plugins.ini fix must run after the verified PRX swap, "
    "before the success message"
)
assert "function Invoke-RestoreIni" in workflow
assert "PLUGINS_INI_FIX_FAILED_ATTEMPTING_ROLLBACK" in workflow
assert "prx_rollback=$prxRollback ini_restore=$iniRestore" in workflow
assert "Invoke-RollbackPrx" in workflow
assert "$iniChanged = $true" in workflow
assert "if ($iniChanged) { $iniRestore = Invoke-RestoreIni }" in workflow

print("NR PRX deploy (observe-only) contract passed")
