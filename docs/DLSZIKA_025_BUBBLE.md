# DLSZIKA experimental 0.25 — bubble/menu overlay rework

Root cause on device (0.24, klog run 49315662666): one coupled
draw wrote 1,400,040 px in 906,329 us on the flip thread under
the state lock (960x1440 alpha-175 menu volatile RMW blend +
bubble, raster/spans built on the flip thread, redraw every
flip). The target recycled ~9x during the draw (partial/
flickering menu, bubble overwritten) and the flip thread
starved (<600 events in ~3900 flips), slowing the game.

0.25 design:

- Bubble first, decoupled: own ~0.5 ms budget, cached opaque
  paired 64-bit writes; menu failure/skip never skips bubble.
- Raster/span caches prebuilt on the input thread
  (`pne_nr_runtime_overlay_prebuild`); flip thread only blits.
  No state lock held during blit (snapshot, unlock, draw,
  relock for diag).
- Freshness: equeue drained to newest event, stale events
  (> half cadence interval) skip the draw, counted as
  `skipped_stale`; `overlay_diag` every 60 flips with
  attempts/drawn/skips/event age/queue depth and split
  `bubble_us/menu_us/raster_us/build_us/blit_us`.
- Deadline/budget (`overlay_budget.h`): calibrated cost
  estimate; menu refused whole (never partial) if it cannot
  finish before target scanout or within the 8 ms overlay
  budget; a measured blown budget disables CPU menu draw for
  the session. Menu requires pending>=2 as a mitigation —
  explicitly not per-target GPU-completion proof. Bubble
  requires pending>=1 with freshness+budget. Panel size
  unchanged (652x950 at 1080p, capped 960x1440 at 2160p);
  budget refusal, not shrinking, protects the frame.
- Temperature: no qualified sensor symbol/path exists in this
  repo/SDK stubs; bubble keeps honest `--` and
  `component_status` logs `temperature_sensor=unqualified`.
- Perf: flip-status probe stops after identity proven (unless
  recording); no `final_printf` in the submit hook (fixed ring
  buffer drained by the input thread); FG/neural/opt-in fopen/
  pixels probe deferred while the menu is open; pad GOT slot
  cache with scan_us/function/suppressed logging and restored
  count on Exit.
- Neural validator: tiles the full reserved DCB slots and
  accepts the driver NOP crossing the written extent only with
  opcode 0x10, low byte 0, landing exactly at the reserved end
  (25/44) with zero body; the pad no longer overwrites the
  driver NOP body; DCB dwords dumped on validation failure.
  PM4 candidate dispatch initiator is the driver value 1,
  diagnostic only; `may_submit` stays 0.
- FG: cadence from submit-hook timestamps/history (64 records),
  same thresholds; `fg_stage` logs plan_blocker,
  cadence_intervals, surface and mode. Product decision:
  Automatic arms own-flip as well as synthesis+substitute, so a
  proven zero-pending window can take the midpoint path; no
  proof/planner gate is relaxed.

Not proven on console until Deniz's screen test: recurring
`bubble_drawn`/`menu_drawn` with `draw_us<8000`, menu instant
and complete, game not slowed, Exit restores input.
