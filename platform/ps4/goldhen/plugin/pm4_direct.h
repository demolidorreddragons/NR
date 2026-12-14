#pragma once
#include <stdint.h>
#include <string.h>
#ifdef __cplusplus
extern "C" {
#endif

// PM4-direct candidate encoder/validator, shared by plugin
// main.c (C) and host tests. Inspired by direct-PM4 GPU work
// on PS4 (Garlic LLM class): build command packets ourselves
// instead of depending only on sceGnmDispatchDirect
// (device 2026-12-13: reserved 9, written 7).
//
// Honesty boundary: SET_SH_REG (0x76) and EVENT_WRITE_EOP
// (0x47) encodings and the COMPUTE_USER_DATA_2 offset are
// already evidenced in this repo (gnm_enhance_dispatch.cpp,
// gnm_gpu_probe.cpp, device-proven fence). The compute
// register offsets below follow the GFX8 SH map anchored by
// repo evidence (COMPUTE_PGM_RSRC2=0xB84C,
// COMPUTE_TMPRING_SIZE=0xB860, COMPUTE_USER_DATA_0=0xB900),
// and DISPATCH_DIRECT (0x15) is the standard PM4 opcode.
// None of the hand-encoded dispatch has run on device yet:
// the gate below therefore NEVER authorizes submit. It only
// authorizes building/validating/logging a candidate DCB in
// scratch memory, so the next console run can compare it
// dword-for-dword with the driver encoder output
// (gpu_enhance_encode_probe) before any submit path exists.

#define PNE_PM4_PKT3_TYPE (3u << 30)
#define PNE_PM4_OP_NOP 0x10u
#define PNE_PM4_OP_DISPATCH_DIRECT 0x15u
#define PNE_PM4_OP_EVENT_WRITE_EOP 0x47u
#define PNE_PM4_OP_EVENT_WRITE 0x46u
#define PNE_PM4_OP_SET_SH_REG 0x76u

// GFX8 SH register byte addresses (see header note).
#define PNE_PM4_REG_COMPUTE_NUM_THREAD_X 0xB81Cu
#define PNE_PM4_REG_COMPUTE_PGM_LO 0xB830u
#define PNE_PM4_REG_COMPUTE_PGM_RSRC1 0xB848u
#define PNE_PM4_REG_COMPUTE_USER_DATA_0 0xB900u
#define PNE_PM4_SH_REG_BASE 0xB000u

// Candidate DCB: PGM_LO/HI (4) + RSRC1/2 (4) +
// NUM_THREAD_X/Y/Z (5) + user-data packet (caller, <=18) +
// DISPATCH_DIRECT (5) + EOP fence (6).
#define PNE_PM4_MAX_USER_DATA_DWORDS 18u
#define PNE_PM4_MAX_DCB_DWORDS \
  (4u + 4u + 5u + PNE_PM4_MAX_USER_DATA_DWORDS + 5u + 6u)

typedef enum PnePm4Error {
  PNE_PM4_OK = 0,
  PNE_PM4_NULL,
  PNE_PM4_TOO_SMALL,
  PNE_PM4_BAD_STAGE_REGS,
  PNE_PM4_BAD_USER_DATA,
  PNE_PM4_BAD_GROUPS,
  PNE_PM4_BAD_LABEL,
  PNE_PM4_BAD_PACKET,
  PNE_PM4_TRAILING,
} PnePm4Error;

// Header low byte: bit0 predicate, bit1 shader type
// (1 = compute). Device 2026-12-14: driver SetCsShader /
// DispatchDirect headers are c0027602 / c0031502; the old
// low-byte-0 candidate (c0027600) compared
// driver_malformed and, if ever submitted, its SET_SH_REG
// packets would have targeted graphics SH registers.
#define PNE_PM4_SHADER_TYPE_COMPUTE 2u
static inline uint32_t pne_pm4_pkt3_header(uint32_t opcode,
                                           uint32_t body_dwords) {
  // PM4 count field = total dwords - 2 (header + count-1
  // body convention evidenced by SET_SH_REG count=8 for a
  // 10-dword packet and EOP count=4 for 6 dwords).
  const uint32_t shader_type =
      (opcode == PNE_PM4_OP_SET_SH_REG ||
       opcode == PNE_PM4_OP_DISPATCH_DIRECT)
          ? PNE_PM4_SHADER_TYPE_COMPUTE
          : 0u;
  return PNE_PM4_PKT3_TYPE | ((body_dwords - 1u) << 16) |
         (opcode << 8) | shader_type;
}

static inline uint32_t pne_pm4_sh_offset(uint32_t reg) {
  return (reg - PNE_PM4_SH_REG_BASE) >> 2;
}

// Validate one SET_SH_REG packet: exact header/count, SH
// offset inside the compute window, values present.
static inline PnePm4Error pne_pm4_validate_set_sh_reg(
    const uint32_t* pkt, uint32_t dwords, uint32_t* consumed) {
  if (!pkt || !consumed) return PNE_PM4_NULL;
  *consumed = 0;
  if (dwords < 3u) return PNE_PM4_TOO_SMALL;
  const uint32_t count = (pkt[0] >> 16) & 0x3fffu;
  const uint32_t total = count + 2u;
  if ((pkt[0] & 0xc0000000u) != PNE_PM4_PKT3_TYPE ||
      ((pkt[0] >> 8) & 0xffu) != PNE_PM4_OP_SET_SH_REG ||
      (pkt[0] & 0xffu) != PNE_PM4_SHADER_TYPE_COMPUTE)
    return PNE_PM4_BAD_PACKET;
  if (total < 3u || total > dwords) return PNE_PM4_TOO_SMALL;
  // Register offset must land in COMPUTE SH window
  // 0xB800..0xB9FF (offset 0x200..0x27f) and the written
  // range must stay inside it.
  const uint32_t off = pkt[1];
  const uint32_t values = total - 2u;
  if (off < 0x200u || off + values > 0x280u)
    return PNE_PM4_BAD_PACKET;
  *consumed = total;
  return PNE_PM4_OK;
}

// Build candidate compute DCB. stage_regs is the evidenced
// 7-dword GnmCsStageRegisters image (pgm lo/hi, rsrc1/2,
// num_thread x/y/z). user_data is a prebuilt SET_SH_REG
// packet (validated here). label/value form the proven EOP
// fence. Returns dwords written, 0 on any failure (nothing
// partial is left valid: out is zeroed first).
static inline uint32_t pne_pm4_build_compute_dcb(
    const uint32_t stage_regs[7], const uint32_t* user_data,
    uint32_t user_data_dwords, uint32_t groups_x,
    uint32_t groups_y, uint32_t groups_z, uint64_t label_addr,
    uint64_t label_value, uint32_t* out, uint32_t out_dwords) {
  if (!stage_regs || !user_data || !out) return 0;
  for (uint32_t i = 0; i < out_dwords; ++i) out[i] = 0;
  if (stage_regs[0] == 0 || stage_regs[1] != 0) return 0;
  if (stage_regs[4] == 0 || stage_regs[4] > 1024u ||
      stage_regs[5] == 0 || stage_regs[5] > 1024u ||
      stage_regs[6] == 0 || stage_regs[6] > 1024u)
    return 0;
  if (groups_x == 0 || groups_y == 0 || groups_z == 0 ||
      groups_x > 65535u || groups_y > 65535u ||
      groups_z > 65535u)
    return 0;
  if (label_addr == 0 || (label_addr & 7u) != 0 ||
      label_addr >= (1ull << 48) || label_value == 0)
    return 0;
  uint32_t consumed = 0;
  if (pne_pm4_validate_set_sh_reg(user_data, user_data_dwords,
                                  &consumed) != PNE_PM4_OK ||
      consumed != user_data_dwords ||
      user_data_dwords > PNE_PM4_MAX_USER_DATA_DWORDS)
    return 0;
  const uint32_t total = 4u + 4u + 5u + user_data_dwords + 5u + 6u;
  if (out_dwords < total) return 0;
  uint32_t n = 0;
  out[n++] = pne_pm4_pkt3_header(PNE_PM4_OP_SET_SH_REG, 3u);
  out[n++] = pne_pm4_sh_offset(PNE_PM4_REG_COMPUTE_PGM_LO);
  out[n++] = stage_regs[0];
  out[n++] = stage_regs[1];
  out[n++] = pne_pm4_pkt3_header(PNE_PM4_OP_SET_SH_REG, 3u);
  out[n++] = pne_pm4_sh_offset(PNE_PM4_REG_COMPUTE_PGM_RSRC1);
  out[n++] = stage_regs[2];
  out[n++] = stage_regs[3];
  out[n++] = pne_pm4_pkt3_header(PNE_PM4_OP_SET_SH_REG, 4u);
  out[n++] = pne_pm4_sh_offset(PNE_PM4_REG_COMPUTE_NUM_THREAD_X);
  out[n++] = stage_regs[4];
  out[n++] = stage_regs[5];
  out[n++] = stage_regs[6];
  for (uint32_t i = 0; i < user_data_dwords; ++i)
    out[n++] = user_data[i];
  out[n++] = pne_pm4_pkt3_header(PNE_PM4_OP_DISPATCH_DIRECT, 4u);
  out[n++] = groups_x;
  out[n++] = groups_y;
  out[n++] = groups_z;
  // DISPATCH_INITIATOR: driver value 1 (device 2026-12-14
  // disp dword: groups 8/8/1, initiator 1; the candidate's
  // old 2 compared initiator_mismatch). Diagnostic only:
  // matching the driver here does not qualify submit --
  // may_submit stays 0 behind every other gate.
  out[n++] = 1u;
  out[n++] = pne_pm4_pkt3_header(PNE_PM4_OP_EVENT_WRITE_EOP, 5u);
  out[n++] = 0x14u | (5u << 8);  // CACHE_FLUSH_AND_INV_TS, TS
  out[n++] = (uint32_t)label_addr;
  out[n++] = (uint32_t)((label_addr >> 32) & 0xffffu) |
             (3u << 24) | (2u << 29);
  out[n++] = (uint32_t)label_value;
  out[n++] = (uint32_t)(label_value >> 32);
  return n == total ? n : 0;
}

// Validate a whole candidate DCB packet-by-packet. Only the
// four opcodes above are accepted; any unknown opcode,
// truncated packet, predicated/graphics-typed compute
// packet or trailing dword fails closed.
static inline PnePm4Error pne_pm4_validate_dcb(
    const uint32_t* dcb, uint32_t dwords, uint32_t* packets) {
  if (!dcb || !packets) return PNE_PM4_NULL;
  *packets = 0;
  if (dwords == 0) return PNE_PM4_TOO_SMALL;
  uint32_t i = 0;
  int saw_dispatch = 0, saw_fence = 0;
  while (i < dwords) {
    const uint32_t h = dcb[i];
    if ((h & 0xc0000000u) != PNE_PM4_PKT3_TYPE)
      return PNE_PM4_BAD_PACKET;
    const uint32_t opcode = (h >> 8) & 0xffu;
    const uint32_t want_low =
        (opcode == PNE_PM4_OP_SET_SH_REG ||
         opcode == PNE_PM4_OP_DISPATCH_DIRECT)
            ? PNE_PM4_SHADER_TYPE_COMPUTE
            : 0u;
    if ((h & 0xffu) != want_low) return PNE_PM4_BAD_PACKET;
    const uint32_t total = ((h >> 16) & 0x3fffu) + 2u;
    if (total < 2u || i + total > dwords) return PNE_PM4_TOO_SMALL;
    if (saw_fence) return PNE_PM4_TRAILING;
    switch (opcode) {
      case PNE_PM4_OP_SET_SH_REG: {
        uint32_t consumed = 0;
        PnePm4Error e = pne_pm4_validate_set_sh_reg(
            dcb + i, dwords - i, &consumed);
        if (e != PNE_PM4_OK || consumed != total) return e;
        break;
      }
      case PNE_PM4_OP_DISPATCH_DIRECT:
        if (total != 5u || saw_dispatch) return PNE_PM4_BAD_PACKET;
        if (dcb[i + 1] == 0 || dcb[i + 2] == 0 || dcb[i + 3] == 0)
          return PNE_PM4_BAD_GROUPS;
        saw_dispatch = 1;
        break;
      case PNE_PM4_OP_EVENT_WRITE_EOP:
        if (total != 6u || !saw_dispatch) return PNE_PM4_BAD_PACKET;
        saw_fence = 1;
        break;
      case PNE_PM4_OP_NOP:
        break;
      default:
        return PNE_PM4_BAD_PACKET;
    }
    i += total;
    ++*packets;
  }
  if (!saw_dispatch || !saw_fence) return PNE_PM4_BAD_PACKET;
  return PNE_PM4_OK;
}

// Driver-vs-candidate comparison (host-provable, device
// decisive): walk both DCBs packet by packet and compare at
// register level, because the driver SetCsShader packet
// (25 dwords) need not split registers the way the candidate
// does -- a wider driver SET_SH_REG covering a candidate
// register still counts. Unknown driver opcodes are counted,
// never guessed; a malformed driver stream stops the walk
// and is named. This comparison authorizes nothing: submit
// stays gated off (below) whatever it reports; its job is to
// make one console run say exactly which candidate dwords
// the driver encoder agrees with.
typedef struct PnePm4Compare {
  uint32_t driver_packets;
  uint32_t candidate_packets;
  uint32_t driver_unknown_opcodes;
  // Driver packets the candidate does not reproduce at all
  // (e.g. an EVENT_WRITE flush before dispatch): agreement
  // on the compared packets is then not equivalence.
  uint32_t driver_extra_packets;
  // Candidate SH values the DRIVER agrees with. User-data
  // registers are excluded: that packet is copied verbatim
  // into both DCBs by us, so counting it would inflate
  // driver agreement by 8 with zero driver evidence;
  // user_data_exact below reports it separately.
  uint32_t regs_matched;
  uint32_t regs_mismatched;  // present in driver, different
  uint32_t regs_missing;     // no driver SET_SH_REG covers it
  int user_data_exact;       // USER_DATA packet regs all matched
  int fence_exact;           // EOP packet dword-identical
  int dispatch_groups_match; // driver dispatch body[0..2]
  int32_t dispatch_initiator_match;  // -1 unknown, 0/1 compared
  int32_t first_mismatch_index;      // candidate dword, -1 none
  const char* blocker;
} PnePm4Compare;

// One packet step: total dwords, or 0 when malformed.
static inline uint32_t pne_pm4_packet_total(const uint32_t* pkt,
                                            uint32_t dwords) {
  if (!pkt || dwords < 2u) return 0;
  // Driver stream: predicate bit0 / bits 2..7 clear;
  // shader-type bit1 may be set (device c0027602).
  if ((pkt[0] & 0xc0000000u) != PNE_PM4_PKT3_TYPE ||
      ((pkt[0] & 0xffu) != 0u &&
       (pkt[0] & 0xffu) != PNE_PM4_SHADER_TYPE_COMPUTE))
    return 0;
  const uint32_t total = ((pkt[0] >> 16) & 0x3fffu) + 2u;
  return total <= dwords ? total : 0;
}

// Driver value for one SH register offset, scanning every
// driver SET_SH_REG packet (any split). Last write wins,
// as on the GPU: an early stale write the driver later
// overwrites must not count as agreement (or disagreement).
// 1 when covered.
static inline int pne_pm4_driver_reg_value(
    const uint32_t* driver, uint32_t driver_dwords,
    uint32_t offset, uint32_t* value) {
  uint32_t i = 0;
  int covered = 0;
  while (i < driver_dwords) {
    const uint32_t total =
        pne_pm4_packet_total(driver + i, driver_dwords - i);
    if (!total) return 0;  // malformed: no trustworthy value
    if (((driver[i] >> 8) & 0xffu) == PNE_PM4_OP_SET_SH_REG &&
        total >= 3u) {
      const uint32_t base = driver[i + 1];
      const uint32_t values = total - 2u;
      if (offset >= base && offset - base < values) {
        *value = driver[i + 2u + (offset - base)];
        covered = 1;
      }
    }
    i += total;
  }
  return covered;
}

static inline void pne_pm4_compare_driver(
    const uint32_t* driver, uint32_t driver_dwords,
    const uint32_t* candidate, uint32_t candidate_dwords,
    PnePm4Compare* out) {
  if (!out) return;
  memset(out, 0, sizeof(*out));
  out->dispatch_initiator_match = -1;
  out->first_mismatch_index = -1;
  out->blocker = "pm4_compare_input_missing";
  if (!driver || !candidate || !driver_dwords ||
      !candidate_dwords)
    return;
  uint32_t cand_packets = 0;
  if (pne_pm4_validate_dcb(candidate, candidate_dwords,
                           &cand_packets) != PNE_PM4_OK) {
    out->blocker = "pm4_compare_candidate_invalid";
    return;
  }
  out->candidate_packets = cand_packets;
  // Driver walk: count packets/unknown opcodes, locate the
  // dispatch + fence packets. Malformed stops the walk.
  uint32_t drv_dispatch = 0, drv_fence = 0;
  int drv_malformed = 0;
  for (uint32_t i = 0; i < driver_dwords;) {
    const uint32_t total =
        pne_pm4_packet_total(driver + i, driver_dwords - i);
    if (!total) { drv_malformed = 1; break; }
    const uint32_t opcode = (driver[i] >> 8) & 0xffu;
    ++out->driver_packets;
    if (opcode == PNE_PM4_OP_DISPATCH_DIRECT && !drv_dispatch)
      drv_dispatch = i + 1u;  // stored +1: 0 means absent
    else if (opcode == PNE_PM4_OP_EVENT_WRITE_EOP && !drv_fence)
      drv_fence = i + 1u;
    else if (opcode == PNE_PM4_OP_EVENT_WRITE)
      ++out->driver_extra_packets;
    else if (opcode != PNE_PM4_OP_SET_SH_REG &&
             opcode != PNE_PM4_OP_NOP &&
             opcode != PNE_PM4_OP_DISPATCH_DIRECT &&
             opcode != PNE_PM4_OP_EVENT_WRITE_EOP) {
      ++out->driver_unknown_opcodes;
      ++out->driver_extra_packets;
    }
    i += total;
  }
  // Candidate walk: register-level compare + tail packets.
  int user_data_seen = 0, user_data_ok = 1;
  for (uint32_t i = 0; i < candidate_dwords;) {
    const uint32_t total = pne_pm4_packet_total(
        candidate + i, candidate_dwords - i);
    const uint32_t opcode = (candidate[i] >> 8) & 0xffu;
    if (opcode == PNE_PM4_OP_SET_SH_REG) {
      const uint32_t base = candidate[i + 1];
      const int is_user_data =
          base >= pne_pm4_sh_offset(PNE_PM4_REG_COMPUTE_USER_DATA_0);
      if (is_user_data) user_data_seen = 1;
      for (uint32_t v = 0; v + 2u < total; ++v) {
        uint32_t drv_value = 0;
        const int covered = pne_pm4_driver_reg_value(
            driver, driver_dwords, base + v, &drv_value);
        if (!covered) {
          if (!is_user_data) ++out->regs_missing;
          if (is_user_data) user_data_ok = 0;
          if (out->first_mismatch_index < 0)
            out->first_mismatch_index = (int32_t)(i + 2u + v);
        } else if (drv_value != candidate[i + 2u + v]) {
          if (!is_user_data) ++out->regs_mismatched;
          if (is_user_data) user_data_ok = 0;
          if (out->first_mismatch_index < 0)
            out->first_mismatch_index = (int32_t)(i + 2u + v);
        } else if (!is_user_data) {
          ++out->regs_matched;
        }
      }
    } else if (opcode == PNE_PM4_OP_DISPATCH_DIRECT &&
               drv_dispatch) {
      const uint32_t d = drv_dispatch - 1u;
      const uint32_t dtotal = pne_pm4_packet_total(
          driver + d, driver_dwords - d);
      out->dispatch_groups_match =
          dtotal >= 4u && driver[d + 1] == candidate[i + 1] &&
          driver[d + 2] == candidate[i + 2] &&
          driver[d + 3] == candidate[i + 3];
      if (!out->dispatch_groups_match &&
          out->first_mismatch_index < 0)
        out->first_mismatch_index = (int32_t)(i + 1u);
      if (dtotal >= 5u)
        out->dispatch_initiator_match =
            driver[d + 4] == candidate[i + 4] ? 1 : 0;
    } else if (opcode == PNE_PM4_OP_EVENT_WRITE_EOP &&
               drv_fence) {
      const uint32_t d = drv_fence - 1u;
      const uint32_t dtotal = pne_pm4_packet_total(
          driver + d, driver_dwords - d);
      out->fence_exact = dtotal == total;
      for (uint32_t v = 0; out->fence_exact && v < total; ++v)
        if (driver[d + v] != candidate[i + v]) {
          out->fence_exact = 0;
          if (out->first_mismatch_index < 0)
            out->first_mismatch_index = (int32_t)(i + v);
        }
    }
    i += total;
  }
  out->user_data_exact = user_data_seen && user_data_ok;
  if (drv_malformed)
    out->blocker = "pm4_compare_driver_malformed";
  else if (!drv_dispatch)
    out->blocker = "pm4_compare_driver_no_dispatch";
  else if (out->regs_mismatched)
    out->blocker = "pm4_compare_regs_mismatch";
  else if (out->regs_missing)
    out->blocker = "pm4_compare_regs_missing";
  else if (!out->user_data_exact)
    out->blocker = "pm4_compare_user_data_mismatch";
  else if (!out->dispatch_groups_match)
    out->blocker = "pm4_compare_dispatch_groups_mismatch";
  else if (out->dispatch_initiator_match != 1)
    // Unknown (-1: driver packet too short to carry an
    // initiator) blocks equivalence exactly like a mismatch:
    // compare=none must mean every compared field agreed.
    out->blocker = "pm4_compare_dispatch_initiator_mismatch";
  else if (!drv_fence || !out->fence_exact)
    out->blocker = "pm4_compare_fence_mismatch";
  else if (out->driver_unknown_opcodes)
    out->blocker = "pm4_compare_driver_unknown_opcode";
  else if (out->driver_extra_packets)
    // Extra driver work the candidate does not reproduce
    // (e.g. the EVENT_WRITE flush in the dispatch slot):
    // agreement on the compared packets is not equivalence,
    // and a future PM4 submit must reproduce that packet
    // first -- named here so one console run decides it.
    out->blocker = "pm4_compare_driver_extra_packet";
  else
    out->blocker = "none";
}

// Gate: building/logging a candidate is allowed only behind
// the existing proofs; submit is NEVER authorized by this
// header. Device comparison with the driver encoder plus a
// fence-proven scratch submit are separate future proofs.
typedef struct PnePm4GateInput {
  int opt_in;
  int fence_proven;
  int enhance_selftest_proven;
  int driver_encode_compared;
} PnePm4GateInput;

static inline int pne_pm4_may_build_candidate(
    const PnePm4GateInput* in) {
  return in && in->opt_in && in->fence_proven;
}
static inline int pne_pm4_may_submit(const PnePm4GateInput* in) {
  (void)in;
  return 0;  // unproven on device; fail closed
}

#ifdef __cplusplus
}
#endif
