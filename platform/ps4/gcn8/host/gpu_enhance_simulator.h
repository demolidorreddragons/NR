#pragma once
#include <cstddef>
#include <cstdint>

namespace pne::gcn8 {

// Host-side execution of the embedded image_enhance compute
// shader (platform/ps4/gcn8/shaders/image_enhance.comp).
//
// This is a statement-by-statement transliteration of the
// GLSL source -- NOT a copy of the CPU reference in
// host/display_overlay.cpp. The host test runs this simulator
// over the self-test surface and compares the result against
// display_enhance_packed_pixel, so the two independent
// implementations (GLSL-derived vs CPU) must agree bit-exact
// on every pixel; any divergence is a bug in one of them,
// never a rounding tolerance.
//
// The simulator decodes its inputs from the exact bytes the
// device dispatch consumes: the 10-dword SET_SH_REG user-data
// DCB (table address + 7 inline push constants, in .comp
// order) and the 4-dword V# storage-buffer descriptor built
// by gnm_enhance_dispatch.h. It therefore also proves the
// host-built DCB/descriptor decode to the params the shader
// reads, and it executes the dispatch geometry (8x8 groups
// of 8x8 threads, the .comp gid formula) with an exact-once
// coverage check, so a wrong grid shows up as a coverage
// error instead of silently skipping pixels.
//
// What the simulator does NOT prove (host has no GPU): that
// the compiled .sb reads its push constants from the same
// SGPRs the DCB writes. That mapping is pinned separately:
// the .sb RSRC2 USER_SGPR count is 12 (gfx8 COMPUTE_PGM_RSRC2
// bits [1,5]), i.e. s0-s1 ring offsets, s2 descriptor-table
// pointer (32-bit, PTR_INDIRECTRESOURCETABLE startregister 2),
// s3-s9 the 7 inline push constants in .comp order, s10-s11
// the grid-size pointer the driver supplies at dispatch --
// the radv/ACO CS user-SGPR order in the pinned PSBC
// (28697f0) radv_shader_args.c. Workgroup ids and the
// scratch offset are ACO system SGPRs after the user range
// and are not counted in USER_SGPR. The host test asserts
// the RSRC2 decode and the DCB writes USER_DATA_2..9, i.e.
// exactly s2..s9.

enum class EnhanceSimError {
    none,
    null_input,
    bad_user_data_header,
    bad_user_data_offset,
    bad_table_address,
    bad_pixel_count,
    bad_param_range,
    bad_descriptor_word3,
    bad_descriptor_address,
    bad_descriptor_size,
    bad_descriptor_stride,
    bad_dispatch_dims,
    coverage_gap,
    coverage_overlap,
};

// Push constants + surface binding decoded from the DCB/V#.
struct EnhanceSimParams {
    std::uint32_t table_addr = 0;   // 32-bit, < 4 GiB
    std::uint32_t ten_bit = 0;
    std::uint32_t pixel_count = 0;
    std::uint32_t veil_reduction = 0;
    std::uint32_t vibrance = 0;
    std::uint32_t clarity = 0;
    std::uint32_t deep_blacks = 0;
    std::int32_t color_temperature = 0;
    std::uint32_t multiplier = 1;
    std::uint64_t surface_addr = 0;  // from the V#
    std::uint32_t surface_bytes = 0; // == num_records
};

// Decode the prepared user-data DCB (10 dwords) and V#
// descriptor (4 dwords) into the params the shader reads.
// Fail-closed on a bad SET_SH_REG header/offset, a table
// address that does not fit the 32-bit user SGPR, a zero
// pixel count, out-of-range enhance params, a V# whose
// word3 is not DST_SEL XYZW / NUM_FORMAT UINT / DATA_FORMAT
// 32, a surface address that is unaligned or >= 2^44, a
// non-multiple-of-4 or zero size, a nonzero stride, or a
// V# size that does not span exactly pixel_count uint32s.
EnhanceSimError decode_enhance_dispatch(
    const std::uint32_t user_data_dcb[10],
    const std::uint32_t descriptor[4],
    EnhanceSimParams* out) noexcept;

// One pixel through the .comp, exactly as written there:
// enhance_channel per channel (temperature, veil/clarity
// contrast, deep-blacks), then the vibrance pass. Integer
// math only; C++ and GLSL int division both truncate toward
// zero, and every intermediate fits in int32 (largest term
// ~(v-avg)*gain <= 1023*1600).
std::uint32_t simulate_enhance_pixel(
    std::uint32_t px, const EnhanceSimParams& params) noexcept;

// Execute the dispatch geometry over surface_io in place:
// groups_x*groups_y workgroups of local_x*local_y threads,
// gid per the .comp formula (GlobalInvocationID.x +
// GlobalInvocationID.y * local_x * groups_x). Threads with
// gid >= pixel_count return early, as in the shader. Fails
// closed (leaving the surface untouched) when a gid below
// pixel_count is hit twice or never (coverage_gap /
// coverage_overlap), or when the dims are zero/overflow.
EnhanceSimError simulate_enhance_dispatch(
    const EnhanceSimParams& params, std::uint32_t groups_x,
    std::uint32_t groups_y, std::uint32_t local_x,
    std::uint32_t local_y, std::uint32_t* surface_io) noexcept;

const char* enhance_sim_error_string(EnhanceSimError error) noexcept;

}  // namespace pne::gcn8
