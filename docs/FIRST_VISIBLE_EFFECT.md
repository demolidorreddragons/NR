# First visible effect: exact blocker and read-only probe

Goal order: FPS bubble in the title frame, then Frame
Generator / neural dispatch altering the image.

## What the repo evidences today
- GoldHEN plugin loads in-game; `main.c` hooks
  `sceGnmSubmitAndFlipCommandBuffers(count, dcbGpuAddrs,
  dcbSizesInBytes, ccbGpuAddrs, ccbSizesInBytes,
  videoOutHandle, displayBufferIndex, flipMode, flipArg)`.
- Bubble/menu rasterize into CPU RGBA8 staging; a DMA blit
  plan exists for a *proven linear* frame only
  (`gnm_device_layer`, bridge `pne_nr_runtime_blit_plan`).
- GNM CS register/dispatch/arena/fence/submit plans exist
  host-side; nothing allocates, submits or dispatches.

## Exact blocker (no evidenced path to write pixels)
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
