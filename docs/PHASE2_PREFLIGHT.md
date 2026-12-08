# Phase 2 preflight (read-only, observe-only)

Phase 1 merged (`ce6919f`). Nothing here installs or activates
anything on the PS4; the plugin remains a diagnostics/capture
scaffold until every gate below is positively established on
hardware and Deniz confirms activation.

## Build path (audited)

- PRX: `make -C platform/ps4/goldhen/plugin` with OpenOrbis
  PS4 Toolchain v0.5.4 (`OO_PS4_TOOLCHAIN`) and GoldHEN_Plugins_SDK
  pinned `bcea3c7ef01dac6d7f9f49ebf9e90fe66d86f5f7` (`GOLDHEN_SDK`).
  Objects: main, plugin_common, telemetry, telemetry_bridge,
  github_client. Output `dist/ps4/ps4_neural_engine.prx`.
  CI cross-compiled a non-empty PRX; console loading on firmware
  14.02 / GoldHEN 2.4b18.14 is unverified.
- The PRX does not yet link the GCN8 host contracts
  (`plugin_runtime_contract`, stage sequence, embedded `.sb`
  registry); wiring them in is a build change that must keep the
  observe-only verdict until a real GNM backend and a qualified
  per-title adapter exist. No backend/adapter is invented here.
- PKG/archive routes and their identity conflicts are documented
  in `docs/PKG_INSTALLER.md` and `docs/GOLDHEN_PLUGIN_ARCHIVE.md`.
  Do not install PKG006 or the same-version PKG015 candidate over
  the installed 01.10 app.

## Checklist (host contract: build_preflight_checklist)

Read-only evidence only; any missing item = observe-only/flip puro.

1. GoldHEN plugin loaded (loader enabled, PRX identity qualified —
   packaged vs installed PRX hash conflict resolved first).
2. Firmware identified on the console (14.02 reported, unverified).
3. Title adapter present for the specific game.
4. Readback + fence + cache coherency qualified for that title.
5. Real GNM compute backend present (does not exist yet).
6. Embedded shaders: 19/19 `.sb` with manifest hashes verified
   (`shader_binaries.cpp.manifest.json`, SHA-256 per blob + GCN).
7. Artifact hashes recorded: PRX, PKG and shader manifest, each a
   full SHA-256 hex from the exact artifact to be used.
8. Deniz confirms install/activation explicitly.

## Block graph note

`NeuralBlockGraph` (71 blocks, DLSS-NR layout) and the stage
sequence (13 stage kernels for the 5 decomposed blocks) are
host-validated structure only; neither has run on hardware.
