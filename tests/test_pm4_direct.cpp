// PM4-direct candidate encoder/validator host proof.
// Nothing here submits; gate must keep submit off.
#include <cassert>
#include <cstdint>
#include <cstdio>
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
  assert(ud[0] == 0xC0087600u);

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

  std::printf("pm4_direct ok dwords=%u packets=%u submit=0\n", n,
              packets);
  return 0;
}
