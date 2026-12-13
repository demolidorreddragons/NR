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

// PSBC crc32_sb, replicated from tools/validate_psbc_sb.py
// so the fixture carries a trailer CRC the parser accepts;
// mutations below then prove the parser actually checks it.
static std::uint32_t crc32_sb(const std::uint8_t* data,
                              std::size_t size,
                              std::uint32_t crc = 0xFFFFFFFFu) {
    for (std::size_t i = 0; i < size; ++i) {
        std::uint32_t index = (data[i] ^ crc) & 0xFFu;
        if (index < 0xE0u) {
            const std::int32_t idx =
                static_cast<std::int32_t>(index);
            index = static_cast<std::uint32_t>(
                idx + ((((idx - idx / 7) >> 1) + idx / 7) >> 2) *
                          -6);
        } else {
            index = 0;
        }
        std::uint32_t table = index;
        for (int bit = 0; bit < 8; ++bit)
            table = (table & 1u) ? (table >> 1) ^ 0xEDB88320u
                                 : table >> 1;
        crc = table ^ (crc >> 8);
    }
    return crc;
}

// Minimal PSBC-shaped .sb: PSSL 0x24 + Shdr + GnmCsShader +
// 1 indirect-table slot + code + OrbShdr trailer + PSSL
// param info, exact sizes and trailer CRC included.
static std::vector<std::uint8_t> make_sb() {
    const std::uint32_t stage = 0x24 + 4;  // header + 1 slot
    const std::uint32_t code = 64;
    std::vector<std::uint8_t> b(
        0x24 + 0x10 + stage + code + 0x1c + 0x1c, 0);
    b[1] = 4; b[12] = 2; b[13] = 1;  // PSSL 0.4 CS ISA
    put32(b, 16, 0x10 + stage + code + 0x1c);  // PSSL codesize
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
    const std::size_t code_off = cs + stage;
    for (std::uint32_t i = 0; i < code; ++i)
        b[code_off + i] = static_cast<std::uint8_t>(i * 7u + 1u);
    const std::size_t trailer = code_off + code;
    std::memcpy(b.data() + trailer, "OrbShdr", 7);
    b[trailer + 7] = 7;
    put32(b, trailer + 8, 1u | (4u << 2) | (code << 8));
    // chunk offset dwords: slot table back-reference.
    b[trailer + 12] = static_cast<std::uint8_t>(
        (trailer - (cs + 0x24)) / 4);
    b[trailer + 13] = 1;  // num input slots
    std::uint32_t crc = crc32_sb(b.data() + code_off, code);
    const std::uint8_t zeros[7] = {};
    crc = crc32_sb(zeros, (8u - (code & 7u)) & 7u, crc);
    crc = crc32_sb(b.data() + trailer, 24, crc);
    put32(b, trailer + 24, ~crc);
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
    assert(plan.cmdbuf_dwords == 38);  // 25 + 9 reserved + 4 user-data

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
    // Corrupted code byte: structure intact, CRC catches it
    // before this code could ever be dispatched.
    bad = sb; bad[0x24 + 0x10 + 0x28] ^= 0xFFu;
    assert(parse_sb_cs_registers(bad.data(), bad.size(), &regs) ==
           GnmCsError::bad_crc);
    // Corrupted trailer magic / slot count.
    bad = sb; bad[sb.size() - 0x1c - 0x1c] = 'X';
    assert(parse_sb_cs_registers(bad.data(), bad.size(), &regs) ==
           GnmCsError::bad_trailer);
    // Truncated / padded blobs are not the hashed shader.
    assert(parse_sb_cs_registers(sb.data(), sb.size() - 4,
                                 &regs) != GnmCsError::none);
    bad = sb; bad.push_back(0);
    assert(parse_sb_cs_registers(bad.data(), bad.size(), &regs) !=
           GnmCsError::none);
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
    // Table starting below 4 GiB but crossing it also fails.
    assert(build_cs_dispatch_plan(regs, 0x200000000ull, 0xFFFFFFF8ull,
                                  1, 1, 1, &plan) ==
           GnmCsError::bad_table_address);
    assert(build_cs_dispatch_plan(regs, 0x200000000ull, 0x80000000ull,
                                  0, 1, 1, &plan) ==
           GnmCsError::bad_dispatch_dims);
    return 0;
}
