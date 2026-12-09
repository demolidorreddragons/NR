#!/usr/bin/env python3
"""Validate PSBC compute-shader .sb files against the real container format.

Layout written by the pinned opengnm-psbc (28697f0), see
libpsbc/psbc_compile.c and opengnm gnm_shaderbinary.h / compat/pssl.h:

  0x00  PsslBinaryHeader      (0x24 bytes, ver 0.4, CS, ISA)
  0x24  GnmShaderFileHeader   (0x10 bytes, "Shdr", ver 7.2, compute)
  0x34  GnmCsShader           (0x24 bytes) + GnmInputUsageSlot table,
        padded to a 4-byte boundary; size is headersizedwords * 4
  ...   GCN code              (length from the OrbShdr trailer)
  ...   GnmShaderBinaryInfo   (0x1c bytes, "OrbShdr", ver 7, CRC32)
  ...   PsslBinaryParamInfo   (0x1c bytes)

The trailer CRC32 uses the PSBC crc32_sb algorithm (cmd/psbc/crc32_sb.c)
over code + zero padding to an 8-byte boundary + trailer without the
crc32 field. Validation fails closed on any structural mismatch.
"""

import argparse
import hashlib
import json
import os
import struct
import sys

PSSL_HEADER_SIZE = 0x24
GNM_FILE_HEADER_SIZE = 0x10
GNM_CS_HEADER_SIZE = 0x24
GNM_BINARY_INFO_SIZE = 0x1C
PSSL_PARAM_INFO_SIZE = 0x1C
INPUT_USAGE_SLOT_SIZE = 0x4

GNM_SHADER_FILE_HEADER_ID = 0x72646853  # "Shdr"
GNM_BINARY_INFO_MAGIC = b"OrbShdr"
PSSL_SHADER_CS = 0x2
PSSL_CODE_ISA = 0x1
GNM_SHADER_COMPUTE = 0x4
GNM_SHB_CS = 0x4
GNM_TARGETGPUMODE_NEO = 0x2


def _make_crc32_table():
    table = []
    for i in range(256):
        crc = i
        for _ in range(8):
            crc = (crc >> 1) ^ 0xEDB88320 if crc & 1 else crc >> 1
        table.append(crc & 0xFFFFFFFF)
    return table


_CRC32_TABLE = _make_crc32_table()


def crc32_sb(data, crc=0xFFFFFFFF):
    """Replicate crc32_sb() from opengnm-psbc cmd/psbc/crc32_sb.c exactly,
    including its non-standard index transformation."""
    table = _CRC32_TABLE
    for byte in data:
        index = (byte ^ crc) & 0xFF
        if index < 0xE0:
            index = index + ((((index - index // 7) >> 1) + index // 7) >> 2) * -6
        else:
            index = 0
        if not 0 <= index < 256:
            raise ValueError(f"crc32_sb index out of range: {index}")
        crc = table[index] ^ (crc >> 8)
    return crc & 0xFFFFFFFF


def _u32(data, off):
    return struct.unpack_from("<I", data, off)[0]


def _u16(data, off):
    return struct.unpack_from("<H", data, off)[0]


def parse_sb(data):
    """Parse and structurally validate one .sb; raise ValueError if bad."""
    min_size = (
        PSSL_HEADER_SIZE + GNM_FILE_HEADER_SIZE + GNM_CS_HEADER_SIZE
        + GNM_BINARY_INFO_SIZE + PSSL_PARAM_INFO_SIZE
    )
    if len(data) < min_size:
        raise ValueError(f"too small: {len(data)} bytes")

    # PsslBinaryHeader
    if data[0] != 0 or data[1] != 4:
        raise ValueError(f"bad PSSL version {data[0]}.{data[1]} (expected 0.4)")
    if data[12] != PSSL_SHADER_CS:
        raise ValueError(f"bad PSSL shader type {data[12]} (expected CS=2)")
    if data[13] != PSSL_CODE_ISA:
        raise ValueError(f"bad PSSL code type {data[13]} (expected ISA=1)")
    pssl_codesize = _u32(data, 16)

    # GnmShaderFileHeader
    gnm_off = PSSL_HEADER_SIZE
    magic = _u32(data, gnm_off)
    if magic != GNM_SHADER_FILE_HEADER_ID:
        raise ValueError(f"bad GNM magic {magic:08x} (expected 72646853 'Shdr')")
    if _u16(data, gnm_off + 4) != 7 or _u16(data, gnm_off + 6) != 2:
        raise ValueError("bad GNM version (expected 7.2)")
    if data[gnm_off + 8] != GNM_SHADER_COMPUTE:
        raise ValueError(f"bad GNM shader type {data[gnm_off + 8]} (expected compute=4)")
    header_dwords = data[gnm_off + 9]
    target_mode = data[gnm_off + 11]
    if target_mode != GNM_TARGETGPUMODE_NEO:
        raise ValueError(
            f"bad target GPU mode {target_mode} (expected NEO=2; PSBC needs -n)"
        )
    shspecific_size = header_dwords * 4
    if shspecific_size < GNM_CS_HEADER_SIZE:
        raise ValueError(f"shader header too small: {shspecific_size} bytes")

    # GnmCsShader: common data + stage registers
    cs_off = gnm_off + GNM_FILE_HEADER_SIZE
    common0 = _u32(data, cs_off)
    shadersize = common0 & 0x7FFFFF
    num_slots_common = (common0 >> 24) & 0xFF
    scratch_dwords = _u16(data, cs_off + 6)
    regs_off = cs_off + 8
    pgm_lo, pgm_hi, rsrc1, rsrc2 = struct.unpack_from("<IIII", data, regs_off)
    num_thread = struct.unpack_from("<III", data, regs_off + 16)
    if pgm_lo != shspecific_size or pgm_hi != 0:
        raise ValueError(
            f"bad compute PGM address fields lo={pgm_lo} hi={pgm_hi} "
            f"(expected lo={shspecific_size} hi=0)"
        )
    if any(n == 0 for n in num_thread):
        raise ValueError(f"bad threadgroup dimensions {num_thread}")
    if shspecific_size < GNM_CS_HEADER_SIZE + num_slots_common * INPUT_USAGE_SLOT_SIZE:
        raise ValueError("shader header smaller than input usage slot table")

    # Code + OrbShdr trailer + param info must exactly fill the file.
    code_off = cs_off + shspecific_size
    trailer_off = len(data) - GNM_BINARY_INFO_SIZE - PSSL_PARAM_INFO_SIZE
    if trailer_off <= code_off:
        raise ValueError("no room for GCN code before OrbShdr trailer")
    code = data[code_off:trailer_off]
    trailer = data[trailer_off:trailer_off + GNM_BINARY_INFO_SIZE]
    if trailer[:7] != GNM_BINARY_INFO_MAGIC or trailer[7] != 7:
        raise ValueError("bad OrbShdr signature/version in trailer")
    bitfield = _u32(trailer, 8)
    if bitfield & 0x1 != 1:
        raise ValueError("OrbShdr ispsslcg bit not set")
    if (bitfield >> 2) & 0xF != GNM_SHB_CS:
        raise ValueError(f"bad OrbShdr type {(bitfield >> 2) & 0xF} (expected CS=4)")
    code_length = (bitfield >> 8) & 0xFFFFFF
    if code_length != len(code) or code_length == 0:
        raise ValueError(
            f"code length mismatch: trailer={code_length} actual={len(code)}"
        )
    if shadersize != code_length + GNM_BINARY_INFO_SIZE:
        raise ValueError(
            f"common shadersize mismatch: {shadersize} != "
            f"{code_length + GNM_BINARY_INFO_SIZE}"
        )
    expected_codesize = (
        GNM_FILE_HEADER_SIZE + shspecific_size + code_length
        + GNM_BINARY_INFO_SIZE
    )
    if pssl_codesize != expected_codesize:
        raise ValueError(
            f"PSSL codesize mismatch: {pssl_codesize} != {expected_codesize}"
        )

    chunk_offset_dwords = trailer[12]
    num_slots = trailer[13]
    if num_slots != num_slots_common:
        raise ValueError(
            f"input slot count mismatch: common={num_slots_common} trailer={num_slots}"
        )
    if num_slots > 0:
        slot_off = trailer_off - chunk_offset_dwords * 4
        expected_slot_off = cs_off + GNM_CS_HEADER_SIZE
        if slot_off != expected_slot_off:
            raise ValueError(
                f"input slot table resolves to {slot_off:#x}, "
                f"expected {expected_slot_off:#x}"
            )
    elif chunk_offset_dwords != 0:
        raise ValueError("chunk offset nonzero with zero input slots")

    # Trailer CRC32 (PSBC crc32_sb over code + padding + trailer w/o crc).
    stored_crc = _u32(trailer, 24)
    num_pad = (8 - (code_length & 0x7)) & 0x7
    crc = crc32_sb(code)
    crc = crc32_sb(bytes(num_pad), crc)
    crc = crc32_sb(trailer[:24], crc)
    computed_crc = (~crc) & 0xFFFFFFFF
    if computed_crc != stored_crc:
        raise ValueError(
            f"CRC32 mismatch: computed={computed_crc:08x} stored={stored_crc:08x}"
        )

    # GFX8 COMPUTE_PGM_RSRC1/2 allocation fields (Mesa gfx8.json).
    vgpr = ((rsrc1 & 0x3F) + 1) * 4
    sgpr = (((rsrc1 >> 6) & 0xF) + 1) * 8
    lds_bytes = ((rsrc2 >> 15) & 0x1FF) * 512

    return {
        "sb_bytes": len(data),
        "code_offset": code_off,
        "gcn_code_bytes": code_length,
        "crc32": f"{stored_crc:08x}",
        "vgpr": vgpr,
        "sgpr": sgpr,
        "lds_bytes": lds_bytes,
        "scratch_bytes": scratch_dwords * 4,
        "threadgroup": list(num_thread),
        "num_input_slots": num_slots,
        "chunk_offset_dwords": chunk_offset_dwords,
        "rsrc1": rsrc1,
        "rsrc2": rsrc2,
        "gcn_sha256": hashlib.sha256(code).hexdigest(),
        "_code": code,
    }


def verify_files(paths):
    ok = True
    for path in paths:
        try:
            with open(path, "rb") as f:
                info = parse_sb(f.read())
        except (OSError, ValueError) as e:
            print(f"FAIL {path}: {e}")
            ok = False
            continue
        print(
            f"PASS {path}: code={info['gcn_code_bytes']}B "
            f"crc32={info['crc32']} vgpr={info['vgpr']} sgpr={info['sgpr']} "
            f"lds={info['lds_bytes']}B tg={info['threadgroup']}"
        )
    return ok


def make_synthetic_sb(code=b"\x00" * 64, num_slots=1):
    """Build a structurally valid compute .sb for the self-test."""
    shspecific = GNM_CS_HEADER_SIZE + num_slots * INPUT_USAGE_SLOT_SIZE
    shspecific = (shspecific + 3) & ~3
    trailer_off = PSSL_HEADER_SIZE + GNM_FILE_HEADER_SIZE + shspecific + len(code)

    pssl = bytearray(PSSL_HEADER_SIZE)
    pssl[0], pssl[1] = 0, 4
    pssl[12], pssl[13] = PSSL_SHADER_CS, PSSL_CODE_ISA
    struct.pack_into(
        "<I", pssl, 16,
        GNM_FILE_HEADER_SIZE + shspecific + len(code) + GNM_BINARY_INFO_SIZE,
    )

    gnm = bytearray(GNM_FILE_HEADER_SIZE)
    struct.pack_into("<IHH", gnm, 0, GNM_SHADER_FILE_HEADER_ID, 7, 2)
    gnm[8] = GNM_SHADER_COMPUTE
    gnm[9] = shspecific // 4
    gnm[11] = GNM_TARGETGPUMODE_NEO

    cs = bytearray(shspecific)
    struct.pack_into(
        "<I", cs, 0,
        (len(code) + GNM_BINARY_INFO_SIZE) | (num_slots << 24),
    )
    # registers: pgmlo, pgmhi, rsrc1 (vgpr field 3, sgpr field 3), rsrc2
    # (lds field 4), numthread 8x8x1
    struct.pack_into(
        "<IIIIIII", cs, 8, shspecific, 0, 0x002C00C3, 0x00020990, 8, 8, 1
    )

    trailer = bytearray(GNM_BINARY_INFO_SIZE)
    trailer[:7] = GNM_BINARY_INFO_MAGIC
    trailer[7] = 7
    struct.pack_into(
        "<I", trailer, 8, 1 | (GNM_SHB_CS << 2) | (len(code) << 8)
    )
    if num_slots:
        slot_off = PSSL_HEADER_SIZE + GNM_FILE_HEADER_SIZE + GNM_CS_HEADER_SIZE
        # Mirror the pinned PSBC: the uint8_t field truncates modulo 256
        # when the slot table is more than 255 dwords before OrbShdr.
        # parse_sb must reject that instead of resolving into the code.
        trailer[12] = ((trailer_off - slot_off) // 4) & 0xFF
    trailer[13] = num_slots
    num_pad = (8 - (len(code) & 0x7)) & 0x7
    crc = crc32_sb(code)
    crc = crc32_sb(bytes(num_pad), crc)
    crc = crc32_sb(bytes(trailer[:24]), crc)
    struct.pack_into("<I", trailer, 24, (~crc) & 0xFFFFFFFF)

    return bytes(pssl) + bytes(gnm) + bytes(cs) + code + bytes(trailer) + bytes(
        PSSL_PARAM_INFO_SIZE
    )


def self_test():
    cases = []
    valid = make_synthetic_sb()
    cases.append(("valid", valid, True))
    cases.append(("valid_no_slots", make_synthetic_sb(num_slots=0), True))

    bad_crc = bytearray(valid)
    bad_crc[-PSSL_PARAM_INFO_SIZE - 4] ^= 0xFF
    cases.append(("bad_crc", bytes(bad_crc), False))

    bad_magic = bytearray(valid)
    bad_magic[PSSL_HEADER_SIZE] ^= 0xFF
    cases.append(("bad_gnm_magic", bytes(bad_magic), False))

    bad_target = bytearray(valid)
    bad_target[PSSL_HEADER_SIZE + 11] = 1  # BASE instead of NEO
    cases.append(("bad_target_mode", bytes(bad_target), False))

    # Code large enough that the slot-table distance exceeds the uint8_t
    # chunkusagebaseoffsetdwords field: PSBC truncates it, we reject.
    cases.append(("truncated_chunk_offset", make_synthetic_sb(code=b"\x00" * 2048), False))
    # Same size without input slots has no chunk offset to truncate.
    cases.append(("valid_large_no_slots", make_synthetic_sb(code=b"\x00" * 2048, num_slots=0), True))
    cases.append(("truncated", valid[:-8], False))
    cases.append(("empty_code", make_synthetic_sb(code=b""), False))
    # The old invented CPBS container must be rejected.
    cases.append(("invented_cpbs", struct.pack("<IIII", 0x53425043, 1, 16, 0), False))

    ok = True
    for name, blob, should_pass in cases:
        try:
            parse_sb(blob)
            passed = True
            msg = "accepted"
        except ValueError as e:
            passed = False
            msg = str(e)
        status = "PASS" if passed == should_pass else "FAIL"
        if passed != should_pass:
            ok = False
        print(f"{status}: {name} - {msg}")
    return ok


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_verify = sub.add_parser("verify", help="verify .sb files")
    p_verify.add_argument("files", nargs="+")

    p_extract = sub.add_parser("extract", help="extract GCN code from a .sb")
    p_extract.add_argument("sb")
    p_extract.add_argument("out")

    p_meta = sub.add_parser("metadata", help="collect shader metadata JSON")
    p_meta.add_argument("sb_dir")
    p_meta.add_argument("isa_dir")
    p_meta.add_argument("out_json")

    sub.add_parser("self-test", help="run synthetic format tests")

    args = parser.parse_args(argv)

    if args.cmd == "verify":
        return 0 if verify_files(args.files) else 1

    if args.cmd == "self-test":
        return 0 if self_test() else 1

    if args.cmd == "extract":
        with open(args.sb, "rb") as f:
            info = parse_sb(f.read())
        with open(args.out, "wb") as f:
            f.write(info["_code"])
        print(f"extracted {info['gcn_code_bytes']} code bytes to {args.out}")
        return 0

    if args.cmd == "metadata":
        metadata = {}
        errors = []
        for sb_file in sorted(os.listdir(args.sb_dir)):
            if not sb_file.endswith(".sb"):
                continue
            name = sb_file[:-3]
            sb_path = os.path.join(args.sb_dir, sb_file)
            isa_path = os.path.join(args.isa_dir, f"{name}.isa")
            try:
                with open(sb_path, "rb") as f:
                    info = parse_sb(f.read())
            except (OSError, ValueError) as e:
                errors.append(f"{name}: {e}")
                continue
            if not os.path.exists(isa_path) or os.path.getsize(isa_path) == 0:
                errors.append(f"{name}: ISA file missing or empty")
                continue
            with open(isa_path, "rb") as f:
                isa_hash = hashlib.sha256(f.read()).hexdigest()
            code = info.pop("_code")
            metadata[name] = {
                **info,
                "wavefront_size": 64,
                "isa_sha256": isa_hash,
                "sb_path": sb_path,
                "gcn_path": os.path.join("shaders/gcn", f"{name}.gcn.bin"),
                "isa_path": isa_path,
                "vgpr_known": True,
                "sgpr_known": True,
                "lds_known": True,
            }
            assert len(code) == info["gcn_code_bytes"]
        if errors:
            for err in errors:
                print(f"VALIDATION ERROR: {err}", file=sys.stderr)
            return 1
        if not metadata:
            print("VALIDATION ERROR: no .sb files found", file=sys.stderr)
            return 1
        with open(args.out_json, "w") as f:
            json.dump(metadata, f, indent=2)
        print(json.dumps(metadata, indent=2))
        print("All shaders validated successfully")
        return 0

    return 2


if __name__ == "__main__":
    sys.exit(main())
