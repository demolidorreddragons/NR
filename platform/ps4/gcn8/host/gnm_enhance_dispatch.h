#pragma once
#include <cstddef>
#include <cstdint>

namespace pne::gcn8 {

// Own-surface GPU dispatch of the embedded image_enhance
// shader: the first real compute dispatch, deliberately NOT
// on the display buffer. A 64x64 A2R10G10B10 surface in our
// own garlic arena is enhanced in place and verified on the
// CPU against display_enhance_packed_pixel, so a wrong
// descriptor/ABI shows up as a mismatch count in klog, never
// as a corrupted game image.
//
// Evidence chain (pinned OpenGNM 4b295ca / PSBC 28697f0,
// the revisions the shader workflow clones):
// - Descriptor table: PSBC standalone rule (libpsbc
//   psbc_compile.c) -- set 0, binding N at offset N*64,
//   storage buffer = 16-byte V#; table address in the 32-bit
//   user SGPR named by the PTR_INDIRECTRESOURCETABLE slot
//   (startregister 2 in the embedded image_enhance .sb).
// - V# layout: OpenGNM gnm_buffer.h (GnmBuffer, 0x10 bytes)
//   + Mesa ac_build_buffer_descriptor (stride 0 raw buffer:
//   desc[2] = size in bytes) + SQ_BUF_RSRC word3 fields
//   (amdgfxregs.h): DST_SEL XYZW, NUM_FORMAT UINT,
//   DATA_FORMAT 32 for a uint32 SSBO element.
// - User SGPRs: radv_shader_args.c CS order -- ring_offsets
//   s0-1, descriptor set pointer s2, then inline push
//   constants. image_enhance uses push dwords 2..8 (ten_bit,
//   pixel_count, veil, vibrance, clarity, deep_blacks,
//   color_temperature); RSRC2 user-SGPR count 12 =
//   2 ring + 1 table + 7 inline push + 2 workgroup ids,
//   which corroborates the layout. The first two push
//   dwords in the .comp are dummies and are never loaded.
// - User-data packet: SET_SH_REG to COMPUTE_USER_DATA_2
//   (0x00B908), encoding mirrors OpenGNM
//   setpersistentregisterrange (drawcommandbuffer.c /
//   driver_generic.c agree dword for dword).
// - SetCsShader/DispatchDirect are NOT hand-encoded: the
//   plugin calls the driver imports directly, because the
//   pinned OpenGNM's two hand encodings disagree
//   (driver_generic.c rewrites COMPUTE_NUM_THREAD_* with the
//   dispatch dims and uses DISPATCH_DIRECT count 2;
//   drawcommandbuffer.c emits count 4 + shader-type bit).
//   The 8x8 workgroup grid equals the 8x8 local size, so
//   both readings of the dims program identical registers.
// - DispatchDirect size is firmware-exact 9 dwords (header
//   + 3 dims + ordered-append + 4-dword NOP), NOT the 12 the
//   generic backend suggests: Sony firmware (mirrored by
//   shadPS4 HLE gnmdriver.cpp) requires size == 9 and
//   returns -1 otherwise. Device 2026-12-10/11: size 12
//   returned dispatch=-1 while SetCsShader (size 25, guard
//   size > 24) returned 0. The enhance arm DCB is therefore
//   25 + 10 + 9 + 6 = 50 dwords, fence at offset 44, no gap.
// - Fence: the device-proven EVENT_WRITE_EOP DCB
//   (gnm_gpu_probe.h), appended after the dispatch.
//
// Still unproven until the device log says otherwise: V#
// mtype/cache behaviour for a garlic RW surface (all zero
// here, the ac_build_raw_buffer_descriptor default), MUBUF
// bounds semantics with stride 0, and CPU visibility of GPU
// writes after the EOP fence. The self-test exists to prove
// exactly those, on our own memory only.

inline constexpr std::uint32_t kEnhanceSelfTestWidth = 64;
inline constexpr std::uint32_t kEnhanceSelfTestHeight = 64;
inline constexpr std::uint32_t kEnhanceSelfTestPixels =
    kEnhanceSelfTestWidth * kEnhanceSelfTestHeight;
inline constexpr std::uint32_t kEnhanceSelfTestGroupsX = 8;
inline constexpr std::uint32_t kEnhanceSelfTestGroupsY = 8;
// Arena layout inside the existing 2 MiB probe arena.
inline constexpr std::uint64_t kEnhanceSelfTestCodeOffset = 4096;
inline constexpr std::uint64_t kEnhanceSelfTestTableOffset = 8192;
inline constexpr std::uint64_t kEnhanceSelfTestSurfaceOffset = 12288;
inline constexpr std::uint32_t kEnhanceSelfTestUserDataDwords = 10;
inline constexpr std::uint32_t kEnhanceSelfTestDescriptorDwords = 4;
// Enhance arm DCB layout (plugin main.c, gpu_hook_arm_enhance):
// SetCsShader 25 + user-data SET_SH_REG 10 + DispatchDirect 9
// (firmware-exact size; 12 returns -1 on device) + EOP fence 6.
inline constexpr std::uint32_t kEnhanceArmSetCsShaderDwords = 25;
inline constexpr std::uint32_t kEnhanceArmDispatchDirectDwords = 9;
inline constexpr std::uint32_t kEnhanceArmFenceDwords = 6;
inline constexpr std::uint32_t kEnhanceArmDispatchOffset =
    kEnhanceArmSetCsShaderDwords + kEnhanceSelfTestUserDataDwords;
inline constexpr std::uint32_t kEnhanceArmFenceOffset =
    kEnhanceArmDispatchOffset + kEnhanceArmDispatchDirectDwords;
inline constexpr std::uint32_t kEnhanceArmTotalDwords =
    kEnhanceArmFenceOffset + kEnhanceArmFenceDwords;
// Fixed non-identity params (DisplayEnhanceParams ranges).
inline constexpr std::uint32_t kEnhanceSelfTestVeil = 40;
inline constexpr std::uint32_t kEnhanceSelfTestVibrance = 50;
inline constexpr std::uint32_t kEnhanceSelfTestClarity = 30;
inline constexpr std::uint32_t kEnhanceSelfTestDeepBlacks = 20;
inline constexpr std::int32_t kEnhanceSelfTestTemperature = 10;

enum class EnhanceDispatchError {
    none,
    null_input,
    bad_address,
    bad_size,
};

// 16-byte V# for a raw uint32 storage buffer (stride 0,
// num_records = size in bytes). Fail-closed on a null /
// unaligned / >= 2^44 surface address or zero/odd size.
EnhanceDispatchError build_enhance_buffer_descriptor(
    std::uint64_t surface_addr, std::uint32_t surface_bytes,
    std::uint32_t out_dwords[kEnhanceSelfTestDescriptorDwords]) noexcept;

// SET_SH_REG packet writing COMPUTE_USER_DATA_2..9: table
// address (32-bit, must be below 4 GiB) + the 7 inline push
// constants in .comp order. ten_bit is fixed 1 (A2R10G10B10
// self-test surface).
EnhanceDispatchError build_enhance_user_data_dcb(
    std::uint64_t table_addr,
    std::uint32_t out_dwords[kEnhanceSelfTestUserDataDwords]) noexcept;

// Deterministic varied A2R10G10B10 pattern (alpha cycles
// 0..3 so alpha preservation is checked too).
std::uint32_t enhance_selftest_pattern_pixel(
    std::uint32_t index) noexcept;

}  // namespace pne::gcn8
