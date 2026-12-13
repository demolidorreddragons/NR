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
dwords past the DCB; the written extent of each driver
packet is measured; the DCB arms only on the exact
device extents below, with reserved tails NOP-padded,
the fence built, and the guard intact. Anything else
fails closed — nothing is submitted — and the candidate
probe runs as a regression diagnostic. The arena low
check requires the whole 16-byte descriptor table at
+8192 to end below 4 GiB, not merely start below it.

## Root cause of set_extent mismatch / dispatch=-1

Device klog 2026-12-13 (a600648): SetCsShader with
size=25 returned 0 and wrote extent=15; DispatchDirect
with size=12 returned -1; the non-submitted probe with
size=9 returned 0 and wrote extent=7. The size argument
is the driver's exact reserved slot in dwords, not the
written extent and not a minimum — a larger size is
rejected. The old layout conflated reservation with
extent (Dispatch budgeted 12, Set extent demanded 25),
so the verdict could never arm. Fixed layout (50
dwords): Set 25 reserved / 15 written + 10 NOP pad,
user-data 10, Dispatch 9 reserved / 7 written + 2 NOP
pad, EOP fence 6. The NOP pad is one PM4 type-3 NOP
packet covering exactly the unwritten reserved tail;
without it the GPU would parse sentinel dwords as PM4.
No gate was relaxed: extents are still exact, now
against the measured values, and pad failure is a named
blocker (`gpu_enhance_encode_pad_failed`).

## Console proof still required

One run with this build (after explicit transfer
approval) must show, in order: blockers 111 pre-probe,
fence `label=1`, blockers=96, then exactly
`gpu_enhance_encode set=0 set_extent=15
set_pad=c0081000 dispatch=0 dispatch_extent=7 pad_ok=1
fence_ok=1 guard=1 dcb_valid=1 dcb_blocker=none
disp=<9 dwords, last two c0001000 00000000>`,
`pm4_direct ... submit=0`, armed
`dcb_bytes=200`, and the self-test verdict
`gpu_enhance_selftest ctx=hook submit=0 done=0 label=1
pixels=4096 mismatches=0 ...` plus
`descriptor_proof qualified=1 ...`. That is the console
proof of the own-surface dispatch. mismatches>0 with
label=1 means the dispatch ran but the descriptor/SGPR
ABI is wrong; `first=` localises it. Any other encode
line fails closed with its named blocker and the
regression probes; nothing is submitted.

Until that capture exists: blockers 5+6 remain, display
dispatch stays gated, and no GPU enhance result is
claimed on device. The host proves the shader math
(4096/4096, mismatches=0, differential sweep), the
DCB/descriptor decode, the blocker arithmetic (111
pre-probe, 96 post-probe), the reserved/written layout
and NOP pad, and that a zeroed/short/long/unpadded
encode can no longer reach the GPU.

## Deep audit 2026-12-13 (post-#169, host only)

Four gaps that could have wasted or falsified the next
console run, fixed fail-closed with host tests:

- Extents proved packet length, not PM4: a zeroed/garbage
  packet of extent 15/7 would have armed. The DCB now
  must also tile exactly as PM4 (`dcb_valid=1` above):
  Set/Dispatch segments packet-tiled, NOP pads exact,
  user-data/fence byte-identical to ours, exactly one
  DISPATCH_DIRECT with the self-test grid, PGM_LO equal
  to the staged code address. Corruptions keep their
  extents and still refuse, each with a named
  `gpu_enhance_dcb_*` blocker.
- The runtime .sb parser was weaker than
  `tools/validate_psbc_sb.py`: no OrbShdr trailer, no
  CRC, no exact-size check, so a corrupted embedded
  shader could reach dispatch. It now mirrors the
  validator in full (trailer, PSBC crc32_sb, exact
  code/trailer/param-info fill, PSSL codesize); every
  embedded shader passes, corrupted-code fixtures fail
  `bad_crc`. Prepare also checks registry CRC/threadgroup
  /scratch against the parsed blob and bounds code size
  to its arena slot (code must not memcpy over the
  descriptor table).
- Boundary checks used start-below instead of
  end-below: descriptor table straddling 4 GiB (user-data
  builder, dispatch plan, descriptor proof) and surface
  straddling the 44-bit V# base now fail closed.
- PM4 compare could report `compare=none` while the
  driver dispatch slot carried an EVENT_WRITE flush the
  candidate does not reproduce, counted our own copied
  user-data packet as 8 driver-agreeing registers, used
  first-write instead of last-write register values, and
  ignored initiator mismatch/unknown. All four now block
  or count honestly (`driver_extra=`, `regs=` counts
  driver-encoded registers only; see docs/PM4_DIRECT.md).
  If the device dispatch slot is flush+dispatch as
  suspected, the expected compare line is
  `compare=pm4_compare_driver_extra_packet driver_extra=1
  regs=7/0/0` -- that names the exact packet a future
  PM4 submit must reproduce, from the logged `disp=`
  dwords.

## Deep audit 2026-12-13 (final-register DCB validation)

The DCB stream validator checked PGM_LO in the Set
segment only. A SET_SH_REG later in the DCB (Dispatch
segment) overwriting PGM or USER_DATA_2..9 (descriptor
table pointer / push constants) after our user-data
packet would still have armed, and RSRC1/2 / NUM_THREAD
final values were never compared with the staged stage
registers at all. Predicated packets (low header byte
nonzero) also tiled as valid although a predicated
SET_SH_REG may not execute, and SET_SH_REG ranges could
escape the compute SH window. The validator now tracks
last-write values in DCB order across all segments and
requires every register the dispatch depends on
(NUM_THREAD_X/Y/Z, PGM_LO/HI, RSRC1/2, USER_DATA_2..9)
to have been written and to hold its staged value
(`gpu_enhance_dcb_register_missing` /
`gpu_enhance_dcb_register_mismatch` /
`gpu_enhance_dcb_pgm_mismatch`), refuses predicated
packets and SH-window escapes as stream-invalid, and
the caller passes the full stage registers instead of
PGM_LO alone. No gate was relaxed; PM4 submit stays
off and the device proof lines above are unchanged.
