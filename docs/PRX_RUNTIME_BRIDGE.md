# PRX runtime bridge (contracts linked, observe-only prepared)

`platform/ps4/goldhen/plugin/nr_runtime_bridge.{h,cpp}` is the
C ABI seam that links the host contracts into the GoldHEN PRX
build (`platform/ps4/goldhen/plugin/Makefile`): plugin
preflight, neural toggle, per-title render config menu,
framebuffer adapter config, FPS bubble/menu raster (3x5
bitmap-font labels), GNM CS backend, device layer (arena /
fence / submission / blit plans), submit gate, flip pacing +
cost calibration, and the embedded 19-`.sb` registry.
`main.c` resets it fail-closed in `plugin_load` (only "plugin
loaded" is evidenced there), calls `pne_nr_runtime_prepare()`
(parse the 19 register blocks, assess scratch, plan arena +
whole-frame submission; no allocation, no dispatch) and feeds
the evidenced flip-hook metadata (process counter/frequency,
display buffer, submit count, recording) on every flip, which
also records observe-only pacing samples. The verdict is
discarded: behaviour on console is unchanged observe-only /
plain flip until device evidence qualifies arena base, submit
proofs and calibration through the bridge setters. Host test:
`tests/test_nr_runtime_bridge.cpp` (default observe-only;
prepare parses 19 with scratch clear yet submit stays blocked
without device proofs; pacing/calibration/menu/blit plans
fail-closed; neural planning only with all gates + toggle ON
+ multiplier >1x + measured calibration; losing a gate
forces OFF).

## What still blocks the first in-game test (God of War Ragnarök)

1. **PRX identity conflict** (gate 1 of
   `docs/HARDWARE_QUALIFICATION_PLAN.md`): installed GET vs
   LIST vs manifest hashes disagree; nothing may be replaced
   or activated until resolved read-only via the bridge runner.
2. **GNM backend**: register construction, arena/fence/
   submission/blit planning and the hook submit gate are done
   host-side from pinned OpenGNM evidence and linked into the
   PRX observe-only (above). Still unproven on device:
   allocating/mapping the garlic arena, submitting our own
   DCB from inside the flip hook (reentrancy, ordering,
   queue-full), and fence completion. Nothing dispatches
   until those proofs exist.
3. **Title adapter / readback**: render-target identification
   plus GPU->CPU readback + fence + cache coherency qualified
   on God of War Ragnarök, and its profile observed on device
   (`docs/TITLE_PROFILE_GOD_OF_WAR_RAGNAROK.md`). Without a
   staging copy the framebuffer contract has no input.
4. **Input combo**: wired in `main.c` (D-pad Right + Options
   from OpenOrbis `orbis/Pad.h`, plain press, fail-closed
   notification); validate conflict with the title's own
   bindings on device (Options opens menus in-game).
5. **Overlay/menu draw**: bubble + menu rasterize host-side
   into RGBA8 staging with bitmap-font labels, and the DMA
   blit into a linear frame is planned; the plugin still has
   no evidenced draw path into the title frame (only
   `NotifyStatic`), so the blit waits on the stage-8 adapter
   qualifying frame identity/tiling.
6. **Calibration**: pacing recording and the calibration
   qualifier are wired observe-only; scheduler cost per budget
   unit and tile budget must still be measured on the Pro
   (fence-timed samples); zero keeps plain flip.
7. **Activation**: Deniz's explicit confirmation after gates
   1-6, per the qualification plan. No install/activation is
   implied by this bridge.

Order of work: 1 (read-only, runner) -> 4 constants check in
CI -> 2/3/5 evidenced ABI research -> build PRX in CI ->
preflight snapshot -> activation decision. Items 2, 3 and 5
are research-bound, not typing-bound; no date is claimed.
