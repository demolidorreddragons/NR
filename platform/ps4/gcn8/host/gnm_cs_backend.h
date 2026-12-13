#pragma once
#include <cstddef>
#include <cstdint>

namespace pne::gcn8 {

// Host-side GNM compute backend contract, built only from the
// pinned OpenGNM sources in opengnm/ (headers + driver_generic.c
// + drawcommandbuffer.c). It constructs exactly what the device
// layer will hand to sceGnmSetCsShader / sceGnmDispatchDirect /
// sceGnmDrawCmdSetPointerUserData; it issues nothing itself.
//
// Evidence:
// - GnmCsStageRegisters is 7 dwords: computepgmlo/hi,
//   computepgmrsrc1/2, computenumthreadx/y/z
//   (opengnm/include/gnm_shader.h). sceGnmCsRegsSetAddress sets
//   lo = addr >> 8, hi = addr >> 40; sceGnmSetCsShader rejects
//   hi != 0 and reserves 25 cmdbuf dwords, writing 15
//   (device 2026-12-13; opengnm/src/driver_generic.c).
// - sceGnmDispatchDirect reserves exactly 9 cmdbuf dwords
//   (size=12 rejected -1 on device), writes 7, and programs
//   the dispatch dims + DISPATCH_DIRECT. Unwritten reserved
//   tails are NOP-padded by the caller before submit.
// - Every embedded stage .sb carries exactly one input usage
//   slot: PTR_INDIRECTRESOURCETABLE (0x1c), apislot 0,
//   startregister 2 (tools/validate_psbc_sb.py layout; slot
//   struct in gnm_shader.h). The indirect resource table
//   address therefore goes to COMPUTE_USER_DATA_2
//   (R_00B908; user-data base R_00B900 in drawcommandbuffer.c)
//   as one 32-bit dword (resource_table_contract.h).
// Fence/arena/submission/blit planning lives in
// gnm_device_layer.h; scratch/hook gating in
// gnm_submit_gate.h. Nothing here dispatches.

struct SbCsRegisters {
    std::uint32_t rsrc1 = 0;
    std::uint32_t rsrc2 = 0;
    std::uint32_t num_thread_x = 0;
    std::uint32_t num_thread_y = 0;
    std::uint32_t num_thread_z = 0;
    std::uint32_t code_offset = 0;   // GCN code inside the .sb
    std::uint32_t code_bytes = 0;
    std::uint32_t scratch_bytes = 0;
    std::uint32_t crc32 = 0;  // OrbShdr trailer CRC, verified
    bool needs_indirect_table = false;
    std::uint8_t table_start_register = 0;
};

enum class GnmCsError {
    none,
    null_input,
    too_small,
    bad_pssl_header,
    bad_gnm_header,
    not_compute_neo,
    bad_stage_header,
    bad_pgm_placeholder,
    bad_threadgroup,
    bad_slot_table,
    bad_code_range,
    bad_trailer,
    bad_crc,
    bad_code_address,
    bad_table_address,
    bad_dispatch_dims,
};

// Parse the register block out of a PSBC .sb, fail-closed.
// Mirrors tools/validate_psbc_sb.py in full, including the
// OrbShdr trailer and the PSBC crc32_sb over code + padding
// + trailer: the plugin dispatches this code on the GPU, so
// a structurally plausible but corrupted blob must fail here,
// not on the console. The embed manifest hash stays a build
// -time check on top of this runtime one.
GnmCsError parse_sb_cs_registers(const std::uint8_t* data,
                                 std::size_t size,
                                 SbCsRegisters* out) noexcept;

// GnmCsStageRegisters dword image for sceGnmSetCsShader.
// code_gpu_addr must be 256-byte aligned, nonzero and < 2^40
// (hi dword must stay 0 or the driver rejects the packet).
GnmCsError build_cs_stage_registers(const SbCsRegisters& regs,
                                    std::uint64_t code_gpu_addr,
                                    std::uint32_t out_dwords[7]) noexcept;

struct CsDispatchPlan {
    std::uint32_t stage_registers[7]{};
    std::uint32_t user_data_register = 0;  // R_00B900 + 4*slot
    std::uint32_t user_data_value = 0;     // indirect table addr
    std::uint32_t threads_x = 0;
    std::uint32_t threads_y = 0;
    std::uint32_t threads_z = 0;
    // Cmdbuf budget: SetCsShader 25 reserved + user-data
    // write 4 (SET_SH_REG header+offset+2) + dispatch 9
    // reserved.
    std::uint32_t cmdbuf_dwords = 0;
};

// Full per-stage dispatch plan. Thread counts are total threads
// (workgroups * threadgroup dims), matching how
// sceGnmDispatchDirect programs NUM_THREAD + DISPATCH_DIRECT.
GnmCsError build_cs_dispatch_plan(const SbCsRegisters& regs,
                                  std::uint64_t code_gpu_addr,
                                  std::uint64_t indirect_table_addr,
                                  std::uint32_t workgroups_x,
                                  std::uint32_t workgroups_y,
                                  std::uint32_t workgroups_z,
                                  CsDispatchPlan* out) noexcept;

const char* gnm_cs_error_string(GnmCsError error) noexcept;

}  // namespace pne::gcn8
