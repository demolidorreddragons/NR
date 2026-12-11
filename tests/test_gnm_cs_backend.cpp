#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>
#include "gnm_cs_backend.h"

using namespace pne::gcn8;

static void put32(std::vector<std::uint8_t>& b, std::size_t off,
                  std::uint32_t v) {
    std::memcpy(b.data() + off, &v, 4);
}

// Minimal PSBC-shaped .sb: PSSL 0x24 + Shdr + GnmCsShader +
// 1 indirect-table slot + code + OrbShdr trailer.
static std::vector<std::uint8_t> make_sb() {
    const std::uint32_t stage = 0x24 + 4;  // header + 1 slot
    const std::uint32_t code = 64;
    std::vector<std::uint8_t> b(0x24 + 0x10 + stage + code + 0x1c, 0);
    b[1] = 4; b[12] = 2; b[13] = 1;  // PSSL 0.4 CS ISA
    put32(b, 0x24, 0x72646853u);
    b[0x24 + 4] = 7; b[0x24 + 6] = 2;
    b[0x24 + 8] = 4;                  // compute
    b[0x24 + 9] = stage / 4;          // headersizedwords
    b[0x24 + 11] = 2;                 // NEO
    const std::size_t cs = 0x24 + 0x10;
    put32(b, cs, (code + 0x1c) | (1u << 24));  // shadersize + 1 slot
    put32(b, cs + 8, stage);          // pgmlo placeholder
    put32(b, cs + 16, 0x1234);        // rsrc1
    put32(b, cs + 20, 0x5678);        // rsrc2
    put32(b, cs + 24, 8); put32(b, cs + 28, 8); put32(b, cs + 32, 1);
    b[cs + 0x24] = 0x1c;              // PTR_INDIRECTRESOURCETABLE
    b[cs + 0x24 + 2] = 2;             // startregister
    return b;
}

int main() {
    auto sb = make_sb();
    SbCsRegisters regs;
    assert(parse_sb_cs_registers(sb.data(), sb.size(), &regs) ==
           GnmCsError::none);
    assert(regs.rsrc1 == 0x1234 && regs.rsrc2 == 0x5678);
    assert(regs.num_thread_x == 8 && regs.num_thread_y == 8);
    assert(regs.needs_indirect_table && regs.table_start_register == 2);
    assert(regs.code_bytes == 64);

    CsDispatchPlan plan;
    assert(build_cs_dispatch_plan(regs, 0x200000000ull, 0x80000000ull,
                                  4, 2, 1, &plan) == GnmCsError::none);
    assert(plan.stage_registers[0] == 0x2000000u);  // addr >> 8
    assert(plan.stage_registers[1] == 0);
    assert(plan.stage_registers[2] == 0x1234);
    assert(plan.user_data_register == 0x00B908u);   // USER_DATA_2
    assert(plan.user_data_value == 0x80000000u);
    assert(plan.threads_x == 32 && plan.threads_y == 16);
    // 25 SetCsShader + 4 user-data + 9 DispatchDirect
    // (firmware-exact; the generic backend's 12 returns -1
    // on device, see gnm_cs_backend.h).
    assert(plan.cmdbuf_dwords == 38);

    // Fail-closed mutations.
    auto bad = sb; bad[0x24 + 11] = 1;  // BASE, not NEO
    assert(parse_sb_cs_registers(bad.data(), bad.size(), &regs) ==
           GnmCsError::not_compute_neo);
    bad = sb; bad[0x24 + 0x10 + 0x24] = 0x13;  // wrong slot type
    assert(parse_sb_cs_registers(bad.data(), bad.size(), &regs) ==
           GnmCsError::bad_slot_table);
    bad = sb; put32(bad, 0x24 + 0x10 + 8, 0);  // pgm placeholder
    assert(parse_sb_cs_registers(bad.data(), bad.size(), &regs) ==
           GnmCsError::bad_pgm_placeholder);
    assert(parse_sb_cs_registers(sb.data(), 16, &regs) ==
           GnmCsError::too_small);
    assert(parse_sb_cs_registers(sb.data(), sb.size(), &regs) ==
           GnmCsError::none);
    assert(build_cs_dispatch_plan(regs, 0x1001, 0x80000000ull, 1, 1, 1,
                                  &plan) == GnmCsError::bad_code_address);
    assert(build_cs_dispatch_plan(regs, 1ull << 40, 0x80000000ull, 1, 1,
                                  1, &plan) ==
           GnmCsError::bad_code_address);
    assert(build_cs_dispatch_plan(regs, 0x200000000ull, 0x100000000ull,
                                  1, 1, 1, &plan) ==
           GnmCsError::bad_table_address);
    assert(build_cs_dispatch_plan(regs, 0x200000000ull, 0x80000000ull,
                                  0, 1, 1, &plan) ==
           GnmCsError::bad_dispatch_dims);
    return 0;
}
