#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

// Enhance DCB encode verification: pure logic shared by
// plugin main.c (C) and the host test.
//
// Why this exists (device evidence 2026-12-12): the klog
// showed `gpu_enhance ready=0 blockers=111 groups=480x270
// pixels=8294400`, the enhance arena mapped low
// (arena_hi=0 low=1), and `gpu_enhance_encode ... disp=`
// all zero. blockers=111 (0x6F) is the PRE-PROBE snapshot
// logged on the toggle-ON edge, before the fence probe
// reports: bits 0..3 (symbols/submits/arena/fence
// unproven) + bit 5 (display descriptor) + bit 6 (hook
// submit); bit 4 is clear because image_enhance is
// embedded, and bits 7/8 are clear (overlay on, surface
// qualified). It is not, by itself, a shader or arena
// failure. The real failure was the zeroed dispatch
// packet: the old code encoded into a never-initialised
// arena DCB and logged the dwords without the encoder
// return codes, so "driver rejected the size and wrote
// nothing", "driver wrote zeros" and "stale arena bytes"
// were indistinguishable -- and had the driver returned 0
// while writing nothing, a DCB of zeros would have been
// armed for submit.
//
// Device evidence 2026-12-13 (klog a600648) closed the
// footprint question: sceGnmSetCsShader(cmdbuf, 25, regs)
// returned 0 and wrote extent=15; sceGnmDispatchDirect
// with size=12 returned -1, while the non-submitted probe
// with size=9 returned 0 and wrote extent=7. The size
// argument is therefore the driver's exact RESERVED slot
// in dwords (Set 25, Dispatch 9), not the written extent
// and not a minimum: a larger size is rejected, and the
// unwritten tail of each reserved slot (10 and 2 dwords)
// must be padded with a PM4 NOP packet before submit, or
// the GPU would parse sentinel/stale dwords as PM4. The
// old layout conflated reservation with extent (budgeted
// Dispatch 12, demanded Set extent 25), so the encode
// verdict could never arm. This header keeps the encode
// decisive and safe:
// - The DCB slots are sentinel-filled before encoding, so
//   the written extent of each driver packet is measured,
//   not assumed.
// - A DCB is armed only when both encoders returned 0 AND
//   wrote exactly their budgeted extent AND left the guard
//   dwords past the DCB untouched. Anything else fails
//   closed: nothing is submitted.
// - On failure the caller re-encodes into a scratch buffer
//   (never submitted) at each candidate size below and
//   logs result+extent+head per candidate, which closes
//   footprint and size-unit in one console run.

// Reserved slot = exact size argument the driver accepts;
// written extent = dwords it actually writes (device
// 2026-12-13). The tail of each reserved slot is NOP pad.
#define PNE_GPU_ENHANCE_SET_RESERVED_DWORDS 25u
#define PNE_GPU_ENHANCE_SET_WRITTEN_DWORDS 15u
#define PNE_GPU_ENHANCE_USER_DATA_DWORDS 10u
#define PNE_GPU_ENHANCE_DISPATCH_RESERVED_DWORDS 9u
#define PNE_GPU_ENHANCE_DISPATCH_WRITTEN_DWORDS 7u
#define PNE_GPU_ENHANCE_FENCE_DWORDS 6u
#define PNE_GPU_ENHANCE_DCB_DWORDS                       \
  (PNE_GPU_ENHANCE_SET_RESERVED_DWORDS +                 \
   PNE_GPU_ENHANCE_USER_DATA_DWORDS +                    \
   PNE_GPU_ENHANCE_DISPATCH_RESERVED_DWORDS +            \
   PNE_GPU_ENHANCE_FENCE_DWORDS) /* 50 */
#define PNE_GPU_ENHANCE_DISPATCH_OFFSET                  \
  (PNE_GPU_ENHANCE_SET_RESERVED_DWORDS +                 \
   PNE_GPU_ENHANCE_USER_DATA_DWORDS) /* 35 */
#define PNE_GPU_ENHANCE_FENCE_OFFSET                     \
  (PNE_GPU_ENHANCE_DISPATCH_OFFSET +                     \
   PNE_GPU_ENHANCE_DISPATCH_RESERVED_DWORDS) /* 44 */
// Sentinel + guard: fill this many dwords at the arena
// base; the guard past the 50-dword DCB must survive.
#define PNE_GPU_ENHANCE_DCB_GUARD_DWORDS 64u
#define PNE_GPU_ENHANCE_ENCODE_SENTINEL 0xA5A5A5A5u
// Scratch size for the non-submitted candidate probe:
// larger than every candidate footprint, so an encoder
// that ignores the size argument still writes in bounds.
#define PNE_GPU_ENHANCE_PROBE_SCRATCH_DWORDS 32u

// Candidate sceGnmDispatchDirect size arguments for the
// diagnostic probe, kept for regression diagnosis if the
// encode verdict ever fails again: device 2026-12-13
// proved size=9 -> result 0, extent 7 (size=12 -> -1).
static const uint32_t kPneGpuEnhanceDispatchSizeCandidates[] = {
    9u, 12u, 13u, 36u, 48u, 52u};
#define PNE_GPU_ENHANCE_DISPATCH_SIZE_CANDIDATES \
  (sizeof(kPneGpuEnhanceDispatchSizeCandidates) / \
   sizeof(kPneGpuEnhanceDispatchSizeCandidates[0]))

// Candidate sceGnmSetCsShader size arguments for the same
// regression probe: device size=25 -> result 0, extent 15
// (the reserved slot, NOP-padded in the real DCB).
static const uint32_t kPneGpuEnhanceSetSizeCandidates[] = {
    15u, 25u, 60u, 100u};
#define PNE_GPU_ENHANCE_SET_SIZE_CANDIDATES \
  (sizeof(kPneGpuEnhanceSetSizeCandidates) / \
   sizeof(kPneGpuEnhanceSetSizeCandidates[0]))
#define PNE_GPU_ENHANCE_SET_PROBE_SCRATCH_DWORDS 64u

static inline void pne_gpu_enhance_encode_fill_sentinel(
    uint32_t* buf, uint32_t dwords) {
  if (!buf) return;
  for (uint32_t i = 0; i < dwords; ++i)
    buf[i] = PNE_GPU_ENHANCE_ENCODE_SENTINEL;
}

// Written extent of a sentinel-filled slot: one past the
// last dword the encoder changed. A packet that
// legitimately contains the sentinel value as its final
// dword would under-report by that dword; the verdict
// then fails closed (no submit), never open.
static inline uint32_t pne_gpu_enhance_encode_extent(
    const uint32_t* buf, uint32_t dwords) {
  if (!buf) return 0;
  uint32_t extent = 0;
  for (uint32_t i = 0; i < dwords; ++i)
    if (buf[i] != PNE_GPU_ENHANCE_ENCODE_SENTINEL)
      extent = i + 1;
  return extent;
}

// Guard dwords past the DCB still sentinel: the encoders
// wrote nothing beyond their budget.
static inline int pne_gpu_enhance_encode_guard_intact(
    const uint32_t* dcb) {
  if (!dcb) return 0;
  for (uint32_t i = PNE_GPU_ENHANCE_DCB_DWORDS;
       i < PNE_GPU_ENHANCE_DCB_GUARD_DWORDS; ++i)
    if (dcb[i] != PNE_GPU_ENHANCE_ENCODE_SENTINEL) return 0;
  return 1;
}

// Pad the unwritten tail of a reserved slot with one PM4
// type-3 NOP packet (opcode 0x10, count = total-2, the
// same header convention as pm4_direct.h) covering exactly
// [written, reserved). A 1-dword tail uses the type-2
// filler dword. Returns 0 on any inconsistent range, so
// the caller fails closed instead of submitting a gap.
#define PNE_GPU_ENHANCE_PM4_NOP_OPCODE 0x10u
static inline int pne_gpu_enhance_encode_pad_nop(
    uint32_t* slot, uint32_t written, uint32_t reserved) {
  if (!slot || written > reserved) return 0;
  const uint32_t pad = reserved - written;
  if (pad == 0) return 1;
  if (pad == 1) {
    slot[written] = 0x80000000u;  // PM4 type-2 filler
    return 1;
  }
  slot[written] = (3u << 30) | ((pad - 2u) << 16) |
                  (PNE_GPU_ENHANCE_PM4_NOP_OPCODE << 8);
  for (uint32_t i = written + 1u; i < reserved; ++i)
    slot[i] = 0;
  return 1;
}

// Arm verdict for the enhance DCB. Exact written extents
// only (Set 15 of 25 reserved, Dispatch 7 of 9 reserved,
// device 2026-12-13) and both reserved tails NOP-padded:
// a short packet leaves a gap the GPU would parse as PM4,
// a long one overwrites the next slot. Either way the DCB
// must not reach the GPU.
static inline int pne_gpu_enhance_encode_ok(
    int32_t set_result, uint32_t set_extent,
    int32_t dispatch_result, uint32_t dispatch_extent,
    int pad_ok, int fence_ok, int guard_intact) {
  return set_result == 0 &&
         set_extent == PNE_GPU_ENHANCE_SET_WRITTEN_DWORDS &&
         dispatch_result == 0 &&
         dispatch_extent ==
             PNE_GPU_ENHANCE_DISPATCH_WRITTEN_DWORDS &&
         pad_ok && fence_ok && guard_intact;
}

// Exact first encode failure, for klog: a bare arm_failed
// left the console run ambiguous about which segment the
// driver rejected. "none" only when pne_gpu_enhance_encode_ok
// would arm. Order mirrors the DCB layout.
static inline const char* pne_gpu_enhance_encode_blocker(
    int32_t set_result, uint32_t set_extent,
    int32_t dispatch_result, uint32_t dispatch_extent,
    int pad_ok, int fence_ok, int guard_intact) {
  if (set_result != 0) return "gpu_enhance_encode_set_failed";
  if (set_extent != PNE_GPU_ENHANCE_SET_WRITTEN_DWORDS)
    return "gpu_enhance_encode_set_extent_mismatch";
  if (dispatch_result != 0)
    return "gpu_enhance_encode_dispatch_failed";
  if (dispatch_extent !=
      PNE_GPU_ENHANCE_DISPATCH_WRITTEN_DWORDS)
    return "gpu_enhance_encode_dispatch_extent_mismatch";
  if (!pad_ok) return "gpu_enhance_encode_pad_failed";
  if (!fence_ok) return "gpu_enhance_encode_fence_build_failed";
  if (!guard_intact) return "gpu_enhance_encode_guard_overwritten";
  return "none";
}

// Enhance arena low enough for the 32-bit user SGPR: the
// whole descriptor table (table offset 8192 in
// gnm_enhance_dispatch.h, one 16-byte V# at binding 0)
// must end below 4 GiB, not merely start below it.
#define PNE_GPU_ENHANCE_TABLE_OFFSET 8192u
#define PNE_GPU_ENHANCE_TABLE_BYTES 16u
static inline int pne_gpu_enhance_arena_low_enough(
    uint64_t arena_base) {
  return arena_base != 0 &&
         arena_base + PNE_GPU_ENHANCE_TABLE_OFFSET +
                 PNE_GPU_ENHANCE_TABLE_BYTES <=
             0x100000000ull;
}

#ifdef __cplusplus
}
#endif
