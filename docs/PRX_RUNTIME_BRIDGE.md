# PRX runtime bridge (host contracts linked, device pieces missing)

`platform/ps4/goldhen/plugin/nr_runtime_bridge.{h,cpp}` is the
C ABI seam that links the host contracts into the GoldHEN PRX
build (`platform/ps4/goldhen/plugin/Makefile`): plugin
preflight, neural toggle, per-title render config menu,
framebuffer adapter config and the FPS bubble overlay model.
`main.c` resets it fail-closed in `plugin_load` (only "plugin
loaded" is evidenced there) and feeds the evidenced flip-hook
metadata (process counter/frequency, display buffer, submit
count, recording) on every flip. The verdict is discarded:
there is no dispatch to run yet, so behaviour on console is
unchanged observe-only/plain flip. Host test:
`tests/test_nr_runtime_bridge.cpp` (default observe-only;
neural planning only with all gates + toggle ON + multiplier
>1x + measured calibration; losing a gate forces OFF).

## What still blocks the first in-game test (God of War Ragnarök)

1. **PRX identity conflict** (gate 1 of
   `docs/HARDWARE_QUALIFICATION_PLAN.md`): installed GET vs
   LIST vs manifest hashes disagree; nothing may be replaced
   or activated until resolved read-only via the bridge runner.
2. **GNM backend**: no evidenced compute submission path
   (descriptor setup for the 19 embedded `.sb`, fence
   semantics, scratch/LDS) from pinned headers. The PRX links
   `-lSceGnmDriver` already, but no repo source evidences the
   compute ABI; inventing it is out of bounds.
3. **Title adapter / readback**: render-target identification
   plus GPU->CPU readback + fence + cache coherency qualified
   on God of War Ragnarök, and its profile observed on device
   (`docs/TITLE_PROFILE_GOD_OF_WAR_RAGNAROK.md`). Without a
   staging copy the framebuffer contract has no input.
4. **Input combo**: the pad read loop exists in `main.c`
   (`scePadReadState`, evidenced chords), but the D-pad Right
   + Options button constants are not evidenced anywhere in
   this repo; confirm them against the pinned OpenOrbis
   `orbis/Pad.h` in the CI toolchain before wiring
   `pne_nr_runtime_combo_sample`, then validate conflict with
   the title's own bindings on device.
5. **Overlay/menu draw**: the plugin has no evidenced draw
   path (only `NotifyStatic` notifications). The FPS bubble
   and config menu are models only until a rasterization path
   (framebuffer write via the adapter, or a qualified GoldHEN
   overlay API) is evidenced.
6. **Calibration**: scheduler cost per budget unit and tile
   budget must be measured on the Pro; zero keeps plain flip.
7. **Activation**: Deniz's explicit confirmation after gates
   1-6, per the qualification plan. No install/activation is
   implied by this bridge.

Order of work: 1 (read-only, runner) -> 4 constants check in
CI -> 2/3/5 evidenced ABI research -> build PRX in CI ->
preflight snapshot -> activation decision. Items 2, 3 and 5
are research-bound, not typing-bound; no date is claimed.
