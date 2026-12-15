# DLSZIKA experimental 0.29 — PR #215 merged onto main

PKG 029, APP_VER 01.24 (bumped together; 0.28/PKG 028/
01.23 was claimed by main, and #215 adds features after
it, so reusing 0.28 would rebuild a claimed version).

Base: main 2ed1986 (#205 0.28, #206, #209, #210, #214
launch+screenshot). Branch: feat/nr-4items-adapter-
verify-smoke-pacing (PR #215: adapter gate, verify_deploy,
GNM smoke opt-in, pacing). Not merged, not transferred,
not installed; Deniz authorizes merge and any transfer.

Conflicts resolved preserving both sides:
- tools/automation/nr_cycle.py: verify-deploy AND
  launch/screenshot/convert subcommands, union imports.
- docs/AUTOMATION_PIPELINE.md: 4-items AND launch/
  screenshot sections; stale blockers updated.
- overlay_budget.h / nr_runtime_bridge.cpp /
  test_overlay_budget.cpp: semantic conflict. 0.28 =
  whole cache-ready menu+bubble this flip, estimates/
  pending/deadline/latch diagnostic, opaque degrade, no
  inline-build retry gate, no latch. Item 4 pacing =
  measured frame interval sizes the degrade budget and
  recalibration self-heals a poisoned model. 0.29 keeps
  whole draw (slice-only would regress 0.28) and pacing
  sets the opaque-degrade threshold (half measured
  frame, capped by 16 ms budget/deadline headroom);
  menu_slice_px/est are pacing evidence, budget_blown is
  a recalibration signal only. See docs/NR_4ITEMS.md §4.

Host-proven only (CI on this branch). Device proof --
menu/bubble on screen, adapter_qualified, gnm_smoke,
launch/screenshot, verify_deploy on a real capture --
still pending Deniz; log/host is not screen.
