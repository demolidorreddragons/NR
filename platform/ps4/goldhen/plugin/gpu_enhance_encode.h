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
// The sceGnmDispatchDirect footprint is NOT closable on
// the host: the pinned OpenGNM sources disagree (9 vs 12
// vs 13 dwords; see gnm_enhance_dispatch.h) and the size
// argument's unit (dwords vs bytes) is part of the same
// unknown. This header therefore does not guess a new
// footprint. It makes the next console run decisive and
// safe:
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

#define PNE_GPU_ENHANCE_SET_DWORDS 25u
#define PNE_GPU_ENHANCE_USER_DATA_DWORDS 10u
#define PNE_GPU_ENHANCE_DISPATCH_DWORDS 12u
#define PNE_GPU_ENHANCE_FENCE_DWORDS 6u
#define PNE_GPU_ENHANCE_DCB_DWORDS                       \
  (PNE_GPU_ENHANCE_SET_DWORDS +                          \
   PNE_GPU_ENHANCE_USER_DATA_DWORDS +                    \
   PNE_GPU_ENHANCE_DISPATCH_DWORDS +                     \
   PNE_GPU_ENHANCE_FENCE_DWORDS) /* 53 */
#define PNE_GPU_ENHANCE_DISPATCH_OFFSET                  \
  (PNE_GPU_ENHANCE_SET_DWORDS +                          \
   PNE_GPU_ENHANCE_USER_DATA_DWORDS) /* 35 */
#define PNE_GPU_ENHANCE_FENCE_OFFSET                     \
  (PNE_GPU_ENHANCE_DISPATCH_OFFSET +                     \
   PNE_GPU_ENHANCE_DISPATCH_DWORDS) /* 47 */
// Sentinel + guard: fill this many dwords at the arena
// base; the guard past the 53-dword DCB must survive.
#define PNE_GPU_ENHANCE_DCB_GUARD_DWORDS 64u
#define PNE_GPU_ENHANCE_ENCODE_SENTINEL 0xA5A5A5A5u
// Scratch size for the non-submitted candidate probe:
// larger than every candidate footprint, so an encoder
// that ignores the size argument still writes in bounds.
#define PNE_GPU_ENHANCE_PROBE_SCRATCH_DWORDS 32u

// Candidate sceGnmDispatchDirect size arguments for the
// diagnostic probe: the three footprint readings in
// dwords (9/12/13) and the same three in bytes
// (36/48/52). Exactly one reading should return 0 with a
// matching written extent on device.
static const uint32_t kPneGpuEnhanceDispatchSizeCandidates[] = {
    9u, 12u, 13u, 36u, 48u, 52u};
#define PNE_GPU_ENHANCE_DISPATCH_SIZE_CANDIDATES \
  (sizeof(kPneGpuEnhanceDispatchSizeCandidates) / \
   sizeof(kPneGpuEnhanceDispatchSizeCandidates[0]))

// Candidate sceGnmSetCsShader size arguments. Device
// 2026-12-12: size=25 returned 0 but wrote extent=15, so
// the budgeted 25-dword slot is not the driver's packet.
// Probe the observed extent (15), the budget (25) and both
// readings in bytes (60/100) into sentinel scratch, never
// submitted; the arm verdict above stays exact-25 until a
// console run proves the real footprint and the DCB layout
// is rebuilt around it.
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

// Arm verdict for the enhance DCB. Exact extents only: a
// short packet leaves sentinel/zero gap dwords the GPU
// would parse as PM4, a long one overwrites the fence.
// Either way the DCB must not reach the GPU.
static inline int pne_gpu_enhance_encode_ok(
    int32_t set_result, uint32_t set_extent,
    int32_t dispatch_result, uint32_t dispatch_extent,
    int fence_ok, int guard_intact) {
  return set_result == 0 &&
         set_extent == PNE_GPU_ENHANCE_SET_DWORDS &&
         dispatch_result == 0 &&
         dispatch_extent == PNE_GPU_ENHANCE_DISPATCH_DWORDS &&
         fence_ok && guard_intact;
}

// Exact first encode failure, for klog: a bare arm_failed
// left the console run ambiguous about which segment the
// driver rejected. "none" only when pne_gpu_enhance_encode_ok
// would arm. Order mirrors the DCB layout.
static inline const char* pne_gpu_enhance_encode_blocker(
    int32_t set_result, uint32_t set_extent,
    int32_t dispatch_result, uint32_t dispatch_extent,
    int fence_ok, int guard_intact) {
  if (set_result != 0) return "gpu_enhance_encode_set_failed";
  if (set_extent != PNE_GPU_ENHANCE_SET_DWORDS)
    return "gpu_enhance_encode_set_extent_mismatch";
  if (dispatch_result != 0)
    return "gpu_enhance_encode_dispatch_failed";
  if (dispatch_extent != PNE_GPU_ENHANCE_DISPATCH_DWORDS)
    return "gpu_enhance_encode_dispatch_extent_mismatch";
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
