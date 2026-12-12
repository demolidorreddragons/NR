# GPU image_enhance blockers: decode, root cause, console proof

Device evidence 2026-12-12 (PS4 Pro, GoldHEN): `gpu_enhance
ready=0 blockers=111 groups=480x270 pixels=8294400`, enhance
arena `arena_hi=0 low=1`, and `gpu_enhance_encode disp=` all
zero. Host self-test: 4096/4096 pixels, mismatches=0
(`tests/test_gpu_enhance_selftest.cpp`). This doc decodes
111, names the root cause fixed on the host, and specifies
exactly which console lines close what remains. Nothing
here claims device proof that has not been captured.

## blockers=111 decoded

111 = 0x6F, bits 0,1,2,3,5,6 (`PneNrGpuEnhanceBlocker` in
`nr_runtime_bridge.h`, mirroring `GpuProbeBlocker`):

| bit | value | meaning | state on device |
|-----|-------|---------|-----------------|
| 0 | 1 | symbols unresolved | pre-probe snapshot |
| 1 | 2 | submits not allowed | pre-probe snapshot |
| 2 | 4 | arena unproven | pre-probe snapshot |
| 3 | 8 | fence unproven | pre-probe snapshot |
| 4 | 16 | enhance shader absent | **clear** — `image_enhance` embedded |
| 5 | 32 | display descriptor unqualified | remains |
| 6 | 64 | hook submit unproven | remains |
| 7 | 128 | overlay off | **clear** — overlay on |
| 8 | 256 | surface unqualified | **clear** — 3840x2160 qualified, 480x270 groups, 8294400 px |

The plan was logged on the toggle-ON edge, before the
fence probe reported, so bits 0..3 were still set by
construction (`evaluate_gpu_probe(GpuProbeSteps{})` initial
verdict, shader bit cleared because the `.sb` is embedded:
127 - 16 = 111). 111 alone is not a shader or arena
failure. After a proven fence probe the same plan reads
blockers=96 (0x60: bits 5+6 only); the host test pins both
values (111 pre-probe, 96 post-probe). The plugin now
re-logs the plan after the fence verdict and after an
enhance arm failure, so klog no longer ends on the 111
snapshot.

Bits 5 and 6 do not clear from the own-surface self-test:
bit 5 is the **display** (tiled) descriptor, bit 6 is
hook-submit ordering/reentrancy/queue-full in general
(`gnm_submit_gate.h`). A clean self-test qualifies the
own-arena V#/user-data ABI (`descriptor_proof`), which is
necessary but not sufficient for a display dispatch.
`ready` therefore stays 0 after a perfect self-test, by
design, until display-descriptor and hook-ordering
evidence exists.

## Root cause of disp= zero (host fix)

`gpu_hook_arm_enhance` encoded SetCsShader/DispatchDirect
into a never-initialised arena DCB and logged the dispatch
dwords without the encoder return codes. A rejected
encode (wrong size argument), an encode that wrote zeros,
and stale arena bytes were indistinguishable — and had
`sceGnmDispatchDirect` returned 0 while writing nothing,
a DCB of zeros would have been armed and submitted.

Fix (`gpu_enhance_encode.h`, shared with the host test):
DCB slots are sentinel-filled (`0xA5A5A5A5`) with guard
dwords past the 53-dword DCB; the written extent of each
driver packet is measured; the DCB arms only when both
encoders returned 0, wrote exactly their budgeted extent
(Set 25, Dispatch 12), the fence built, and the guard is
intact. Anything else fails closed — nothing is submitted
— and the candidate probe below runs. The arena low check
now requires the whole 16-byte descriptor table at +8192
to end below 4 GiB, not merely start below it.

## Not closable on the host: DispatchDirect footprint

Whether `sceGnmDispatchDirect` writes 9, 12 or 13 dwords,
and whether its size argument counts dwords or bytes, is
not decidable from the pinned sources (they disagree; see
`gnm_enhance_dispatch.h`). No new footprint is guessed in
code. One console run with the fixed build closes it:

1. Toggle Up+X on in game. Expect, in order:
   `gpu_enhance ready=0 blockers=111 ...` (pre-probe),
   the fence `gpu_probe ctx=hook ... label=1 ...`, then
   `gpu_enhance ready=0 blockers=96 ...` (bits 0..3
   cleared by the probe), then `gpu_enhance_encode
   set=<r> set_extent=<n> ... dispatch=<r>
   dispatch_extent=<n> fence_ok=<0/1> guard=<0/1>
   disp=<12 dwords>`.
2. If `dispatch=0 dispatch_extent=12` and disp dwords are
   a PM4 packet (nonzero, non-sentinel): footprint 12
   dwords is proven, the DCB arms, and the self-test
   verdict line decides the ABI:
   `gpu_enhance_selftest ctx=hook submit=0 done=0 label=1
   pixels=4096 mismatches=0 ...` plus
   `descriptor_proof qualified=1 ...`. That is the
   console proof of the own-surface dispatch. Any
   mismatches>0 with label=1 means the dispatch ran but
   the descriptor/SGPR ABI is wrong; `first=` localises
   it (e.g. only the first 8x8 block enhanced would mean
   the dims argument counts threads, not groups).
3. If the encode verdict fails, expect six
   `gpu_enhance_encode_probe size=<9|12|13|36|48|52>
   result=<r> extent=<n> head=<4 dwords>` lines
   (non-submitted scratch encodes) and
   `gpu_hook_submit arm_failed stage=enhance ...`, with
   no submit. The candidate with `result=0` and
   `extent` equal to its dword reading is the true
   footprint/size-unit: e.g. `size=9 result=0 extent=9`
   proves 9 dwords; `size=48 result=0 extent=12` proves
   size-in-bytes with a 12-dword packet. The follow-up
   fix is then mechanical: set the dispatch budget/offset
   constants in `gpu_enhance_encode.h` to the measured
   footprint, adjust the DCB total, and re-run; the
   sentinel/extent gate stays.
4. `set_extent` must read 25 with `set=0`; anything else
   indicts the SetCsShader budget the same way and the
   DCB must not arm until it is measured and corrected.

Until that capture exists: blockers 5+6 remain, display
dispatch stays gated, and no GPU enhance result is claimed
on device. The host proves the shader math (4096/4096,
mismatches=0, differential sweep), the DCB/descriptor
decode, the blocker arithmetic (111 pre-probe, 96
post-probe), and that a zeroed/short/long encode can no
longer reach the GPU.
