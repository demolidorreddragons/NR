# Adaptive super-resolution for NR on PS4 Pro — design

Date: 2026-12-08. Status: design (incl. GoldHEN layered variant) +
host contracts implemented (`adaptive_sr_prediction.{h,cpp}` frame
prediction/correction, `adaptive_sr_scheduler.{h,cpp}` tile
scheduling, `adaptive_sr_draw_importance.{h,cpp}` draw-metadata
importance heuristic, host tests for all three). Nothing here runs
on the console yet; no PS4 validation is claimed.

## Core loop: predict, precompute, apply at the right instant

This is the heart of the project, not an accessory: **predict the
next frame and its regions, precompute/cache the predicted tiles
ahead of time, and apply neural rendering at the right instant
before the flip** — with correction when the prediction is wrong.
Everything else (tile size, scales, cache format, budgets) serves
this loop:

```
frame N-2, N-1 observed (GoldHEN flip hook: timing, draws, bounds)
        |
        v
PREDICT frame N: camera motion from flip/draw history ->
  which regions will be visible / entering / detailed / moving
        |
        v
PRECOMPUTE ahead: schedule predicted tiles into the temporal
  cache during frame N-1's headroom, highest importance first
        |
        v
frame N arrives -> RECONCILE prediction vs actual draws/frame
  hit:  precomputed tiles are ready, apply immediately
  miss: corrected tiles get the remaining budget; rest fall back
        |
        v
APPLY at the right instant: composite enhanced tiles into the
  output and present before the flip deadline — never stall it
        |
        v
history update (flip timing, draw bounds, prediction error)
  -> feeds the next prediction; error adapts confidence/horizon
```

Why prediction is the core: neural rendering of a whole frame
does not fit in the instant before one flip on GCN8, but the work
for frame N does not have to happen during frame N. Predicting
where the camera and the important regions are going lets NR
spread that work over earlier headroom and cache it, so at flip
time the expensive part is already done. Prediction quality —
not raw throughput alone — decides how much of each frame can be
enhanced at high scale without dropping the game's frame rate.

## Source idea and what transfers

Sony patent publication US 2026/0388001 A1 describes adaptive
super-resolution: enhance only the parts of objects that are visible
or about to become visible given camera position/motion, work on
small sub-units of models/textures instead of the whole scene, chain
scale models (4x + 4x = 16x, 4x + 2x = 8x), cache results, and pick
the model per scene and available processing budget.

What transfers to NR is the *scheduling* idea, not the asset access:

| Patent element | NR on PS4 Pro |
|---|---|
| Visible / soon-visible sub-units | Tiles of the captured framebuffer, scored by visibility prediction, detail, motion |
| Model/texture sub-units | Not reachable: a framebuffer-level plugin has no access to a closed game's meshes, textures, or render pipeline |
| Chained scales 4x+4x=16x | Possible per tile wherever the measured frame headroom affords it; full-frame 16x in one frame is bounded by GCN8 throughput, not by an artificial resource cap |
| Result cache | Temporal tile cache keyed by content hash, sized generously from the memory the title leaves available; reuse when the tile is unchanged |
| Model choice per scene/budget | Scheduler picks scale per tile to spend the title's measured frame headroom on maximum quality/coverage, downgrading scale before skipping tiles |
| Fallback | Unenhanced tiles use bilinear/temporal reuse; the frame never stalls waiting for SR |

## Hardware reality: PS4 Pro (Neo / GFX8)

- GPU: 36 CU GCN (Polaris-class), ~911 MHz, ~4.2 TFLOPS FP32,
  double-rate FP16 (~8.4 TFLOPS), no tensor cores, no matrix units.
- Memory: 8 GB GDDR5, ~218 GB/s shared with the game.
- The game is already using much of the GPU. NR is a post-process
  sharing the same frame budget (16.7 ms at 60 fps, 33.3 ms at
  30 fps). The design goal is the complete form of the idea: use
  the Pro's resources — GPU headroom, GDDR5, CPU workers — to
  enhance as much of the frame as possible at the highest scale
  that fits the title's measured headroom without dropping its
  frame rate, amortizing the rest over time through the cache.
  There is no low-CPU/low-RAM restriction. Full-frame neural 4K at
  120 fps remains a hardware-throughput limit, not a policy choice.
- Realistic envelope: 1080p-class input, output up to 1440p/4K
  presentation, per-tile scales chosen by importance and headroom
  (x2/x4 broadly, x8/x16 wherever they genuinely fit — important
  regions first, wider in menus/cutscenes/photo mode and in titles
  with large slack).
- Checkerboard rendering on Pro already exploits temporal reuse;
  NR's cache must not fight it — tiles that alternate checkerboard
  phase will hash-miss every other frame unless the hash ignores
  phase or the cache keeps both phases.

## Architecture: prediction-first pipeline

```
OBSERVE (every flip, GoldHEN hook)
  flip timestamp + display buffer index, DCB/CCB addresses/sizes,
  draw bounds/texture/HUD metadata when parsing lands,
  frame-diff registration -> camera position estimate
        |
        v
PREDICT (adaptive_sr_prediction, host contract)
  camera velocity/acceleration from flip history + scene-cut gate
  -> next frame's per-tile visibility/detail/motion, entering-edge
     strip marked soon-visible with no cache credit
  confidence from motion consistency; zero confidence = no guess
        |
        v
PRECOMPUTE / CACHE AHEAD (adaptive_sr_scheduler)
  predicted tiles scheduled by importance into the temporal cache
  during current-frame headroom; chained scales where they fit;
  cache-valid tiles reused free
        |
        v
RECONCILE + CORRECT (when the actual frame/draws are known)
  prediction error per tile; undervalued tiles rescheduled from
  actual scores with the remaining budget, stale cache dropped;
  scene cut / large error = distrust precompute wholesale
        |
        v
APPLY BEFORE THE FLIP (deadline-driven)
  stage-kernel dispatch for corrected tiles only, composite
  precomputed + corrected + fallback tiles, present on time;
  missing the deadline degrades quality, never the flip
        |
        v
LEARN: record prediction error, cache hit rate, deadline margin
  -> adapt confidence, horizon, and next frame's budget split
```

### Prediction in detail

- Inputs: flip timestamps and display-buffer rotation from the
  GoldHEN hook; per-draw screen bounds/texture/HUD hints from
  command-buffer observation (layer 2 below); frame-diff
  registration for camera translation when draw data is absent.
  No engine camera/motion vectors exist — motion is estimated,
  and the estimate carries a confidence.
- Model: constant-acceleration extrapolation of camera motion one
  frame ahead (`estimate_camera_motion`, `predict_next_frame_tiles`),
  resampling current tile scores from where content will have
  moved to; the entering edge strip (direction of camera motion)
  is predicted soon-visible, detail extrapolated from the visible
  edge, `cache_valid=false` so precompute creates it before it is
  on screen. Longer horizons (2-3 frames, for chained x8/x16
  precompute) reuse the same model with decaying confidence.
- Gates: scene cut, broken flip timing, or violent acceleration
  collapse confidence to zero — no precompute is scheduled from a
  guess, and the frame falls back to same-frame scheduling.
- The prediction also forecasts *timing*: expected next-flip
  instant from flip history sets the precompute deadline and the
  apply-by instant, so work is paced to the title's real rhythm
  (30/60 fps, variable pacing) instead of a fixed clock.

### Precompute and cache ahead

- Predicted tiles are enhanced during earlier headroom and stored
  in the temporal cache keyed by tile + content hash + scale +
  checkerboard phase. Entering-edge and high-importance tiles go
  first; chained x8/x16, too expensive for the flip instant, are
  exactly what precompute makes possible.
- Cache is sized generously (full frames, multi-frame history —
  see resource sizing); a bigger cache is a longer prediction
  horizon and more hits, which is quality bought with GDDR5.
- Speculative work is cancellable: if a newer prediction
  supersedes a queued tile, the stale job is dropped before it
  spends GPU time.

### Apply at the right instant, correct on miss

- At the actual frame, `reconcile_prediction` compares predicted
  vs actual tile importance. Hits apply from cache immediately.
  Misses (actual importance above prediction by more than the
  threshold) are rescheduled from actual scores with the
  remaining frame budget and no stale cache credit; everything
  else falls back to bilinear/temporal reuse. The flip deadline
  is absolute: quality degrades, the present never stalls.
- Prediction error is recorded per frame and feeds back: rising
  error lowers confidence/horizon and shifts budget from
  precompute to same-frame correction; falling error does the
  opposite. This adaptation is part of the design, not tuning
  folklore.

### Tiles and mask

- Tile size: 64x64 input pixels as the default unit (1080p = 30x17 =
  510 tiles, inside the scheduler's 4,096 cap with room for 4K
  input). 32x32 doubles scheduling overhead; 128x128 wastes frame
  budget on unimportant area. Tile size is a tuning knob, not ABI.
- Importance = visibility x (0.35 + 0.65 x detail) x (1 - 0.6 x
  motion), clamped to [0,1] (`sr_tile_importance`). High motion
  discounts importance: detail is hidden and temporal reuse breaks.
- Visibility prediction without engine data is approximate, which
  is why it carries confidence and a correction step (above):
  entering-edge tiles in the direction of camera motion are
  predicted soon-visible; everything already on screen starts at
  visibility 1. Draw-bounds history from GoldHEN observation is
  what strengthens this beyond frame-diff guessing.

### Frame budget and scale selection

- The scheduler takes a budget in abstract units derived from the
  title's measured frame headroom and never exceeds it — that is
  what protects the game's frame rate while still spending all
  available headroom on quality. Costs: x2=1, x4=4, x8=8 (4x pass
  + 2x on the enlarged tile), x16=20 (4x + 4x on enlarged area).
  These are placeholders to calibrate against measured GCN8 stage
  timings on hardware; they are not frame-time claims.
- Policy per frame: `max_scale` and `budget` come from measured
  headroom and scene state (e.g. menus/photo mode and titles with
  large slack: x16 broadly; fast gameplay at the frame limit:
  whatever the headroom affords, most important tiles first;
  cutscene: in between). Quality is maximized within the frame,
  not minimized to save resources.
- Downgrade-before-skip: a tile that cannot afford x4 gets x2
  instead of nothing, so coverage degrades smoothly instead of
  producing a hard enhanced/unenhanced boundary. A feathered blend
  at tile borders is still required in the composite pass.

### Temporal cache

- Key: tile index + content hash (luma-based, phase-aware for
  checkerboard). Value: enhanced tile + scale used + age in frames.
- Hit = free reuse, no budget spent. Miss or stale age = reschedule.
- Invalidation on scene cuts (global frame-diff spike flushes the
  cache) and on resolution/scale policy change.
- Memory sizing: keep full enhanced frames and a multi-frame
  history (both checkerboard phases, several ages/scales) whenever
  the memory the title leaves available allows it — one 4K RGBA8
  frame is ~32 MiB, so even many history frames are a deliberate,
  quality-buying use of the Pro's 8 GB GDDR5, sized per title from
  measured availability rather than a fixed small cap. Buffers are
  allocated once and reused for stability and to avoid allocation
  jitter in the frame path, not to economize.

### Fallback

- Budget exhausted, tile unimportant, or scheduler error: bilinear
  upscale of the input tile (or previous output tile when motion is
  near zero). The frame always completes; SR quality is what varies.

### Framebuffer adapter contract (host, Fase 3)

`platform/ps4/gcn8/host/framebuffer_adapter.{h,cpp}` is the host
contract between a future per-title adapter and the scheduler /
prediction layers. It invents no framebuffer ABI: no GPU address,
pixel layout or tiling mode crosses the seam; the adapter describes
its staging copy (geometry, tile grid, checkerboard phase) and
supplies per-tile scores + content hashes. The contract decides
per-tile actions (plain / temporal-cache reuse / neural at scale),
derives cache validity from hash + scale + phase + age (unknown
phase earns no reuse), flushes the temporal cache on scene cut and
on any geometry change, shrinks the scheduler budget to what fits
before the flip deadline minus a reserve (uncalibrated cost or a
past deadline fails closed), and falls back to a plain flip on any
invalid input. A scene cut with predicted-only scores is a plain
flip; with actual (reconciled) scores it may enhance, cache empty.
`FbMetrics` accumulates plain-flip/cache-hit rates, deadline
misses, prediction error and a bucketed frame-time p95 ceiling;
p95 above target or any deadline miss recommends plain flip.
Covered by `test_framebuffer_adapter`. Real framebuffer access,
readback/fence qualification and timing calibration remain
per-title hardware work; nothing here is console-proven.

## What GoldHEN changes (and what it does not)

The console runs GoldHEN, so NR is a PRX plugin inside the game
process, not an external capture device. That improves the
adaptation in specific, bounded ways. Evidence from this repo:
`platform/ps4/goldhen/plugin/main.c` already hooks
`sceGnmSubmitAndFlipCommandBuffers` (timing + display-buffer index
only today); the plugin README states no generic framebuffer
interception, GNM compute backend, or per-title readback adapter
exists yet, and forbids dereferencing GPU addresses as CPU pointers.

### Layered architecture with GoldHEN

1. **Post-process tiles at the flip (base layer).** The hook sees
   every present with its DCB/CCB GPU addresses and sizes,
   `displayBufferIndex`, flip mode/arg, and precise timing. With a
   validated per-title adapter (render-target identification +
   GPU readback/fence/coherency, per the plugin README contract),
   the plugin can obtain the finished frame in-process — no capture
   card, no extra frame of latency from an external path. This is
   the layer the scheduler above already assumes.
2. **Command-buffer observation for prediction (the real gain).**
   The hook receives the draw command buffers before submission.
   Parsing them (PM4 packets: draw/dispatch, render-target and
   texture descriptor binds, viewport/scissor) could yield per-draw
   screen bounds, texture sizes, and HUD/transparent hints — much
   better visibility/detail scores than frame-diff estimation, and
   — across frames — draw-bounds history that predicts where
   important regions are going, closer to the patent's
   scene-aware selection. This is
   *observation*, not asset access: descriptors point at GPU
   memory whose contents/layout are title-specific, and parsing
   must be fail-closed (unknown packet = skip frame, never guess).
   Host contracts for this layer:
   `adaptive_sr_draw_importance.{h,cpp}` converts draw metadata
   (bounds, texture size, HUD/transparent, motion) into tile
   scores, and `adaptive_sr_cmdbuf.{h,cpp}` is the parser
   skeleton in front of it: framing validation,
   viewport/scissor/texture state, and fail-closed semantics
   (unknown/malformed packet or unclean end = whole frame
   discarded, zero draws) around a caller-supplied packet
   decoder. The decoder itself does not exist: PM4 packet
   layout/opcodes and descriptor formats are not documented in
   this repo and must be validated on hardware before any real
   decoding is claimed; the host tests drive the skeleton with a
   fake, test-only encoding.
3. **Prediction horizon + frame budget from real timing.** Present-hook
   timestamps give true frame pacing per title, so each frame's
   budget spends the measured headroom on maximum quality (e.g. a
   30 fps title with slack gets broad x8/x16 coverage; a 60 fps
   title at the limit gets its most important tiles first) instead
   of a fixed guess or a fixed small cap. Cache invalidation can
   key on display-buffer index and resolution changes observed at
   the flip.
4. **Compute injection at the right instant (hardest, last).** In
   principle the plugin could append its own compute command buffer
   to the submission so the corrected tiles' SR runs on GPU in the
   same frame, finishing before the flip it belongs to. This
   needs a working GNM compute backend, correct synchronization
   with the game's work, and a display buffer it is allowed to
   write — none of which exists today (`shader_binaries` are
   placeholders, runtime does not sequence stages). Injecting into
   a closed game's submission also risks GPU hangs that take the
   title (or the console session) down; it is per-title opt-in
   territory, never a default.

### Resource sizing: use the Pro, protect the frame rate

No low-CPU/low-RAM restriction. Sizing follows the real PS4 Pro
hardware, the memory/CPU the title leaves available, and the
measured per-frame headroom — maximum quality that fits without
dropping the game's frame rate. The former fixed caps (plugin RAM,
GPU memory, hook/CPU microseconds) and the `sr_resource_budget_ok`
guard were removed by design decision (2026-12-08): economy is not
a goal; stability and frame rate are.

| Resource | Sizing | Notes |
|---|---|---|
| Plugin RAM (CPU) | As needed: tile/draw metadata, parsed command-buffer state, staging, CPU-resident weights | Sized per title from available memory; no fixed MiB ceiling |
| GPU memory (GDDR5) | Full-frame buffers when useful: input, previous, output/composite, ping-pong stage buffers, resident weights, multi-frame temporal cache/history | One 4K RGBA8 frame is ~32 MiB; allocate generously from measured availability instead of tile-strip-only output |
| Hook + worker CPU | Full command-buffer parsing, scoring, and scheduling on worker threads; the hook itself stays non-blocking for stability (never stall the game's submit path), not to save CPU | Use the Jaguar cores the title leaves free; measure per title |
| Allocations | Preallocated/reused in the frame path | For stability and jitter avoidance, not economy; growth happens outside the frame path (init, resolution/title change) |
| Fallback trigger | Frame-time p95 over target, or any parse/adapter/stability error | Fail closed to plain flip first; quality degrades before frame rate or stability does |

If measured headroom is small in a given title/scene, coverage and
scale adapt down for that frame; if headroom is large, they scale
up. That is frame-budget adaptation, not a resource-economy cap.

### What GoldHEN does not fix

- **No asset-level SR.** Even in-process, meshes/textures belong to
  the game's pipeline; enhancing them pre-render like the patent
  would require intercepting resource creation and substituting
  assets per title — a different, fragile product. Tile
  post-process remains the honest scope.
- **No free framebuffer.** The display buffer is GPU memory; the
  plugin README's rule stands: never dereference GPU addresses,
  never assume CPU-readability. Readback adapters are per-title
  work with fence/coherency requirements.
- **Compatibility is per title and per firmware.** Hook behavior,
  command-buffer formats, checkerboard/temporal techniques, and
  GoldHEN/plugin-loader lifecycle vary; the repo's own state
  (firmware 14.02 / GoldHEN 2.4b18.14 user-reported, PRX identity
  conflict unresolved, title adapter unvalidated) means nothing
  here is console-proven yet.
- **Stability is the hard limit.** A plugin bug crashes the game. Every layer
  above must fail closed to plain passthrough flip, with the
  scheduler's fallback guaranteeing the frame completes.

Net: GoldHEN improves *observation* (flip timing/history and
potentially draw-level bounds over time — the raw material of
prediction) and *placement* (in-process, same-frame, at the flip
instant), which is what makes predict-precompute-apply possible
at all. It does not grant asset access or stability for free.

## Integration with current NR state

- Stage kernels (`docs/GCN8_SHADER_STAGES.md`) already split blocks
  into <= ~1,016-byte GCN stages with ping-pong buffers and host
  barriers; tile dispatch reuses that sequencing once the runtime
  wires stages (still pending: `shader_binaries.{h,cpp}` placeholders,
  one pipeline per block in `neural_inference.cpp`/`block_graph.cpp`).
- Bindings already reserve input frame (1), output frame (1 in the
  runtime doc table), previous frame for temporal (2); the tile mask
  and cache metadata need new bindings in the resource table
  contract, added when the runtime sequencing lands.
- This design belongs to Fase 3 (frame/produto): framebuffer
  adapter, temporal reconstruction, performance, stability. It does
  not block Fase 1 (shader workflow) or Fase 2 (runtime on console).
- First implementable steps done here: host contracts for
  prediction/correction, deterministic greedy scheduling with
  cache reuse and scale downgrade, and draw-metadata importance,
  with host tests. Next steps, in order:
  1. Prediction inputs: fail-closed command-buffer parser feeding
     draw history + camera-motion estimation; tile scoring pass
     (host reference first, then a compute kernel under the same
     stage-size ceiling).
  2. Runtime stage sequencing + per-tile-group dispatch, paced by
     predicted flip deadlines.
  3. Composite with border feathering + temporal cache/history.
  4. Calibration from measured stage timings and prediction error
     on the PS4 Pro.

## Validation metrics

- Host: prediction (entering edge, scene-cut gate, cache carry
  rules), correction on miss, scheduler determinism, frame budget
  never exceeded, cache reuse free, downgrade order (covered by
  `test_adaptive_sr_prediction` / `test_adaptive_sr_scheduler`).
- Prediction quality (host, captured sequences; console later):
  mean importance error, entering-region recall, precompute hit
  rate, corrected-tile rate, deadline margin at apply time.
- Image quality (host, captured frames): PSNR/SSIM vs full-frame SR
  reference at equal frame budget; tile-boundary artifact check.
- Performance (console, later): ms per frame spent in SR vs budget
  units, % tiles enhanced per scale, frame-time variance (p95),
  fallback rate. No performance claim before these are measured
  on hardware.
- Stability: scene-cut flush, resolution change, checkerboard phase
  behavior, long-session cache memory bound.

## Risks and honest limits

- No asset-level enhancement: closed games expose only the final
  frame to a plugin. Anyone promising texture/mesh SR here is
  describing a different product.
- No motion vectors or depth from the game: motion/visibility are
  estimated from flip/draw history and frame diffs, so prediction
  quality is bounded — hence confidence gates and correction, and
  hence measuring prediction error before claiming coverage.
- GCN8 has no tensor cores; FP16 double-rate helps, but the 71-block
  graph per tile is expensive. Prediction + precompute + cache are
  how that cost is spread across frames instead of paid at the flip.
- Chained 16x amplifies artifacts of the first pass; apply it where
  prediction confidence and importance justify it and validate
  visually.
- Patent: this is an independent adaptation of a published idea for
  a homebrew research project; it is not a legal opinion on the
  patent's claims or licensing.
