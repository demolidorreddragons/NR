#include "gnm_cs_backend.h"

namespace pne::gcn8 {
namespace {
// Layout constants from tools/validate_psbc_sb.py (PSBC output)
// and opengnm/include/gnm_shaderbinary.h.
constexpr std::size_t kPsslHeader = 0x24;
constexpr std::size_t kGnmFileHeader = 0x10;
constexpr std::size_t kCsHeader = 0x24;  // GnmCsShader
constexpr std::size_t kSlotBytes = 4;    // GnmInputUsageSlot
constexpr std::size_t kTrailer = 0x1c;   // GnmShaderBinaryInfo
constexpr std::uint8_t kPtrIndirectResourceTable = 0x1c;
constexpr std::uint32_t kDwordBytes = 4;
constexpr std::uint32_t kShdrMagic = 0x72646853u;  // "Shdr"
constexpr std::uint32_t kShaderSizeMask = 0x7FFFFF;
constexpr std::uint8_t kMaxTableStartRegister = 15;
// Cmdbuf budget per stage: reserved SetCsShader +
// DispatchDirect slots, plus the user-data packet when an
// indirect table is bound. Device 2026-12-13: the size
// argument is the exact reserved slot (Set 25 writes 15,
// Dispatch 9 writes 7; Dispatch size=12 is rejected -1),
// so the budget is the reservation, NOP-padded by caller.
constexpr std::uint32_t kSetCsShaderDwords = 25;
constexpr std::uint32_t kDispatchDirectDwords = 9;
constexpr std::uint32_t kUserDataDwords = 4;
constexpr std::uint32_t kUserDataRegisterBase = 0x00B900u;
constexpr std::uint64_t kCodeAddressAlignmentMask = 0xFF;
constexpr std::uint32_t kCodeAddressBits = 40;
constexpr std::uint32_t kMaxDispatchThreads = 0x7FFFFFFFu;

std::uint16_t u16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}
std::uint32_t u32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}
}  // namespace

GnmCsError parse_sb_cs_registers(const std::uint8_t* data,
                                 std::size_t size,
                                 SbCsRegisters* out) noexcept {
    if (!data || !out) return GnmCsError::null_input;
    *out = SbCsRegisters{};
    if (size < kPsslHeader + kGnmFileHeader + kCsHeader + kTrailer)
        return GnmCsError::too_small;
    // PSSL header: version 0.4, CS (2), ISA code (1).
    if (data[0] != 0 || data[1] != 4 || data[12] != 2 || data[13] != 1)
        return GnmCsError::bad_pssl_header;
    const std::uint8_t* gnm = data + kPsslHeader;
    if (u32(gnm) != kShdrMagic || u16(gnm + 4) != 7 || u16(gnm + 6) != 2)
        return GnmCsError::bad_gnm_header;
    if (gnm[8] != 4 || gnm[11] != 2)  // compute, NEO target
        return GnmCsError::not_compute_neo;
    const std::uint32_t stage_bytes =
        static_cast<std::uint32_t>(gnm[9]) * kDwordBytes;
    if (stage_bytes < kCsHeader ||
        kPsslHeader + kGnmFileHeader + stage_bytes + kTrailer > size)
        return GnmCsError::bad_stage_header;
    const std::uint8_t* cs = gnm + kGnmFileHeader;
    const std::uint32_t common0 = u32(cs);
    const std::uint32_t num_slots = (common0 >> 24) & 0xFF;
    if (stage_bytes < kCsHeader + num_slots * kSlotBytes)
        return GnmCsError::bad_stage_header;
    const std::uint8_t* regs = cs + 8;
    if (u32(regs) != stage_bytes || u32(regs + 4) != 0)
        return GnmCsError::bad_pgm_placeholder;
    out->rsrc1 = u32(regs + 8);
    out->rsrc2 = u32(regs + 12);
    out->num_thread_x = u32(regs + 16);
    out->num_thread_y = u32(regs + 20);
    out->num_thread_z = u32(regs + 24);
    if (!out->num_thread_x || !out->num_thread_y || !out->num_thread_z)
        return GnmCsError::bad_threadgroup;
    out->scratch_bytes =
        static_cast<std::uint32_t>(u16(cs + 6)) * kDwordBytes;
    // Slot table: exactly the evidenced indirect-table slot, or
    // none (resource-free kernel). Anything else is unqualified.
    if (num_slots == 1) {
        const std::uint8_t* slot = cs + kCsHeader;
        if (slot[0] != kPtrIndirectResourceTable || slot[1] != 0)
            return GnmCsError::bad_slot_table;
        out->needs_indirect_table = true;
        out->table_start_register = slot[2];
        if (out->table_start_register > kMaxTableStartRegister)
            return GnmCsError::bad_slot_table;
    } else if (num_slots != 0) {
        return GnmCsError::bad_slot_table;
    }
    out->code_offset = static_cast<std::uint32_t>(
        kPsslHeader + kGnmFileHeader + stage_bytes);
    // Trailer (OrbShdr) sits before the PSSL param info; code
    // length is in its bitfield. Require it to fit the blob.
    const std::uint32_t shadersize = common0 & kShaderSizeMask;
    if (shadersize <= kTrailer) return GnmCsError::bad_code_range;
    out->code_bytes = shadersize - static_cast<std::uint32_t>(kTrailer);
    if (out->code_offset + out->code_bytes + kTrailer > size)
        return GnmCsError::bad_code_range;
    return GnmCsError::none;
}

GnmCsError build_cs_stage_registers(const SbCsRegisters& regs,
                                    std::uint64_t code_gpu_addr,
                                    std::uint32_t out_dwords[7]) noexcept {
    if (!out_dwords) return GnmCsError::null_input;
    if (!regs.num_thread_x || !regs.num_thread_y || !regs.num_thread_z)
        return GnmCsError::bad_threadgroup;
    if (code_gpu_addr == 0 ||
        (code_gpu_addr & kCodeAddressAlignmentMask) != 0 ||
        (code_gpu_addr >> kCodeAddressBits) != 0)
        return GnmCsError::bad_code_address;
    out_dwords[0] = static_cast<std::uint32_t>(code_gpu_addr >> 8);
    out_dwords[1] = 0;  // computepgmhi; driver rejects nonzero
    out_dwords[2] = regs.rsrc1;
    out_dwords[3] = regs.rsrc2;
    out_dwords[4] = regs.num_thread_x;
    out_dwords[5] = regs.num_thread_y;
    out_dwords[6] = regs.num_thread_z;
    return GnmCsError::none;
}

GnmCsError build_cs_dispatch_plan(const SbCsRegisters& regs,
                                  std::uint64_t code_gpu_addr,
                                  std::uint64_t indirect_table_addr,
                                  std::uint32_t workgroups_x,
                                  std::uint32_t workgroups_y,
                                  std::uint32_t workgroups_z,
                                  CsDispatchPlan* out) noexcept {
    if (!out) return GnmCsError::null_input;
    *out = CsDispatchPlan{};
    const GnmCsError err =
        build_cs_stage_registers(regs, code_gpu_addr, out->stage_registers);
    if (err != GnmCsError::none) return err;
    if (!workgroups_x || !workgroups_y || !workgroups_z)
        return GnmCsError::bad_dispatch_dims;
    const std::uint64_t tx =
        static_cast<std::uint64_t>(workgroups_x) * regs.num_thread_x;
    const std::uint64_t ty =
        static_cast<std::uint64_t>(workgroups_y) * regs.num_thread_y;
    const std::uint64_t tz =
        static_cast<std::uint64_t>(workgroups_z) * regs.num_thread_z;
    if (tx > kMaxDispatchThreads || ty > kMaxDispatchThreads ||
        tz > kMaxDispatchThreads)
        return GnmCsError::bad_dispatch_dims;
    out->threads_x = static_cast<std::uint32_t>(tx);
    out->threads_y = static_cast<std::uint32_t>(ty);
    out->threads_z = static_cast<std::uint32_t>(tz);
    out->cmdbuf_dwords = kSetCsShaderDwords + kDispatchDirectDwords;
    if (regs.needs_indirect_table) {
        // 32-bit user SGPR: table must live below 4 GiB.
        if (indirect_table_addr == 0 ||
            indirect_table_addr > 0xFFFFFFFFull)
            return GnmCsError::bad_table_address;
        out->user_data_register = kUserDataRegisterBase +
                                  kDwordBytes * regs.table_start_register;
        out->user_data_value =
            static_cast<std::uint32_t>(indirect_table_addr);
        out->cmdbuf_dwords += kUserDataDwords;
    }
    return GnmCsError::none;
}

const char* gnm_cs_error_string(GnmCsError error) noexcept {
    switch (error) {
        case GnmCsError::none: return "none";
        case GnmCsError::null_input: return "null input";
        case GnmCsError::too_small: return "blob too small";
        case GnmCsError::bad_pssl_header: return "bad PSSL header";
        case GnmCsError::bad_gnm_header: return "bad GNM header";
        case GnmCsError::not_compute_neo: return "not compute/NEO";
        case GnmCsError::bad_stage_header: return "bad stage header";
        case GnmCsError::bad_pgm_placeholder: return "bad PGM placeholder";
        case GnmCsError::bad_threadgroup: return "bad threadgroup";
        case GnmCsError::bad_slot_table: return "bad slot table";
        case GnmCsError::bad_code_range: return "bad code range";
        case GnmCsError::bad_code_address: return "bad code address";
        case GnmCsError::bad_table_address: return "bad table address";
        case GnmCsError::bad_dispatch_dims: return "bad dispatch dims";
    }
    return "unknown";
}

}  // namespace pne::gcn8
