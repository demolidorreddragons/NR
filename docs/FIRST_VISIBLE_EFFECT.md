# First visible effect: exact blocker and read-only probe

> **Status at main `6bfd061` (merge of PR #129) — read this first.**
> The sections "What the repo evidences today" and "Exact blocker"
> below are a **historical snapshot from 2026-12-08** and are no
> longer true as written. Do not quote them as the current state.
> Current state (see `docs/NEURAL_EVIDENCE_GATES.md` for the
> authoritative gate list): the `sceVideoOutRegisterBuffers` hook
> installs at `plugin_load` and retains registration
> (base/pitch/format/tiling/generation); the bubble draws behind
> the `bubble_gate` (coherent registration + flip identity +
> layout + flip-event pairing + GPU fence proof) and was seen
> deformed on device in the v13 test; the GPU fence probe has
> passed on device (`allowed=1`, build `1f741ae`) and the
> `image_enhance` self-test runs behind its gate; CPU enhance
> write is disabled until GPU dispatch proves. None of the
> neural/FG dispatch, own-flip execution, or bubble tear-free
> proof is device-proven yet.

Goal order: FPS bubble in the title frame, then Frame
Generator / neural dispatch altering the image.

## Historical snapshot, 2026-12-08 (superseded — see banner above)
- GoldHEN plugin loads in-game; `main.c` hooks
  `sceGnmSubmitAndFlipCommandBuffers(count, dcbGpuAddrs,
  dcbSizesInBytes, ccbGpuAddrs, ccbSizesInBytes,
  videoOutHandle, displayBufferIndex, flipMode, flipArg)`.
- Bubble/menu rasterize into CPU RGBA8 staging; a DMA blit
  plan exists for a *proven linear* frame only
  (`gnm_device_layer`, bridge `pne_nr_runtime_blit_plan`).
- GNM CS register/dispatch/arena/fence/submit plans exist
  host-side; nothing allocates, submits or dispatches.

## Exact blocker as understood on 2026-12-08 (superseded)
The hook gives a display buffer *index*, not its base
address, pitch, pixel format, tiling/checkerboard layout or
coherency rules. No `sceVideoOut*` registration hook, display
buffer descriptor, render-target identification, PM4 decoder
for the title DCB, or proven own-DCB submission from inside
the hook exists in this repo. Writing the bubble, a generated
frame or a neural result without those facts would invent an
ABI and risk crashing/corrupting the title frame. Therefore
no image-altering code was added.

## Probe implemented (read-only)
`flip_probe.{h,cpp}` + bridge `pne_nr_runtime_probe_flip` +
`main.c` hook walk (capped at 1024 submits; GPU addresses
only null-checked, never dereferenced or logged). It logs
`[PNE] flip_probe ...` to klog on the first valid flip and
every 600 flips: submit-count range, DCB/CCB size totals and
maxima, null/zero/truncated flips, videoOutHandle stability,
display-index set/repeats, flipMode stability, flipArg
range/changes. Invalid samples are counted, qualify nothing.

## Still needed on device, in order
1. klog capture of `flip_probe` lines in God of War Ragnarok
   (rotation width, handle/mode stability, DCB sizes).
2. Evidenced display-buffer identity: registration-time
   capture (base/pitch/format/tiling) from a documented
   OpenOrbis/GoldHEN surface, or title adapter readback +
   fence + coherency proof. Index alone is not identity.
3. Proven own-DCB submission from the hook (reentrancy,
   ordering vs flip, queue-full fallback, fence completion)
   before any blit/dispatch.
4. Only then: bubble blit behind toggle (linear) or a proven
   tiled path; calibration samples; Frame Generator pixel
   synthesis and neural dispatch after that.

## Update 2026-12-08: buffers captured, bubble draw implemented
Device klog: 3 buffers 3840x2160 pitch 3840 tiling=0 (tile)
fmt=0x88000000 (A2R10G10B10) option=8, flips rotate 0-2.
`display_overlay.{h,cpp}` CPU-writes the bubble staging into
the captured buffer behind Up+X, replicating the GoldHEN
overlay plugin (git.lbxmb.fr/Nxczz/zz b2b1c3d): pack
A2R10G10B10/A8R8G8B8, DISPLAY_2D_THIN offsets for tiling=0
(specialized from OpenGNM gpuaddr, verified against
sceGpaComputeSurfaceCoord for base and Neo), linear for
tiling=1, alpha-blend over the displayed pixel. Base vs Neo
layout is detected by image smoothness and must win clearly
(2x) 3 flips in a row before any write; unknown
format/tiling/geometry draws nothing. Addresses+attribute are
retained in main.c only on successful registration, never
logged; draw runs after the flip submit returns into the
just-submitted buffer. Not yet proven on device: that this
moment is tear-free (the overlay plugin draws from a flip-event
thread) and which layout wins on the Pro. Host: 31/31.

## Update 2026-12-08: real image alteration (enhance pass)
Behind the same Up+X, before the bubble, the bridge now runs
the menu image-enhance pass (veil/vibrance/clarity/deep
blacks/temperature; menu preset when the title has none
saved) pointwise on the CPU over the qualified captured
buffer. Pointwise math is invariant to the tiling
permutation, so the pass scans raw surface order sequentially
(per-channel LUTs + vibrance) with no per-pixel offset math;
alpha preserved, native 10-bit depth kept. Clarity is
midtone contrast, not spatial unsharp. Cost is budget-capped
and adaptive: starts at quarter surface, halves over 28ms
frame time (eighth floor), regrows under 18ms up to full;
stats via pne_nr_runtime_enhance_stats. Measured host cost
of a full 3840x2176 surface scan: ~87ms Release on the build
machine -- full-frame 4K CPU enhance every flip is NOT
viable at 60fps and likely not 30fps on Jaguar/WC memory;
the budget exists precisely so the device proves what fits.
display_read_tile_rgba8 adds the bounded CPU tile-read path
(<=256x256) a neural tile pass would feed from; no neural
dispatch yet. Also fixed: bridge config lookup used
title_key 0 (invalid/plain, bubble hidden); now universal
profile key 1. Host: 31/31 Debug (asserts live).

## Update 2026-12-09: minimal GPU proof probe
CPU enhance cannot cover 4K per flip (device: ~3-4k px/flip
at the 1500us cap, artifact band, no visible improvement),
so the next proof is GPU-side. Behind the same Up+X ON edge,
once per plugin load and from the input thread (never the
flip hook), the plugin resolves sceGnmAreSubmitsAllowed /
sceGnmSubmitCommandBuffers / sceGnmSubmitDone at runtime,
allocates/maps one 2 MiB WC_GARLIC arena, submits a
fence-only EVENT_WRITE_EOP DCB of its own (hardware_smoke.c
pattern, encoding in gnm_gpu_probe) and polls the EOP label
with a 200ms bound, logging one gpu_probe klog line with
step codes and the blocker mask. No shader dispatch and no
title/display buffer access. Still unproven/blocked after a
clean probe: enhance compute shader (none embedded), GPU
descriptor writing the tiled display buffer, and submitting
from inside the flip hook. Host: 31/31.

## Update 2026-12-09: GPU probe symbols + CPU enhance off

Device probe log: `gpu_probe resolved=0 allowed=0 alloc=0
map=0 cpu_rw=1 blockers=123 submit_blockers=507` -- arena
alloc/map and CPU R/W proved, but runtime
LoadStartModule+dlsym on `libSceGnmDriver.sprx` resolved
0/3 symbols (same pattern works for libSceVideoOut). Fix:
direct imports of sceGnmAreSubmitsAllowed /
sceGnmSubmitCommandBuffers / sceGnmSubmitDone, the same
-lSceGnmDriver binding as the device-proven flip hook; a
missing stub export fails the PRX link in CI before deploy.
Also fixed missing braces that ran the probe on any combo
edge, not only the ON edge.

Same session: rotating CPU enhance (~4500 px/flip) showed a
running artifact across the screen and over the bubble.
CPU enhance write is now disabled until GPU dispatch
proves (bubble still draws, enhance_px=0 in klog); partial
CPU slices cannot cover 4K per flip.

## Update 2026-12-09: stale-binary diagnosis, build id, flip-event bubble

After the PR #95 merge (config read, GPU plan gated, direct
GNM imports, CPU enhance write disabled) and a successful
observe-only deploy + GoldHEN restart, klog still showed
pre-fix values (`gpu_probe resolved=0`, `enhance_px~4000`)
and the same bubble/enhance artifacts. Code audit findings:

1. Deploy race (proven in the workflow): the deploy picks
   the latest successful main `ps4-prx.yml` push run with
   no check that its `head_sha` is current main. Dispatched
   before the new main build finishes, it ships the previous
   PRX and reports success. Fix is ready in
   `docs/deploy-build-race.patch.txt` (workflow files need a
   credential with `workflows` permission to land).
2. No build identity in klog: `git_ver.h` was an unused
   placeholder. The plugin now logs `build=git-<HEAD>`
   (Makefile-injected) at `plugin_load`, on every toggle
   edge, and when the flip-event registration succeeds, so
   any capture proves which binary ran and stale ring-buffer
   lines are distinguishable.
3. Bubble tearing (structural): the bubble was drawn in
   the submit hook into the previously flipped buffer,
   racing active scanout. It now draws from a flip-event
   thread (`sceVideoOutAddFlipEvent`, evidenced in
   `installer/menu_app.cpp`) into the just-displayed buffer
   at vblank, mirroring the reference GoldHEN overlay.
   Fail-closed: unresolved symbol, equeue failure, or a
   rejected registration means no bubble -- never a
   fallback to the tearing write. Target-index selection
   is a host-tested bridge contract.

## Update 2026-12-10: flip identity correlated, FG still gated
Build `8e79b8e` (PR #110: probe on Up+X toggle, sampled after
the game's flip returns) captured 30 consecutive `flip_status`
samples in God of War Ragnarok: submitted/current rotated
0/1/2 with current==submitted in 29/30, one one-step skew, current ahead
(arg=3058), flipArg monotonic, pending=3, mode=1. That
correlates currentBuffer semantics; the host validator
`frame_gen_flip_identity_evaluate` encodes exactly this
shape and fails closed on gaps, rotation breaks, non-skew
mismatches or excess skew. Limits, unchanged: the capture had
`disp_num=0` (registration missed before lazy hook install),
so registration generation, layout and coherency are not
proven by it; coherent two-frame capture, an owned generated
surface, own-flip, midpoint pacing, plain-flip fallback and
a presentation executor are all still missing, so Frame
Generator presentation remains fallback-only
(`may_present_generated=false`) and the bubble stays gated.
Same test: pre-menu flicker persisted after removing the
"plugin loading" toast, so the toast was not its cause;
gpu_probe still reported allowed=0 in that capture.

## Update 2026-12-10 (later): registration capture at load
Next build (not yet device-tested): the
`sceVideoOutRegisterBuffers` hook installs at plugin_load
(registration bookkeeping + one klog line only; no display
read/write, no submit/flip detour at load), so a coherent
registration is retained with pointers/attr/generation
instead of `disp_num=0`. The input thread is not created
for the first 20 s (sleeping delay thread only) as the next
flicker A/B, since flicker persisted with pad init deferred
inside an already-created input thread. Bubble stays gated:
`stored=1` moves the blocker only to
`scanout_timing_unproven`.

Update, build `82acdd0` test (2026-12-10): flip identity held
90/90 (`index_proven=1`, `disp_num=0`,
`bubble_blocker=registration_missing`); pre-menu flicker
persisted with pad/UserService init deferred 20 s, so that
suspect is ruled out alongside the toast. Host gate hardening
after that capture: the generated surface must lie outside the
registered buffer range (the third game buffer no longer
counts as owned), the capture interval must equal the FG
decision interval, and pacing must match frame/presentation
interval arithmetic. Presentation remains fallback-only.

## Update 2026-12-10 (1f741ae device test)
No pre-menu flicker with input thread absent 20 s; GPU hook
fence proven (`allowed=1`, label=1); registration captured
(`disp_num=3`) but no registration line in capture window;
flip identity 79/90 cumulative (19/30 transition, 60/60
steady); enhance self-test gate-skipped (fence arena
`arena_hi=8`, PSBC table needs VA < 4 GiB). Next build: input
dormant until registration (+2 s settle, 20 s fallback only),
registration replay logged on toggle, identity verdict over
recent 30-sample window, enhance arena mapped with low VA
hint and verified fail-closed before prepare. None of this
is device-proven yet; bubble stays gated.

## Update 2026-12-10: bubble evidence gate
Next build: bubble write authorization defaults off and is
set only after, in one load/registration generation,
coherent registration, flip-status identity, qualified
layout, 30 consecutive flip events paired to submitted
records with GetFlipStatus currentBuffer equal to the record
index, and hook-context GPU fence label proof
(`bubble_gate.h`). Flip-event evidence thread starts on
toggle, never at load; mismatch/desync/toggle-off/new
registration clears authorization. No draw before the gate
is ready; layout scoring in the bridge may still defer the
first pixels. Not device-proven yet: event/status pairing
shape, pending bound, and visible bubble/tearing.
