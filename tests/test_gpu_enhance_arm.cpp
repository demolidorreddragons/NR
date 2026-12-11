// Host guard for the GPU enhance arm DCB (plugin main.c,
// gpu_hook_arm_enhance): the firmware-exact DispatchDirect
// size is 9 dwords, not 12. Device 2026-12-10/11 returned
// arm_failed stage=enhance set=0 dispatch=-1 with size 12:
// Sony firmware (mirrored by shadPS4 HLE gnmdriver.cpp,
// sceGnmDispatchDirect) requires size == 9 and returns -1
// otherwise, while SetCsShader (size 25, guard size > 24)
// returned 0. The 12 came from the pinned OpenGNM generic
// (host) backend, which only checks size < 12.
//
// This test pins the corrected arm layout -- SetCsShader 25
// + user-data SET_SH_REG 10 + DispatchDirect 9 + EOP fence 6
// = 50 dwords, fence at offset 44 with no gap -- and the
// dispatch geometry (8x8 groups of 8x8 threads cover exactly
// the 64x64 self-test surface). It does NOT call the driver
// and does NOT prove the GPU ran; only the device klog line
// `gpu_enhance_selftest ... mismatches=0` proves that.
#include "gnm_enhance_dispatch.h"
#include "gnm_gpu_probe.h"

#include <cassert>
#include <cstdio>

using namespace pne::gcn8;

int main() {
    // Firmware-exact DispatchDirect size; 12 is the bug.
    assert(kEnhanceArmDispatchDirectDwords == 9);
    assert(kEnhanceArmSetCsShaderDwords == 25);
    assert(kEnhanceArmFenceDwords == 6);
    // Layout arithmetic: no gap, no overlap.
    assert(kEnhanceArmDispatchOffset == 35);
    assert(kEnhanceArmDispatchOffset ==
           kEnhanceArmSetCsShaderDwords +
               kEnhanceSelfTestUserDataDwords);
    assert(kEnhanceArmFenceOffset == 44);
    assert(kEnhanceArmFenceOffset ==
           kEnhanceArmDispatchOffset +
               kEnhanceArmDispatchDirectDwords);
    assert(kEnhanceArmTotalDwords == 50);
    assert(kEnhanceArmTotalDwords ==
           kEnhanceArmFenceOffset + kEnhanceArmFenceDwords);

    // Dispatch geometry covers exactly the self-test surface.
    assert(kEnhanceSelfTestGroupsX == 8);
    assert(kEnhanceSelfTestGroupsY == 8);
    assert(kEnhanceSelfTestGroupsX * 8 == kEnhanceSelfTestWidth);
    assert(kEnhanceSelfTestGroupsY * 8 == kEnhanceSelfTestHeight);
    assert(kEnhanceSelfTestGroupsX * kEnhanceSelfTestGroupsY *
               8 * 8 ==
           kEnhanceSelfTestPixels);

    // A full 50-dword arm DCB assembles without overlap: the
    // user-data packet lands at 25, the EOP fence at 44.
    std::uint32_t dcb[kEnhanceArmTotalDwords] = {};
    assert(build_enhance_user_data_dcb(
               0x80002000ull,
               dcb + kEnhanceArmSetCsShaderDwords) ==
           EnhanceDispatchError::none);
    assert(dcb[25] == ((3u << 30) | (8u << 16) | (0x76u << 8)));
    assert(dcb[34] ==
           static_cast<std::uint32_t>(kEnhanceSelfTestTemperature));
    const std::uint64_t label = 0x80000000ull +
                                2ull * 1024 * 1024 - 8;
    assert(build_gpu_probe_fence_dcb(
               label, kGpuProbeFenceValue,
               dcb + kEnhanceArmFenceOffset) == GpuProbeError::none);
    // Fence head is the EVENT_WRITE_EOP packet, not dispatch
    // bytes: dispatch ends at 43, fence starts at 44.
    assert(dcb[44] == ((3u << 30) | (4u << 16) | (0x47u << 8)));
    assert(dcb[43] == 0);  // NOP tail zeroed by the arm code

    std::printf("gpu_enhance_arm ok dwords=50 dispatch=9\n");
    return 0;
}
