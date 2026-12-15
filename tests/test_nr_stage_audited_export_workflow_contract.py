#!/usr/bin/env python3
"""Cleanup contract: privileged/auto-stage workflows stay removed.

PR #219 removed nr-apply-patch (arbitrary patch on the privileged
runner) and the auto-stage workflows that transferred to the PS4
without asking (nr-stage-audited-export, stage-neural-rendering-
hybrid, stage-neural-rendering-patch) -- against Deniz's rule to
ask before every transfer/deploy. This contract replaces the old
nr-stage-audited-export workflow contract: the removed workflows
must not reappear, and the cleanup inventory must stay recorded.
"""
from pathlib import Path

removed = [
    ".github/workflows/nr-apply-patch.yml",
    ".github/workflows/nr-stage-audited-export.yml",
    ".github/workflows/stage-neural-rendering-hybrid.yml",
    ".github/workflows/stage-neural-rendering-patch.yml",
]
for path in removed:
    assert not Path(path).exists(), f"removed workflow reappeared: {path}"

inventory = Path("docs/CLEANUP_WORKFLOWS.md").read_text(encoding="utf-8")
for path in removed:
    assert Path(path).name in inventory, path

print("NR workflow cleanup contract passed")
