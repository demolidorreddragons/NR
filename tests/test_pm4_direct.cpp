// PM4-direct candidate encoder/validator host proof.
// Nothing here submits; gate must keep submit off.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "pm4_direct.h"

int main() {
  const uint32_t stage[7] = {0x2000000u, 0, 0x1234u, 0x5678u,
                             8u, 8u, 1u};
  // Evidenced user-data packet shape: SET_SH_REG USER_DATA_2..9.
  uint32_t ud[10] = {};
  ud[0] = pne_pm4_pkt3_header(PNE_PM4_OP_SET_SH_REG, 9u);
  ud[1] = 0x242u;
  ud[2] = 0x80002000u;
  for (int i = 3; i < 10; ++i) ud[i] = (uint32_t)i;
  assert(ud[0] == 0xC0087602u);  // compute shader type, device c0027602

  uint32_t dcb[PNE_PM4_MAX_DCB_DWORDS] = {};
  const uint32_t n = pne_pm4_build_compute_dcb(
      stage, ud, 10, 8, 8, 1, 0x200000ull, 1, dcb,
      PNE_PM4_MAX_DCB_DWORDS);
  assert(n == 4u + 4u + 5u + 10u + 5u + 6u);
  uint32_t packets = 0;
  assert(pne_pm4_validate_dcb(dcb, n, &packets) == PNE_PM4_OK);
  assert(packets == 6u);
  // Register offsets anchored to repo evidence.
  assert(dcb[1] == 0x20cu);   // COMPUTE_PGM_LO 0xB830
  assert(dcb[5] == 0x212u);   // COMPUTE_PGM_RSRC1 0xB848
  assert(dcb[9] == 0x207u);   // COMPUTE_NUM_THREAD_X 0xB81C
  assert(dcb[14] == 0x242u);  // COMPUTE_USER_DATA_2 0xB908
  // Dispatch + fence tail.
  assert(((dcb[n - 11] >> 8) & 0xffu) ==
         PNE_PM4_OP_DISPATCH_DIRECT);
  assert(dcb[n - 10] == 8u && dcb[n - 9] == 8u &&
         dcb[n - 8] == 1u);
  assert(((dcb[n - 6] >> 8) & 0xffu) ==
         PNE_PM4_OP_EVENT_WRITE_EOP);

  // Fail-closed builds.
  uint32_t bad_stage[7] = {0, 0, 0, 0, 8, 8, 1};
  assert(pne_pm4_build_compute_dcb(bad_stage, ud, 10, 8, 8, 1,
                                   0x200000ull, 1, dcb,
                                   PNE_PM4_MAX_DCB_DWORDS) == 0);
  assert(pne_pm4_build_compute_dcb(stage, ud, 10, 0, 8, 1,
                                   0x200000ull, 1, dcb,
                                   PNE_PM4_MAX_DCB_DWORDS) == 0);
  assert(pne_pm4_build_compute_dcb(stage, ud, 9, 8, 8, 1,
                                   0x200000ull, 1, dcb,
                                   PNE_PM4_MAX_DCB_DWORDS) == 0);
  assert(pne_pm4_build_compute_dcb(stage, ud, 10, 8, 8, 1, 0, 1,
                                   dcb,
                                   PNE_PM4_MAX_DCB_DWORDS) == 0);
  assert(pne_pm4_build_compute_dcb(stage, nullptr, 10, 8, 8, 1,
                                   0x200000ull, 1, dcb,
                                   PNE_PM4_MAX_DCB_DWORDS) == 0);

  // Rebuild good, then corrupt: validator must reject.
  assert(pne_pm4_build_compute_dcb(stage, ud, 10, 8, 8, 1,
                                   0x200000ull, 1, dcb,
                                   PNE_PM4_MAX_DCB_DWORDS) == n);
  uint32_t copy[PNE_PM4_MAX_DCB_DWORDS];
  for (uint32_t i = 0; i < n; ++i) copy[i] = dcb[i];
  copy[0] ^= 0x100u;  // unknown opcode
  assert(pne_pm4_validate_dcb(copy, n, &packets) != PNE_PM4_OK);
  for (uint32_t i = 0; i < n; ++i) copy[i] = dcb[i];
  copy[1] = 0x100u;  // SH offset outside compute window
  assert(pne_pm4_validate_dcb(copy, n, &packets) != PNE_PM4_OK);
  assert(pne_pm4_validate_dcb(dcb, n - 1, &packets) != PNE_PM4_OK);
  assert(pne_pm4_validate_dcb(dcb, n + 1, &packets) != PNE_PM4_OK);
  assert(pne_pm4_validate_dcb(nullptr, n, &packets) ==
         PNE_PM4_NULL);

  // Gate: build only opt-in + fence; submit never.
  PnePm4GateInput gate{0, 0, 0, 0};
  assert(!pne_pm4_may_build_candidate(&gate));
  gate.opt_in = 1;
  assert(!pne_pm4_may_build_candidate(&gate));
  gate.fence_proven = 1;
  assert(pne_pm4_may_build_candidate(&gate));
  gate.enhance_selftest_proven = 1;
  gate.driver_encode_compared = 1;
  assert(!pne_pm4_may_submit(&gate));
  assert(!pne_pm4_may_submit(nullptr));

  // Driver-vs-candidate comparison: synthetic driver DCB in
  // the device layout (SetCsShader 25 reserved/15 written +
  // NOP pad, user-data 10, DispatchDirect 9 reserved/7
  // written + NOP pad, fence 6 = 50; device 2026-12-13).
  // The driver set packet is one contiguous SET_SH_REG
  // NUM_THREAD_X..RSRC2 and dispatch is flush + direct;
  // register-level compare must still agree everywhere.
  {
    uint32_t drv[50] = {};
    uint32_t m = 0;
    drv[m++] = pne_pm4_pkt3_header(PNE_PM4_OP_SET_SH_REG, 14u);
    drv[m++] = 0x207u;  // NUM_THREAD_X..RSRC2, 13 values
    drv[m++] = 8u; drv[m++] = 8u; drv[m++] = 1u;  // num thread
    drv[m++] = 0u; drv[m++] = 0u;
    drv[m++] = 0x2000000u; drv[m++] = 0u;  // PGM_LO/HI
    drv[m++] = 0u; drv[m++] = 0u; drv[m++] = 0u; drv[m++] = 0u;
    drv[m++] = 0x1234u; drv[m++] = 0x5678u;  // RSRC1/2
    assert(m == 15u);
    drv[m++] = pne_pm4_pkt3_header(PNE_PM4_OP_NOP, 9u);
    for (int i = 0; i < 9; ++i) drv[m++] = 0u;
    assert(m == 25u);
    for (int i = 0; i < 10; ++i) drv[m++] = ud[i];
    drv[m++] = pne_pm4_pkt3_header(PNE_PM4_OP_EVENT_WRITE, 1u);
    drv[m++] = 0x407u;  // CS partial flush candidate shape
    drv[m++] = pne_pm4_pkt3_header(PNE_PM4_OP_DISPATCH_DIRECT, 4u);
    drv[m++] = 8u; drv[m++] = 8u; drv[m++] = 1u; drv[m++] = 1u;  // driver initiator (device)
    assert(m == 42u);  // 35 + 7 written
    drv[m++] = pne_pm4_pkt3_header(PNE_PM4_OP_NOP, 1u);
    drv[m++] = 0u;
    for (uint32_t i = n - 6u; i < n; ++i) drv[m++] = dcb[i];
    assert(m == 50u);
    PnePm4Compare cmp;
    pne_pm4_compare_driver(drv, 50, dcb, n, &cmp);
    // Every compared field agrees, but the driver dispatch
    // slot carries an EVENT_WRITE flush the candidate does
    // not reproduce: not equivalence, named exactly. (The
    // old compare said "none" here.)
    assert(std::strcmp(cmp.blocker,
            "pm4_compare_driver_extra_packet") == 0);
    assert(cmp.driver_extra_packets == 1u);
    assert(cmp.driver_packets == 7u && cmp.candidate_packets == 6u);
    assert(cmp.driver_unknown_opcodes == 0u);
    // regs_matched counts driver-encoded registers only:
    // the 8 user-data values are copied by us into both
    // DCBs and must not inflate driver agreement.
    assert(cmp.regs_matched == 7u && cmp.regs_mismatched == 0u &&
           cmp.regs_missing == 0u);
    assert(cmp.user_data_exact && cmp.fence_exact &&
           cmp.dispatch_groups_match &&
           cmp.dispatch_initiator_match == 1);
    assert(cmp.first_mismatch_index == -1);
    // One register value differs: named, first index exact.
    uint32_t bad[50];
    for (int i = 0; i < 50; ++i) bad[i] = drv[i];
    bad[13] ^= 1u;  // driver RSRC1 value dword
    pne_pm4_compare_driver(bad, 50, dcb, n, &cmp);
    assert(std::strcmp(cmp.blocker,
                       "pm4_compare_regs_mismatch") == 0);
    assert(cmp.regs_mismatched == 1u &&
           cmp.first_mismatch_index == 6);
    // User-data packet absent from driver DCB: named as
    // user-data, not as driver register agreement loss.
    for (int i = 0; i < 50; ++i) bad[i] = drv[i];
    bad[25] = pne_pm4_pkt3_header(PNE_PM4_OP_NOP, 9u);
    pne_pm4_compare_driver(bad, 50, dcb, n, &cmp);
    assert(std::strcmp(cmp.blocker,
                       "pm4_compare_user_data_mismatch") == 0);
    assert(cmp.regs_missing == 0u && !cmp.user_data_exact);
    // Dispatch initiator differs: blocks equivalence.
    for (int i = 0; i < 50; ++i) bad[i] = drv[i];
    bad[41] = 0x42u;
    pne_pm4_compare_driver(bad, 50, dcb, n, &cmp);
    assert(cmp.dispatch_initiator_match == 0);
    assert(std::strcmp(cmp.blocker,
            "pm4_compare_dispatch_initiator_mismatch") == 0);
    // Last write wins: driver writes RSRC1 wrong early and
    // right later (inside the Set packet range) -- the GPU
    // sees the later value, so compare must too. Build a
    // driver stream with a second SET_SH_REG for RSRC1 in
    // place of the NOP pad head.
    for (int i = 0; i < 50; ++i) bad[i] = drv[i];
    bad[13] ^= 1u;  // early RSRC1 wrong
    bad[15] = pne_pm4_pkt3_header(PNE_PM4_OP_SET_SH_REG, 2u);
    bad[16] = 0x212u;  // COMPUTE_PGM_RSRC1
    bad[17] = 0x1234u;  // corrected value, last write
    bad[18] = pne_pm4_pkt3_header(PNE_PM4_OP_NOP, 6u);
    for (int i = 19; i < 25; ++i) bad[i] = 0u;
    pne_pm4_compare_driver(bad, 50, dcb, n, &cmp);
    assert(cmp.regs_mismatched == 0u && cmp.regs_matched == 7u);
    assert(std::strcmp(cmp.blocker,
            "pm4_compare_driver_extra_packet") == 0);
    // Dispatch groups differ.
    for (int i = 0; i < 50; ++i) bad[i] = drv[i];
    bad[38] = 9u;
    pne_pm4_compare_driver(bad, 50, dcb, n, &cmp);
    assert(std::strcmp(cmp.blocker,
            "pm4_compare_dispatch_groups_mismatch") == 0);
    assert(!cmp.dispatch_groups_match);
    // Fence differs.
    for (int i = 0; i < 50; ++i) bad[i] = drv[i];
    bad[49] ^= 1u;
    pne_pm4_compare_driver(bad, 50, dcb, n, &cmp);
    assert(std::strcmp(cmp.blocker,
                       "pm4_compare_fence_mismatch") == 0);
    assert(!cmp.fence_exact);
    // Unknown driver opcode: counted and blocks equivalence.
    for (int i = 0; i < 50; ++i) bad[i] = drv[i];
    bad[15] = pne_pm4_pkt3_header(0x2du, 9u);
    pne_pm4_compare_driver(bad, 50, dcb, n, &cmp);
    assert(cmp.driver_unknown_opcodes == 1u);
    assert(std::strcmp(cmp.blocker,
            "pm4_compare_driver_unknown_opcode") == 0);
    // Sentinel-filled (never encoded) driver DCB: malformed.
    for (int i = 0; i < 50; ++i) bad[i] = 0xA5A5A5A5u;
    pne_pm4_compare_driver(bad, 50, dcb, n, &cmp);
    assert(std::strcmp(cmp.blocker,
                       "pm4_compare_driver_malformed") == 0);
    // Invalid candidate / missing input fail closed.
    pne_pm4_compare_driver(drv, 50, bad, 50, &cmp);
    assert(std::strcmp(cmp.blocker,
                       "pm4_compare_candidate_invalid") == 0);
    pne_pm4_compare_driver(nullptr, 0, dcb, n, &cmp);
    assert(std::strcmp(cmp.blocker,
                       "pm4_compare_input_missing") == 0);
    // Comparison never authorizes submit.
    assert(!pne_pm4_may_submit(&gate));
  }

  std::printf("pm4_direct ok dwords=%u packets=%u submit=0\n", n,
              packets);
  return 0;
}
