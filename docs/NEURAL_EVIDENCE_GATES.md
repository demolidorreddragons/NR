# Neural evidence gates (exact missing evidence)

Status at main `6bfd061` (merge of PR #129). Nothing here is proven by host tests alone.
Neural dispatch stays gated until every item below is evidenced; do
not relax a gate to make a test or a demo pass.

## What is proven

- Audited packed-v1 container identity: 71 blocks, 153 tensors,
  one stage of 147,683,778 bytes, SHA-256
  `37a293b5b781b9351a8b4b5fbeb2ff68fbd8a84891378950812ff3b99d161116`,
  reference-layout record sizes 153/153, 145 consumed + 8 unread
  ViT `layer3` records (`docs/DLSSNR_310_8_3_LAYOUT_AUDIT.md`).
- `load_packed_model` with `audited_dlssnr_packed_model_options()`
  pins that identity fail-closed and sets
  `audited_export_verified`; `packed_model_verify_audited_export()`
  re-validates counts/layout/full coverage and recomputes the
  stage SHA-256 at the point of use. A generic load only proves a
  manifest is self-consistent and must not feed dispatch.
- Known owner-PC files (read-only inventory, 2026-12-09):
  `models/test/weights.bin` 147,695,410 bytes, SHA-256
  `836f445d06ecd2e59bb9f17b84b91c143396fd76ccda1c9dc7fe81d5edd548f4`;
  `models/test/manifest.json` 82,095 bytes. `weights.bin` is the
  source resource, not the packed stage, and the audited profile
  rejects its size/SHA-256. Size delta is 11,632 bytes =
  5,512 + 153*40; the 40-byte-per-record reading is a hypothesis,
  not evidence of an on-disk record format.

## Missing evidence (blockers, in order)

1. **Real packed export location/content.** The packed-v1
   `manifest.json` + `model/` stage matching the pinned SHA-256 has
   not been located on the owner's PC or run through the C++ loader.
   Whether `models/test/manifest.json` (82,095 bytes) is that
   manifest is unknown; its content has not been read. Needed:
   read-only inventory of candidate manifest (format/totals/stages
   fields only) and stage size/SHA-256, without copying weights
   into this public repo.
2. **Tensor semantics.** Record sizes match the reference layout;
   shapes, dtypes, scale/zero-point, and intra-record offsets are
   not proven per tensor. Needed: decoded-shape table or numeric
   boundary vectors (the audit names 75 reference boundaries).
3. **Upsample semantics.** `block_upsample.comp` is a template/no-op
   and `semantics_complete=false`. Contradictions are enumerated in
   `block_upsample_reference.h`: 22 UPSAMPLE blocks vs 4 manifest
   transitions (48/56/62/66); pixel-shuffle 4c vs evidenced 2c->c;
   no per-block H/W; 1 manifest record vs 8 weight bindings with no
   split offsets/shapes/dtypes; skip binding with no skip tensor;
   NCHW vs NHWC. Needed: real record contents + per-block boundary
   vectors. Until then `block_upsample_reference()` writes nothing.
4. **PS4 loading path.** The host loader uses `std::filesystem`
   and loads the whole 147 MB stage into RAM. On device, the
   PRX now verifies the audited stage without loading it:
   `export_verify_thread` (started at `plugin_load`, not gated
   on toggle/flip/bubble) streams
   `/data/GoldHEN/ps4_neural_engine_packed_stage.bin` in 64 KiB
   chunks (`pne_export_verify_stream`) against the pinned size
   147,683,778 + SHA-256, logging `export_verify begin/done /
   missing / failed` once per load; the flip thread only reads
   the shared verdict for the neural/FG gate. Still unproven:
   garlic-arena placement for weights and the load path from a
   real packed export (no such stage file is on the console yet;
   absent file = export stays unverified, gate names
   `export_unverified`).
5. **GPU execution.** No neural kernel dispatch has run on the
   PS4 Pro; descriptor binding, barriers/fences, tiling, and
   readback for the neural chain are unproven, and the GPU probe
   is still intermittent (`allowed=0` in the 2026-12-10 capture
   from build `8e79b8e`, PR #110; the later build `1f741ae`
   captured `allowed=1`, so the value is capture/build-specific,
   not a standing property of the console).
6. **Presentation.** No neural output has been presented in game;
   display-buffer identity correlation (flip_status) is necessary
   but not sufficient for writing an enhanced frame.

## Rule

Each blocker closes only with the named evidence, recorded with
hashes/run IDs. Synthetic fixtures prove loader/gate behaviour,
never model semantics or hardware execution.

## Pixels/export wiring (host, not device proof)
`frame_capture_evidence` builds coherent two-frame capture evidence
only from a qualified registered surface, proven layout flag,
distinct consecutive buffers/sequences/timestamps and complete
64x64 RGBA8 tile reads; `pixels_export_gate` additionally requires
`audited_export_verified`. This closes the host wiring path for
neural/FG inputs. It does not locate the real packed export, prove
layout/scanout coherency on device, or authorize dispatch/presentation.

Flip-thread write order (device, `main.c`): the pixels probe reads
its pristine 64x64 tile first, the bubble is drawn immediately
after the gate-ready log, and only then do the boundary-vector
read, own-flip prep and neural/FG dispatch evaluation run. The
v15 order drew the bubble last, after that heavy work, so scanout
had already passed the top-left rows when the write landed (the
deformed bubble on device). The raster cache key is the values
the raster actually draws (shown FPS integer, shown whole
degrees), not the raw EMA tenths, which jitter every flip while
the shown digits do not move; `overlay_diag` reports
`raster=%llu` (raster runs) so the cache hit rate is visible in
the klog.

## Export path (v15): making `export_verify done verified=1` reachable

Diagnosis of the v7-v13 state (main `81d78f7`): the verifier itself
was sound on host (streaming 64 KiB chunks, exact size + SHA-256,
peak RSS far below 147 MB, synthetic full-size fixture verified),
but `export_verify` never appeared in any klog for three stacked
reasons, none of which was the hash:

1. **Wrong placement.** Verification ran inside the flip thread, 1 MiB
   per flip, only after the pixels probe / bubble gate was ready -- a
   title that never proves the bubble never started it and never
   logged anything. Fixed by moving it to a dedicated thread started
   at `plugin_load` (`export_verify_thread` in `main.c`), independent
   of toggle, flip registration, pixels probe and bubble gate.
2. **Unobservable even when it ran.** The thread logs its verdict
   exactly once, at load -- but the klog reader
   (`.github/workflows/nr-klog-read.yml`) captures a *live* TCP
   stream starting at capture time, not a replay, so load-time lines
   are never in a capture taken after load. Fixed by storing the
   terminal verdict (state / verified / fed / reason) in shared
   atomics and re-logging it from the flip thread on first sight
   (`export_verify status state=2 verified=%d fed=%llu reason=%s`),
   plus `export_state=%d export_verified=%d` on the per-generation
   `neural_fg_gate` line. The re-log fires on the first processed
   flip after state==2, BEFORE the bubble-gate check: the v15
   placement re-logged only inside the ready-gated dispatch
   block, so on a title whose gate never becomes ready the
   gameplay capture showed `export_unverified` but never the
   reason -- the same silence the re-log was added to fix. A terminal `done verified=0` now always
   carries its reason (`missing` / `short` / `digest_mismatch` /
   `overlong` / `read_error` / `aborted` / `init_failed` /
   `thread_failed`); a thread-creation failure is terminal in shared
   state too, instead of vanishing with the load-time line.
3. **No way to get the stage onto the console.** Nothing located the
   audited stage on the owner's PC, verified it, or transferred it to
   `/data/GoldHEN/ps4_neural_engine_packed_stage.bin`.
   `tools/stage_audited_export.py` (+ workflow
   `nr-stage-audited-export.yml`, manual dispatch on the ps4-lan
   runner) closes that half: locate from a packed-v1 manifest
   (`<dir>/model/<file>`, path/symlink escapes rejected), a direct
   path, or auto-locate under `Desktop/NR` search roots when the
   dispatch inputs are empty (zero/multiple verified stages fail
   closed), verify exact size + streaming SHA-256, then -- only
   with `live=true` -- FTP-upload to a temp name, read back +
   re-hash, and rename onto the device path only on a match. The
   remote listing must prove existence/absence before any upload
   (a failed listing aborts, never overwrites without backup);
   any failure after backup/final rename restores the previous
   file. No-op when the correct stage is already there; dry-run by
   default. Workflow inputs travel via env, never interpolated
   into PowerShell. Only a metadata-only, home-redacted verdict
   JSON is uploaded (also on failure); weights are never copied
   to the repo or to any artifact.

`verified=1` on device still needs all three, in order: (a) a PRX
built from v15 (or later) actually deployed — no PRX built from
v15 or later has a recorded green observe-only deploy yet, so no
klog from such a binary could ever contain an `export_verify`
line; (b) a live staging run that reports
`staged` or `already_present` for the audited pin; (c) a klog capture
running during gameplay after load + toggle ON, so the re-logged
verdict is inside the capture window. Until (a)-(c) are evidenced,
the gate keeps naming `export_unverified` and neural/FG stay gated.

## Boundary-vector host tool (inventory/validate, fail-closed)

`tools/boundary_vectors.py` is the host side of the PNEBV001
ingestion in `platform/ps4/goldhen/plugin/boundary_vectors.h`. It
does not close any blocker above and derives no samples from
weights: the boundary mathematics (blockers 2-3) is not evidenced,
so samples can only come from executing the real ceded model.

```sh
# Candidate manifest on the owner's PC (format/totals/stages only):
python3 tools/boundary_vectors.py probe-manifest <models/test/manifest.json>
# Packed-v1 manifest: generic + audited profile, transition records
# 48/56/62/66 (offset/length/reference size/slice SHA-256/segments);
# weights.bin and other files are sized+hashed only, never copied:
python3 tools/boundary_vectors.py inventory <manifest.json> \
  --weights-bin <models/test/weights.bin>
# Strict PNEBV001 check (mirror of the device parser; pin is still
# all-zero, so a well-formed file reports boundary_vectors_unpinned):
python3 tools/boundary_vectors.py check-vectors <vectors.bin>
# Emit PNEBV001: requires BOTH the audited manifest AND a reference
# dump (schema pne-boundary-reference-dump-v1, documented in the
# tool) of expected/candidate samples from real model execution.
# Without either it fails closed, names the missing evidence and
# creates no output. Emission writes a provenance sidecar
# (<out>.provenance.json) for the separate pinning review; the
# device pin stays zero until that review compiles the SHA-256 in.
python3 tools/boundary_vectors.py generate --manifest <manifest.json> \
  --reference-dump <dump.json> --out <vectors.bin>
```

Remaining concrete blocker for a real vector file: no reference
dump exists yet. Producing one needs, on the owner's PC/runner,
either executing the ceded model (or a reference implementation
proven against it) and capturing expected outputs plus candidate
outputs at blocks 48/56/62/66 with per-block H/W, layout and dtype,
or first evidencing the intra-record tensor semantics so a host
reference can compute them. Until then `generate` refuses and
semantics stays `boundary_vectors_unpinned`.

## Pixels probe v15 (host-proven; device proof still pending on console)

`pixels_probe.h` + `tests/test_pixels_probe.cpp` + wiring in
`platform/ps4/goldhen/plugin/main.c`. Root cause of the v13
silence: the only `pixels_probe` in main.c ran behind
`pne_bubble_gate_ready()` (scanout + identity + layout + GPU
fence), and the v13 klog never showed the bubble gate ready,
so `pixels_probe` never appeared in the log at all. The v15
probe is decoupled from the bubble gate and the GPU fence: it
feeds on every flip event once its own inputs hold
(registration stored, layout qualified, scanout proven, all
in the same generation) and proves two CONSECUTIVE frames --
ring index advances by exactly 1 mod num, inter-event dt in
(0, 100000] us, same generation and layout fingerprint
(format/tiling/width/height/pitch) -- with a bounded 64x64
tile checksum read at each frame's own flip instant
(`pixels_probe cur_ok=1 prev_ok=1 cur_sum=... prev_sum=...
prev_rel=.. cur_rel=.. dt_us=.. gen=..`). The previous
checksum is cached from the previous event, never re-read
(with num==2 the previous buffer may already be the game's
next render target). A pair proven by an earlier event stays
proven only for a currently-valid event: an event that fails
any precondition or surface check drops the pair (and a
generation change clears the stale pair outputs), so
`pixels_ok` never latches true past invalid evidence. A distinct blocker is logged once per
generation (`pixels_probe blocker=...`) instead of silence.
The audited-export stream-verify does NOT start after a
coherent pair: it runs in the dedicated
`export_verify_thread` started at `plugin_load`, independent
of toggle, flip registration, pixels probe and bubble gate
(see "Export path (v15)" above). The direction is the
opposite: `pixels_export_gate` additionally requires
`audited_export_verified`, so a coherent pixels pair alone
never authorizes dispatch/presentation, and export
verification never waits for pixels. No gate was relaxed
and nothing here authorizes dispatch/presentation.
Host proof: `test_pixels_probe` (consecutive pair, exact
FNV-1a tile sums, 64x64 bounds, static-screen tolerance,
skip/dt/generation/layout failures, fail-closed
preconditions, once-per-generation) plus the unchanged
`frame_capture_evidence` RGBA8 host path. Honest limit: the
device checksum reads raw buffer bytes in pitch-linear
order, so for tilingMode 0 it proves readability +
consecutiveness, not a decoded RGBA8 tile; decoded RGBA8
capture is proven host-side only. Device proof requires the
klog line above on the PS4 Pro -- not claimed here.

## FG pending=3 diagnosis (v13, host + wiring, not device proof)

`pending=3` blocked the midpoint in v12 for a narrower reason
than "the queue never drains": every pending sample was
phase-locked to a flip instant, the planner was only evaluated
at that phase, and generated-surface preparation was gated
behind `pending==0` at the event, so the surface could never
exist before a pre-midpoint window. That evidence cannot
distinguish a queue that drains between events from one that
never drains. `fg_pending_diag.h` adds phase-bucketed pending
evidence (event/quarter/midpoint/three-quarter, read-only
`GetFlipStatus` polls between events), decouples surface
preparation (alloc/copy/register, no flip) from pending depth,
and re-runs the unchanged planner+executor decide at the
quarter phase. Submission still requires `pending==0` and
`gpu_pending==0` at the actual submit instant, stable cadence,
qualified distinct surface, opt-in, copy budget and deadline;
nothing is relaxed and no presentation is claimed.

Device log verdicts (`fg_pending_phase verdict=...`):
`fg_pending_phase_coverage_unproven` (sampling-phase bias
unresolved), `fg_pending_zero_window_observed` (queue drains
before the midpoint; phase decision can use it),
`fg_pending_zero_only_outside_window`, or
`fg_pending_never_zero_queue_blocks_midpoint` (exact blocker:
inserting our flip queues behind the game's flips at every
phase; remaining FG paths would be replacing/holding a game
flip or rewriting the repeated scanout frame in place, both
unevidenced and not implemented). Midpoint presentation also
needs `interval/2` on the vsync grid; the grid period is not
evidenced in this repo, so the log reports
`fg_midpoint_vsync_period_unproven` instead of assuming 60 Hz.

## FG v15: block-motion synthesis, cost/deadline, cadence, sampling verdict (host, not device proof)

v13 klog read: `fg_pending_phase coverage_unproven` with
`min_pending=1` (phase buckets) and `own_flip min 1-2`
(flip-event samples). That means the queue was observed
draining from 3 down to 1, never to 0 in any sampled phase
-- and the verdict cannot say whether buckets 1-3 were ever
sampled at all, since `min_pending=1` may be bucket 0 alone.
Midpoint submission still requires `pending==0` and
`gpu_pending==0` at the submit instant; nothing here relaxes
it, and no presentation is claimed.

- `fg_pending_phase_no_inter_event_samples` (v15): bucket 0
  has >= 10 samples but buckets 1-3 have none. That proves
  the inter-event (equeue-timeout wakeup) path never fired
  on device -- a different fact from sparse coverage. If the
  next klog reports it, the fix is a different wakeup
  mechanism (e.g. a dedicated sampling thread), not more
  waiting: the equeue timeout semantics are unevidenced in
  this repo and cannot be assumed.
- Block-motion synthesis: the executor's only synthesis was
  the global-translation `a2r10_synthesize`, while per-block
  motion existed only in the RGBA8 path that never reaches
  the A2R10 generated surface. `a2r10_synthesize_blocks`
  ports the RGBA contract to native 10-bit (per-block
  symmetric SAD, predictor `v = -2 * offset`, deviation
  penalty 0.8, quality gate mean SAD 80.0 = RGBA 20.0 x4,
  per-block fallback to the global blend; single-level
  blocks, no quadtree yet). The executor uses it by default
  (`global_translation` keeps the exact legacy path) and
  reports `A2R10BlockStats` in the outcome.
- Deadline with cost: the executor now requires a
  calibrated `synthesis_cost_us` (0 = uncalibrated, fail
  closed) and `now_us + cost <= generated_present_us`, so a
  generated frame that cannot be ready by its midpoint
  instant falls back to plain flip instead.
- Stable cadence: the executor now requires
  `cadence_intervals >= 30` with jitter within 1/8 of the
  frame interval and <= 2000 us (the own-flip planner's
  bounds). The presentation gate's equal-halves pacing
  proves one pair, not the flip stream; one lucky pair amid
  unstable cadence must not authorize synthesis.
- `main.c` is unchanged in v15-FG: the midpoint decide,
  the `pending==0` requirement and the phase sampling run
  exactly as in v13.

## Own-flip proof chain (v15, host-proven, device proof still open)

`tests/test_own_flip_proof_chain.cpp` drives the whole chain end
to end through the same functions `main.c` calls, in the same
order, with a 30 fps title shape (33,332 us interval): exact-token
opt-in -> 40 stable cadence intervals -> pending evidence
(`min_pending=0`, `max_zero_streak=1`) -> phase verdict
`fg_pending_zero_window_observed` (event samples still pending=3,
queue drains at the quarter phase) -> planner `none` from the real
cadence (midpoint/submit_by checked) -> quarter-phase midpoint
decide `none` (the flip-event decide with pending=3 stays
`own_flip_pending_flips`) -> exactly one submit, recorded only
because decide closed with `none` (a second decide is
`own_flip_already_attempted`) -> generated present observed exactly
at the midpoint -> game fallback observed one interval later ->
assembled v9 proof `none`, `pne_own_flip_proven==1`. The negative
controls prove the fail-closed side: gpu pending, missing opt-in /
surface, advanced current, unmeasured copy, missed deadline and
failed status each block the decide and record no submit; a
VSYNC-paced present (next vblank) fails `own_flip_pacing_invalid`
honestly; generation change, present timeout (>3 intervals) and a
failed flip result latch with no proof. No gate is relaxed:
submission still needs pending==0 AND gpu_pending==0 at the submit
instant, stable cadence, qualified distinct surface, opt-in, copy
budget and deadline.

Device status (klog v13): `own_flip_pending min_pending=1-2`,
`max_zero_streak=0` at every sampled phase, i.e. the queue has
never been observed drained on the console, so the v15 chain has
not executed there and `own_flip_not_executed` is still the honest
device verdict. The chain closes on device the first time a
quarter-phase sample reports pending==0/gpu_pending==0 with the
opt-in file present; the log lines that prove it are, in order,
`fg_pending_phase verdict=fg_pending_zero_window_observed`,
`fg_midpoint decide blocker=none` (or `own_flip decide
blocker=none`), `own_flip_submit result=0`, `own_flip_observe
state=2 blocker=own_flip_awaiting_fallback`, then `own_flip_observe
state=3 blocker=none`. If the phase verdict instead stays
`fg_pending_never_zero_queue_blocks_midpoint`, the exact blocker
is the queue, not the planner, and no flip is attempted.

Wiring change in this version (`main.c`, flip-event thread): the
overlay-off early `continue` moved to after
`pne_own_flip_exec_observe`, so a toggle-off between submit and
present can no longer consume the generated-present/fallback
events without feeding observe and strand the one-shot executor
in SUBMITTED. Snapshot/status/pending/observe above it are
read-only and still run while off; only drawing/gating stop. This
is a host-unverifiable thread-ordering change (PS4-only file):
it needs the PRX build + a device run, and no deploy is part of
this front.

## FG synthesis wiring (host-proven, OFF by default, not device proof)

Before this change `main.c` never called
`frame_generator_executor_execute` / `a2r10_synthesize_blocks`:
the own-flip attempt only submitted a raw byte copy of the
displayed buffer. That copy is the own-flip/pacing proof frame,
but it is not a generated frame, and the synthesis executor was
not even linked into the PRX.

Wiring now: `own_flip_attempt_submit` calls
`pne_nr_runtime_fg_synthesize` (bridge) before refreshing the
generated surface; the bridge runs `fg_synthesis_gate.h` first
and only then `frame_generator_executor_execute` ->
`a2r10_synthesize_blocks` into the owned generated surface.
`frame_generator_presentation.o` and
`frame_generator_executor.o` are linked into the PRX. The submit
log now names the content (`content=raw_copy|fg_synthesis`) and
every attempt logs `fg_synthesis blocker=... synthesized=...
may_present_generated=... ...`. The substitute arm (below) also
calls the bridge, in substitute mode, once its stage-1 proof
has closed: `fg_synthesis_substitute blocker=...`.

Fail-closed, unchanged invariants:

- Synthesis has its own exact-token opt-in file
  (`/data/GoldHEN/ps4_neural_engine_fg_synthesis.txt`,
  `fg_synthesis_opt_in=1`), absent by default. Default behavior
  is byte-for-byte the previous raw-copy proof path. With the
  synthesis opt-in ON and synthesis blocked, the attempt aborts
  and latches with the named blocker: a raw copy is never
  presented as a generated frame.
- `may_present_generated` is propagated from the executor
  verdict: true only in substitute mode with complete evidence
  (opt-in, executed stage-1 substitution proof, coherent pair,
  qualified surface, pacing, fallback) and a successful
  synthesis. Midpoint mode and every blocked input keep it
  false; synthesis writes only the owned generated surface.
  The arm log prints it from the closed-proof predicate, so
  it is 0 at arm/submit/present and rises only on the DONE
  proof over synthesized content; the midpoint
  `own_flip_submit` log prints `may_present_generated=0`
  for raw-copy and synthesized content alike.
- Generated means the exact 500/500 midpoint interpolation
  of the pair: the presentation gate blocks every other
  weight split (`fg_decision_blocked`), so 1000/0 or 0/1000
  -- a byte copy of one real frame -- and near-copies such
  as 999/1 can never synthesize, count, or present as
  generated. The blend primitives still accept other
  weights; "generated" is decided at the gate.
- FPS honesty: the bubble FPS derives from game submit
  intervals only (game-range indices in the submit hook);
  own-flip and substitute generated/raw-copy presents are
  consumed by their observers and never feed cadence or
  the FPS counter, so a proof frame cannot inflate FPS.
- `pending==0` and `gpu_pending==0` at the submit instant remain
  the planner/executor-decide requirements, untouched.
- No proof is fabricated in `main.c`: identity/layout, coherent
  two-frame capture, FG decision, pacing/fallback proofs and the
  console synthesis cost cross as 0 today, so the gate names the
  first missing proof (`fg_synthesis_tiled_surface_unproven` on
  the evidenced tiled 3840x2160 surface, before any pixel read).
- Stage/cost status always logs once per generation and on
  every verdict change, opt-ins on or off: `fg_stage
  stage1=<unproven|proven_raw_copy_only> stage2=<blocker|proven>
  substitute_opt_in= synthesis_opt_in= cost_us=0
  cost_blocker=fg_synthesis_cost_unproven interval_us=
  budget_us=<interval/2> pixels= tiling=
  may_present_generated=`. Stage 1 is the executed raw-copy
  substitution proof only; stage 2 names the first missing
  proof in order (`fg_substitute_opt_in_missing`,
  `fg_stage2_waiting_stage1_proof`,
  `fg_synthesis_opt_in_missing`, then the synthesis gate
  blocker). A console-measured cost over the half-interval
  budget blocks as `fg_synthesis_cost_over_budget`, distinct
  from an uncalibrated cost and from a missed deadline.

Host synthesis cost after the integer/coarse-to-fine
optimization (2026-12-12, gradient pair, -O2, shared AMD EPYC
VM, numbers vary with host contention; host numbers only, never
fed in as a console cost): block synthesis ~10 ms at 1920x1080
and ~39 ms at 3840x2160 with an exact predictor (was ~44 ms /
~182 ms), ~15 ms / ~67 ms with a wrong predictor (was ~262 ms /
~1122 ms). Inside a 16.7 ms budget at 1080p on this host, over
it at 4K, and the console CPU is weaker: the console-measured
cost gate still decides, and 0 still blocks. The synthesis is
also logical
row-major while the device surface is tiled (tilingMode 0), so
block matching on raw storage would sample scrambled neighbours.

Exactly what must be measured/proven on device before the opt-in
can close, in order:

1. Presentation proof closed on device for the mode in use:
   midpoint own-flip + pacing + fallback (queue never observed
   at pending==0), or the substitute stage-1 raw-copy proof
   (queue order + half-interval pacing + real flip behind).
2. Scanout identity + base/Neo layout proven for the same
   registration generation, and a coherent two-consecutive-frame
   capture (distinct buffers, consecutive sequences) -- the
   pixels probe's 64x64 tile checksum is not a full-frame
   coherent capture.
3. A de-tile/re-tile path (or GPU dispatch) proven against the
   layout, so synthesis samples logical neighbours; or a title
   surface that is genuinely linear A2R10.
4. Synthesis cost measured on the console at the title geometry
   (a no-present calibration run behind the opt-in, timing via
   `measured_synthesis_us`), fitting `now + cost <= submit_by`
   with margin; the CPU numbers above say this almost certainly
   requires the GPU path, not a calibration tweak.
5. An authorized FG decision for the pair
   (`frame_generator_evaluate` fed with real motion/pacing
   evidence), replacing the honest 0 `main.c` passes today.

Host tests: `test_nr_runtime_bridge` covers default-off, tiled,
uncalibrated-cost, identity/pixels/decision/own-flip/previous
blockers, executor refusal of a non-consecutive pair, complete-
evidence midpoint synthesis (`may_present_generated=0`),
substitute-mode synthesis with complete stage-1 proof
(`may_present_generated=1`) and its opt-in/proof blockers, and
replay refusal -- surface untouched on every blocked path. `main.c` itself is PS4-only and
host-unverifiable; it needs the PRX build + a device run, and no
deploy is part of this front.

## FG substitute-next-flip presentation (host-proven, OFF by default, not device proof)

Device state: the flip queue never drains
(`fg_pending_never_zero_queue_blocks_midpoint`, `min_pending=1`,
`max_zero_streak=0`), so inserting an own flip at the midpoint
always queues behind the game's flips. The midpoint planner's
`pending==0` requirement is unchanged and not relaxed.

New path (`fg_substitute_flip.h`, wired in `main.c`): the
generated surface takes the queue slot of the game's next flip.
The `sceGnmSubmitAndFlipCommandBuffers` hook passes the
generated index in place of the game's `displayBufferIndex`
(the game's command buffers still execute first), then queues
the game's real index immediately behind it with
`sceVideoOutSubmitFlip`. Queue order is generated -> real
regardless of depth; the generated frame presents in the slot
the real frame would have taken and the real frame one vsync
later (constant half-interval delay). The host presentation
contract gains a matching `substitute_next_flip` mode:
`may_present_generated` is no longer structural, but is true
only with zero blockers (complete evidence + explicit opt-in +
executed substitution proof); midpoint mode still never
authorizes, and the synthesis executor propagates the gate
verdict only on synthesis success, with synthesis required to
finish by the arm deadline in substitute mode.

Fail-closed, unchanged invariants:

- Own exact-token opt-in file
  (`/data/GoldHEN/ps4_neural_engine_fg_substitute.txt`,
  `fg_substitute_flip_opt_in=1`), absent by default, separate
  from the own-flip and FG-synthesis opt-ins. Default behavior
  is the exact previous passthrough (one atomic load in the
  hook, plus one atomic submit-sequence increment). One
  substitution attempt per stage per load (stage 1 raw-copy
  proof, then stage 2 synthesized content after that proof
  closes in the same load/generation); any hook mismatch
  (handle/index/flip mode/expiry/submit sequence) passes the
  game's flip through untouched and latches.
- Arming requires SubmitFlip resolved, >=30 stable cadence
  intervals, queue-never-zero evidence (>=30 pending samples,
  `min_pending>=1`, no zero streak, full phase coverage with a
  never-zero verdict -- flip-instant samples alone are phase
  bias -- and consistent max/current pending depth), a
  qualified owned surface outside the game range, a measured
  content-refresh copy inside half the interval, interval
  >=25 ms, vsync class when a display period is evidenced
  (synthesized stage: period class or the prior proof's
  observed pacing), and a fresh content pair identity:
  gen(N-2,N-1) for submit N (`fg_pipeline.h`, one-frame-delayed
  interpolation -- display order ..., N-2, N-1, gen(N-2,N-1),
  N; not a midpoint between N-1 and N).
- Content honesty: stage 1 is the raw-copy proof frame
  (`content=raw_copy_proof`, `may_present_generated=0`), which
  may arm with the synthesis opt-in on so both opt-ins together
  can still produce the prior proof. Stage 2 arms only
  actually synthesized content (`content=fg_synthesis`) after
  that proof, through the bridge in substitute mode; a blocked
  synthesis logs its exact blocker once and no raw copy is
  armed as generated. On device today the synthesis gate still
  blocks (tiled surface, identity/layout/coherent capture/FG
  decision/console cost all unproven, crossing as 0).
- Proof is observed flip events only: generated present, then
  the substituted real index as the very next present, spaced
  half an interval +-1/8 (the host pacing gate uses the same
  1/8 tolerance, not exact microseconds). A failed real flip
  behind the generated one is retried as a plain flip (bounded,
  3 attempts, logged `fg_substitute real_retry ...`) instead of
  dropping the real frame; only exhausting retries latches
  `fg_substitute_real_flip_failed`.

Host synthesis cost is in the FG synthesis section above
(~10 ms / ~39 ms block at 1080p/4K exact-predictor after the
optimization). That is a host number on a stronger CPU; the
console cost gate, tiled-surface block and coherent-capture
proof still decide on device, and CPU synthesis at 4K remains
over a 16.7 ms budget even on this host.

Exactly what must be proven on device, in order:

1. One opted-in substitution: `fg_substitute armed` ->
   `fg_substitute_submit generated_result=0 real_result=0` ->
   `fg_substitute_observe` PRESENTED then DONE with
   `blocker=none` (queue order + half-interval pacing), no
   flicker, game continues normally after the real present.
2. Only then: stage-2 synthesized content into the generated
   surface (identity/layout, coherent capture of the queued
   N-1 frame, de-tile or GPU dispatch, console-measured cost
   fitting the arm deadline), armed as gen(N-2,N-1) at submit
   N, after which `may_present_generated=1` is reachable and
   must be observed in `fg_substitute_observe` DONE.
3. Repeated substitution pacing over minutes, including
   cadence/queue behavior of the title under the constant
   half-interval delay, before any default-on claim. The
   host path for this now exists (stage 3 in
   `fg_substitute_flip.h`): only a closed synthesized DONE
   proof earns continuous re-arm, every arm re-judged
   against the full evidence (opt-in, cadence, phase
   never-zero, pending depth, surface, copy budget, fresh
   gen(N-2,N-1) pair), raw content never re-arms in the
   same generation, a DONE whose pacing/record never
   closed re-arms nothing, and each closed presentation
   (`proven_presentations`) refunds the caller's bounded
   synthesis-attempt budget. Host-proven only; no device
   presentation exists yet, so stage 3 is unreachable on
   console until steps 1-2 close there.

Root cause fixed after the a600648 klog (queue never zero,
`may_present_generated=0`, opt-ins off): FG evaluation was
unreachable on that title, not merely gated. The substitute
arm, surface preparation, FG opt-in reads and `fg_stage` log
ran only after the bubble gate was ready and the DLSZIKA
export verification had finished, so with the bubble
unproven (`scanout_timing_unproven`) FG never evaluated and
named no blocker. FG now evaluates behind its own opt-ins
independent of the bubble/overlay gate and the neural export
verdict (`pne_fg_evaluation_allowed`); only the boundary
load and neural dispatch still wait for export. The bubble
draw itself is unchanged and still requires its gate.

The console-cost gate was also circular: synthesis required a
console-measured cost that only synthesis could measure. After
the stage-1 proof, behind both opt-ins, one no-present
calibration now runs the real 500/500 block synthesis into the
owned surface, discards the content (`presented=0`,
`may_present_generated=0`, never armed) and logs
`fg_cost_calibration ... measured_us=... budget_us=...
cost_blocker=...`.

Deep FG presentation fixes after that root cause (same PR
front, host-proven, no device claim):

- **Pair identity**: the synthesis/arm pair is the last two
  *submitted* real frames from hook submit history
  (`fg_submit_history.h`), not `currentBuffer`/`rel+1` ring
  arithmetic labelled with submit sequences -- with pending
  depth that mislabelled the pair by exactly the queue depth.
  Gap/failed submit/handle/generation/stale pair blocks by
  name (`fg_submit_history_*`, logged as `pair=` in
  `fg_stage`). Presentation indices are judged against the
  absolute registration range `[game_start, +count)`, not an
  assumed start 0.
- **Opt-ins**: exact-token files are re-read while off (at
  most 1/s, latched once on), so creating them after plugin
  load takes effect; `fg_stage` logs once per generation
  even with no opt-in and an unready bubble, naming
  `fg_substitute_opt_in_missing` instead of silence.
- **Queue**: an arm that misses its exact submit (submit
  phase races present phase, game flip untouched) re-arms a
  bounded number of times instead of latching the stage
  proof away; identity mismatches still latch. The generated
  present timeout scales with pending depth at arm time.
  Gate-blocked synthesis/calibration attempts retry on a
  later pair (bounded) instead of burning stage 2 per load.
- **Layout + synthesis**: base/Neo layout evidence is scored
  behind identity+scanout proof without the bubble gate
  (`pne_nr_runtime_fg_layout_probe`, streak-locked for the
  exact surface). With layout proven, tiled synthesis runs
  de-tile -> 500/500 block synthesis -> re-tile through the
  same layout offsets the bubble draws through
  (`display_detile_frame`/`display_retile_frame`, roundtrip
  host-tested); calibration times that exact path, so its
  cost feeds the gate on tiled storage too. Without layout
  proof tiled still blocks
  `fg_synthesis_tiled_surface_unproven` before any pixel read.
- **Decision**: `decision_authorized` is no longer a permanent
  0. It is computed from held evidence only -- menu FG mode
  not Off, both opt-ins, stable cadence, calibrated cost in
  budget, calibration block-match ratio at/above the x2/auto
  confidence floor (`pne_fg_decision_blocker`, logged as
  `decision=` in `fg_stage`).
- **Queued-pair coherence**: `pixels_coherent` is no longer
  a hardcoded 0 (a dead gate no evidence could set). It is
  proven per synthesis attempt by `fg_pair_coherence.h`:
  submit-history pair identity, presented-pair pixels probe
  coherent in the same generation, `numGpuFlipPending==0`
  (GPU processed every submitted flip, so the pair's
  rendering completed -- the same evidence the own-flip
  submit instant requires), `numFlipPending>=2` (both pair
  buffers still queued, neither presenting nor a render
  target), three distinct surfaces, and five sampled tile
  checksums per buffer readable before synthesis and
  byte-identical after it (any change discards the content
  unarmed as `fg_synthesis_pair_changed_during_synthesis`
  without burning an attempt). `fg_stage` logs
  `pixels_coherent= coherence= pending= gpu_pending=`; any
  missing piece keeps `pixels_coherent=0` with the exact
  `fg_pair_coherence_*` blocker and synthesis still blocks
  `fg_synthesis_pixels_unproven`. This is host-proven logic
  only: whether a title's queue ever shows pending>=2 with
  gpu_pending=0 at the synthesis instant is a device fact
  the next capture must show. CPU cost at 3840x2160
  (de-tile + synthesis + re-tile) is expected over the
  half-interval budget; calibration measures it on console
  instead of assuming either way.

Exact device run for stage 1 (no deploy is part of this
front; Deniz approves transfer first): create
`/data/GoldHEN/ps4_neural_engine_fg_substitute.txt` containing
exactly `fg_substitute_flip_opt_in=1` (for stage 2 also
`/data/GoldHEN/ps4_neural_engine_fg_synthesis.txt` containing
exactly `fg_synthesis_opt_in=1`), toggle Up+Cross in a
>=25 ms-interval title, and capture klog for
`fg_substitute_opt_in=1`, `fg_pending_phase
verdict=fg_pending_never_zero_queue_blocks_midpoint`,
`own_flip_surface prepared ... blocker=none`,
`fg_substitute armed ... content=raw_copy_proof
may_present_generated=0`, `fg_substitute_submit
generated_result=0 real_result=0`,
`fg_substitute_observe ... blocker=none` (DONE), then
`fg_cost_calibration ... presented=0` and `fg_stage
stage1=proven_raw_copy_only stage2=<exact blocker>`.

Host tests: `test_fg_substitute_flip` (opt-in parsing, every
arm blocker including phase/depth/vsync/sequence/freshness,
hook passthrough, bounded arm-race re-arm vs identity latch,
depth-scaled present timeout, real-flip retry, stage-2
re-arm, proof/pacing/queue-order/timeouts, midpoint
`pending==0` regression), `test_fg_submit_history` (pair
identity, nonzero start, gap/failed/stale),
`test_fg_pair_coherence` (queued-pair proof, every named
blocker, tile origins, checksum stability), `test_fg_pipeline`
(temporal order, stale/gap/generation reset), substitute-mode,
pacing-tolerance and nonzero-start cases in
`test_frame_generator_presentation`, de-tile/re-tile roundtrip
in `test_display_overlay`, and tiled complete-evidence
synthesis/calibration, layout evidence, decision and opt-in
re-read cases in `test_nr_runtime_bridge`.
`main.c` itself is PS4-only; it needs the PRX build + a device
run, and no deploy is part of this front. Opt-ins remain OFF by
default: no default-on without device proof.
