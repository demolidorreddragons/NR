#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

// PM4-direct candidate encoder/validator, shared by plugin
// main.c (C) and host tests. Inspired by direct-PM4 GPU work
// on PS4 (Garlic LLM class): build command packets ourselves
// instead of depending only on sceGnmDispatchDirect, whose
// footprint is still unproven on device (9/12/13 dwords).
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

static inline uint32_t pne_pm4_pkt3_header(uint32_t opcode,
                                           uint32_t body_dwords) {
  // PM4 count field = total dwords - 2 (header + count-1
  // body convention evidenced by SET_SH_REG count=8 for a
  // 10-dword packet and EOP count=4 for 6 dwords).
  return PNE_PM4_PKT3_TYPE | ((body_dwords - 1u) << 16) |
         (opcode << 8);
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
      (pkt[0] & 0xffu) != 0u)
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
  // DISPATCH_INITIATOR: COMPUTE_SHADER_EN (bit1). Candidate
  // value, unproven on device; gate keeps submit off.
  out[n++] = 2u;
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
// truncated packet, nonzero predicate byte or trailing
// dword fails closed.
static inline PnePm4Error pne_pm4_validate_dcb(
    const uint32_t* dcb, uint32_t dwords, uint32_t* packets) {
  if (!dcb || !packets) return PNE_PM4_NULL;
  *packets = 0;
  if (dwords == 0) return PNE_PM4_TOO_SMALL;
  uint32_t i = 0;
  int saw_dispatch = 0, saw_fence = 0;
  while (i < dwords) {
    const uint32_t h = dcb[i];
    if ((h & 0xc0000000u) != PNE_PM4_PKT3_TYPE || (h & 0xffu) != 0u)
      return PNE_PM4_BAD_PACKET;
    const uint32_t opcode = (h >> 8) & 0xffu;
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
