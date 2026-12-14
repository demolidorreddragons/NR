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

// Complete a reserved slot tail without overwriting a
// driver NOP (device 2026-12-14, klog 49315662666): the
// driver itself fills the reserved slot with a NOP packet
// crossing the measured written extent -- Set packets
// 4+4+5 then NOP header at 13 landing exactly at 25,
// Dispatch 5 then NOP header at 40 landing exactly at 44 --
// writing only the NOP header and first body dword (extent
// 15/7) and leaving the rest of the NOP body untouched
// (sentinel). The old pad overwrote that NOP body with a
// second NOP header, and the validator tiling only the
// written extent rejected the crossing NOP as
// set_stream_invalid. This completes the driver NOP body
// with zeros (sentinel or zero body only; a nonzero body
// fails closed) and never touches its header. With no
// driver NOP (packets tile exactly to written), it pads as
// before. Any other crossing packet fails closed.
static inline int pne_gpu_enhance_encode_complete_tail(
    uint32_t* slot, uint32_t written, uint32_t reserved) {
  if (!slot || written > reserved) return 0;
  uint32_t i = 0;
  while (i < written) {
    const uint32_t h = slot[i];
    if (h == 0x80000000u) {  // type-2 filler
      ++i;
      continue;
    }
    if ((h & 0xc0000000u) != (3u << 30)) return 0;
    const uint32_t total = ((h >> 16) & 0x3fffu) + 2u;
    const uint32_t opcode = (h >> 8) & 0xffu;
    if (opcode == PNE_GPU_ENHANCE_PM4_NOP_OPCODE) {
      // Driver NOP: low byte 0, lands exactly at the
      // reserved end, body sentinel/zero only.
      if ((h & 0xffu) != 0u || i + total != reserved)
        return 0;
      for (uint32_t k = i + 1u; k < reserved; ++k) {
        if (slot[k] != 0u &&
            slot[k] != PNE_GPU_ENHANCE_ENCODE_SENTINEL)
          return 0;
        slot[k] = 0u;
      }
      return 1;
    }
    if (total < 2u || i + total > written) return 0;
    i += total;
  }
  if (i != written) return 0;
  return pne_gpu_enhance_encode_pad_nop(slot, written,
                                        reserved);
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

// DCB packet-stream validation, the second half of the arm
// verdict. Extents alone prove the driver wrote *something*
// of the right length; they do not prove it wrote PM4. A
// zeroed/garbage packet of extent 15/7 (the 2026-12-12
// disp=zero failure shape, had the return codes been 0)
// would have armed and submitted garbage to the GPU. Before
// arming, the whole 50-dword DCB must tile exactly as PM4:
// - Set segment [0,25) and Dispatch segment [35,44) tile
//   (full reserved slots; driver NOP tails included)
//   packet-by-packet (type-3, or single type-2 fillers),
//   no packet crossing its segment. Header low byte: bit0
//   is the predicate (must be 0, a predicated packet may
//   not execute), bit1 is the PM4 shader type and MUST be
//   1 (compute) on SET_SH_REG/DISPATCH_DIRECT -- device
//   2026-12-14 driver headers are c0027602/c0031502, and
//   the old low-byte==0 rule rejected every real driver
//   DCB as set_stream_invalid while our hand-built packets
//   (low byte 0) would have written graphics SH registers.
//   Bits 2..7 must be 0; other opcodes take low byte 0/2.
// - Reserved tails are exactly the NOP pads written above.
// - User-data [25,35) and fence [44,50) are byte-identical
//   to what the caller built (they are ours, not driver's).
// - Exactly one DISPATCH_DIRECT, groups == the self-test
//   grid; the last write to every register the dispatch
//   depends on (NUM_THREAD_X/Y/Z, PGM_LO/HI, RSRC1/2 and
//   USER_DATA_2..9, in DCB order across all segments)
//   equals the staged value, and each was written at
//   least once. Checking PGM_LO in the Set segment alone
//   let a SET_SH_REG in the Dispatch segment overwrite
//   PGM or the user-data table/push constants after our
//   packet and still arm; final-register equality closes
//   that. Predicated packets (low header byte nonzero)
//   are malformed here: a predicated SET_SH_REG may not
//   execute, so its writes prove nothing. SET_SH_REG
//   ranges must stay inside the compute SH window
//   (offset 0x200..0x27f, as pm4_direct.h validates).
// Unknown driver opcodes inside the Set/Dispatch segments
// are tolerated here (the driver may emit e.g. an
// EVENT_WRITE flush before dispatch; pm4_direct compare
// names them) -- malformed tiling is not.
#define PNE_GPU_ENHANCE_OP_DISPATCH_DIRECT 0x15u
#define PNE_GPU_ENHANCE_OP_NOP 0x10u
#define PNE_GPU_ENHANCE_OP_SET_SH_REG 0x76u
#define PNE_GPU_ENHANCE_PGM_LO_OFFSET 0x20cu

typedef struct PneGpuEnhanceDcbVerdict {
  int valid;
  uint32_t packets;
  const char* blocker;
} PneGpuEnhanceDcbVerdict;

// Register offsets (SH window, (reg - 0xB000) >> 2; map
// anchored in pm4_direct.h) whose final values the
// dispatch depends on, with the staged value each must
// hold: NUM_THREAD_X/Y/Z, PGM_LO/HI, RSRC1/2 from the
// stage registers, USER_DATA_2..9 from our user-data
// packet values.
#define PNE_GPU_ENHANCE_REG_NUM_THREAD_X 0x207u
#define PNE_GPU_ENHANCE_REG_PGM_LO 0x20cu
#define PNE_GPU_ENHANCE_REG_RSRC1 0x212u
#define PNE_GPU_ENHANCE_REG_USER_DATA_2 0x242u
#define PNE_GPU_ENHANCE_TRACKED_REGS 15u

typedef struct PneGpuEnhanceRegTrack {
  uint32_t offset[PNE_GPU_ENHANCE_TRACKED_REGS];
  uint32_t expected[PNE_GPU_ENHANCE_TRACKED_REGS];
  uint32_t value[PNE_GPU_ENHANCE_TRACKED_REGS];
  int seen[PNE_GPU_ENHANCE_TRACKED_REGS];
} PneGpuEnhanceRegTrack;

static inline void pne_gpu_enhance_reg_track_init(
    PneGpuEnhanceRegTrack* t, const uint32_t stage[7],
    const uint32_t user_data[PNE_GPU_ENHANCE_USER_DATA_DWORDS]) {
  const uint32_t offsets[PNE_GPU_ENHANCE_TRACKED_REGS] = {
      PNE_GPU_ENHANCE_REG_NUM_THREAD_X,
      PNE_GPU_ENHANCE_REG_NUM_THREAD_X + 1u,
      PNE_GPU_ENHANCE_REG_NUM_THREAD_X + 2u,
      PNE_GPU_ENHANCE_REG_PGM_LO,
      PNE_GPU_ENHANCE_REG_PGM_LO + 1u,
      PNE_GPU_ENHANCE_REG_RSRC1,
      PNE_GPU_ENHANCE_REG_RSRC1 + 1u,
      PNE_GPU_ENHANCE_REG_USER_DATA_2,
      PNE_GPU_ENHANCE_REG_USER_DATA_2 + 1u,
      PNE_GPU_ENHANCE_REG_USER_DATA_2 + 2u,
      PNE_GPU_ENHANCE_REG_USER_DATA_2 + 3u,
      PNE_GPU_ENHANCE_REG_USER_DATA_2 + 4u,
      PNE_GPU_ENHANCE_REG_USER_DATA_2 + 5u,
      PNE_GPU_ENHANCE_REG_USER_DATA_2 + 6u,
      PNE_GPU_ENHANCE_REG_USER_DATA_2 + 7u};
  const uint32_t expected[PNE_GPU_ENHANCE_TRACKED_REGS] = {
      stage[4], stage[5], stage[6], stage[0], stage[1],
      stage[2], stage[3],
      user_data[2], user_data[3], user_data[4], user_data[5],
      user_data[6], user_data[7], user_data[8], user_data[9]};
  for (uint32_t i = 0; i < PNE_GPU_ENHANCE_TRACKED_REGS; ++i) {
    t->offset[i] = offsets[i];
    t->expected[i] = expected[i];
    t->value[i] = 0;
    t->seen[i] = 0;
  }
}

static inline void pne_gpu_enhance_reg_track_write(
    PneGpuEnhanceRegTrack* t, uint32_t base,
    const uint32_t* values, uint32_t count) {
  for (uint32_t i = 0; i < PNE_GPU_ENHANCE_TRACKED_REGS; ++i) {
    if (t->offset[i] >= base &&
        t->offset[i] - base < count) {
      t->seen[i] = 1;
      t->value[i] = values[t->offset[i] - base];
    }
  }
}

// Tile [begin,end) as PM4 packets; count packets, find the
// dispatch packet index (or -1) and track SET_SH_REG
// last writes. Returns 1 on exact tiling, 0 on malformed
// tiling, 2 on an inexact NOP tail (pad). The caller tiles
// the FULL reserved slot: a driver NOP crossing the written
// extent is accepted only with opcode 0x10, low byte 0,
// landing exactly at the reserved end with an all-zero
// body; any other NOP (mid-stream, predicated, nonzero
// body, landing short/past) fails closed.
static inline int pne_gpu_enhance_dcb_tile(
    const uint32_t* dcb, uint32_t begin, uint32_t end,
    uint32_t* packets, int32_t* dispatch_at,
    PneGpuEnhanceRegTrack* track) {
  uint32_t i = begin;
  while (i < end) {
    const uint32_t h = dcb[i];
    if (h == 0x80000000u) {  // PM4 type-2 filler
      ++*packets;
      ++i;
      continue;
    }
    if ((h & 0xc0000000u) != (3u << 30)) return 0;
    const uint32_t total = ((h >> 16) & 0x3fffu) + 2u;
    if (total < 2u || i + total > end) return 0;
    const uint32_t opcode = (h >> 8) & 0xffu;
    // Low byte: predicate bit0 clear, bits 2..7 clear, and
    // compute shader-type bit1 set exactly where the packet
    // writes/dispatches compute state (device c0027602 /
    // c0031502). A graphics-typed SET_SH_REG proves no
    // compute register write, so it fails closed here.
    if (opcode == PNE_GPU_ENHANCE_OP_SET_SH_REG ||
        opcode == PNE_GPU_ENHANCE_OP_DISPATCH_DIRECT) {
      if ((h & 0xffu) != 2u) return 0;
    } else if ((h & 0xffu) != 0u && (h & 0xffu) != 2u) {
      return 0;
    }
    if (opcode == PNE_GPU_ENHANCE_OP_NOP) {
      if ((h & 0xffu) != 0u || i + total != end) return 2;
      for (uint32_t k = i + 1u; k < end; ++k)
        if (dcb[k] != 0u) return 2;
      ++*packets;
      i += total;
      continue;
    }
    if (opcode == PNE_GPU_ENHANCE_OP_DISPATCH_DIRECT) {
      if (*dispatch_at >= 0) return 0;  // exactly one
      *dispatch_at = (int32_t)i;
    } else if (opcode == PNE_GPU_ENHANCE_OP_SET_SH_REG) {
      if (total < 3u) return 0;
      const uint32_t base = dcb[i + 1];
      const uint32_t values = total - 2u;
      // Compute SH window only (pm4_direct.h): a range
      // escaping it writes registers this proof never
      // staged, or wraps past the window end.
      if (base < 0x200u || values > 0x280u - base) return 0;
      pne_gpu_enhance_reg_track_write(track, base, dcb + i + 2u,
                                      values);
    }
    ++*packets;
    i += total;
  }
  return i == end;
}

static inline PneGpuEnhanceDcbVerdict
pne_gpu_enhance_dcb_validate(
    const uint32_t* dcb,
    const uint32_t user_data[PNE_GPU_ENHANCE_USER_DATA_DWORDS],
    const uint32_t fence[PNE_GPU_ENHANCE_FENCE_DWORDS],
    uint32_t groups_x, uint32_t groups_y,
    const uint32_t stage_registers[7]) {
  PneGpuEnhanceDcbVerdict v;
  v.valid = 0;
  v.packets = 0;
  v.blocker = "gpu_enhance_dcb_input_missing";
  if (!dcb || !user_data || !fence || !groups_x || !groups_y ||
      !stage_registers || !stage_registers[0])
    return v;
  PneGpuEnhanceRegTrack track;
  pne_gpu_enhance_reg_track_init(&track, stage_registers,
                                 user_data);
  int32_t dispatch_at = -1;
  // Tile the full reserved slot (driver NOP crosses the
  // written extent; see complete_tail above).
  const int set_tile = pne_gpu_enhance_dcb_tile(
      dcb, 0, PNE_GPU_ENHANCE_SET_RESERVED_DWORDS, &v.packets,
      &dispatch_at, &track);
  if (set_tile != 1) {
    v.blocker = set_tile == 2
                    ? "gpu_enhance_dcb_pad_invalid"
                    : "gpu_enhance_dcb_set_stream_invalid";
    return v;
  }
  if (dispatch_at >= 0) {
    v.blocker = "gpu_enhance_dcb_dispatch_in_set_segment";
    return v;
  }
  for (uint32_t i = 0; i < PNE_GPU_ENHANCE_USER_DATA_DWORDS; ++i)
    if (dcb[PNE_GPU_ENHANCE_SET_RESERVED_DWORDS + i] !=
        user_data[i]) {
      v.blocker = "gpu_enhance_dcb_user_data_mismatch";
      return v;
    }
  // Our user-data packet executes between the segments:
  // its writes are the tracked state the Dispatch segment
  // must not overwrite.
  pne_gpu_enhance_reg_track_write(
      &track, PNE_GPU_ENHANCE_REG_USER_DATA_2, user_data + 2,
      PNE_GPU_ENHANCE_USER_DATA_DWORDS - 2u);
  ++v.packets;  // user-data packet
  const int dispatch_tile = pne_gpu_enhance_dcb_tile(
      dcb, PNE_GPU_ENHANCE_DISPATCH_OFFSET,
      PNE_GPU_ENHANCE_FENCE_OFFSET, &v.packets, &dispatch_at,
      &track);
  if (dispatch_tile != 1) {
    v.blocker = dispatch_tile == 2
                    ? "gpu_enhance_dcb_pad_invalid"
                    : "gpu_enhance_dcb_dispatch_stream_invalid";
    return v;
  }
  if (dispatch_at < 0) {
    v.blocker = "gpu_enhance_dcb_dispatch_missing";
    return v;
  }
  {
    const uint32_t d = (uint32_t)dispatch_at;
    const uint32_t total = ((dcb[d] >> 16) & 0x3fffu) + 2u;
    if (total < 5u || dcb[d + 1] != groups_x ||
        dcb[d + 2] != groups_y || dcb[d + 3] != 1u) {
      v.blocker = "gpu_enhance_dcb_dispatch_groups_mismatch";
      return v;
    }
  }
  // Final register state, last write wins across the whole
  // DCB: every register the dispatch depends on was
  // written and holds its staged value.
  for (uint32_t i = 0; i < PNE_GPU_ENHANCE_TRACKED_REGS; ++i) {
    if (!track.seen[i]) {
      v.blocker = "gpu_enhance_dcb_register_missing";
      return v;
    }
    if (track.value[i] != track.expected[i]) {
      v.blocker =
          track.offset[i] == PNE_GPU_ENHANCE_REG_PGM_LO
              ? "gpu_enhance_dcb_pgm_mismatch"
              : "gpu_enhance_dcb_register_mismatch";
      return v;
    }
  }
  for (uint32_t i = 0; i < PNE_GPU_ENHANCE_FENCE_DWORDS; ++i)
    if (dcb[PNE_GPU_ENHANCE_FENCE_OFFSET + i] != fence[i]) {
      v.blocker = "gpu_enhance_dcb_fence_mismatch";
      return v;
    }
  ++v.packets;  // fence packet
  v.valid = 1;
  v.blocker = "none";
  return v;
}

#ifdef __cplusplus
}
#endif
