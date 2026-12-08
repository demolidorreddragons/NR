# chunkusagebaseoffsetdwords overflow — evidence and options

Date: 2026-12-08. Scope: GCN8 compute `.sb` validation (PR #73 branch).
No push/merge decision is recorded here; this is the evidence base.

## What the field is, per pinned sources

- `GnmShaderBinaryInfo.chunkusagebaseoffsetdwords` is `uint8_t`, with the
  only layout comment in the pinned OpenGNM header:
  "starts at ((uint32_t*)&ShaderBinaryInfo) - chunkusagebaseoffsetdwords"
  (`opengnm/include/gnm_shaderbinary.h:169-170`). The subject of "starts"
  is not named. OpenGNM docs call it "Base offset in dwords to chunk
  usage data" (`opengnm/docs/reference/shaderbinary.md:311`) — not
  explicitly the input-usage slot table.
- The input-usage slot table itself lives in the stage header, before the
  code: VS/PS accessors return `stage + sizeof(stage struct)`
  (`gnm_shaderbinary.h:232-258`, `docs/guides/shaders.md:124,140`), and
  the pinned PSBC writes the CS table at file offset `0x58`
  (PSSL 0x24 + GNM file header 0x10 + `GnmCsShader` 0x24).
- No consumer reads the field: OpenGNM `sceGnmShaderBinaryGetMetadata`
  takes slot count/table from the common/stage header and only `length`
  from OrbShdr (`opengnm/src/helpers.c:578-619`); freegnm's validator and
  `psb-dis` never read it; shadPS4 defines the field but never reads it.
- The pinned PSBC invented the interpretation "offset from OrbShdr back
  to the input usage slot table" (`opengnm-psbc/OPENGNM_PSBC_PLAN.md:211`,
  implemented at `libpsbc/psbc_compile.c:794-831`) and assigns the
  distance to the `uint8_t` field with no range check, truncating
  modulo 256.

## Why neither layout can be proven from available sources

1. Slot table before code (PSBC interpretation): distance from OrbShdr
   to `0x58` exceeds 255 dwords for any code larger than 1,016 bytes.
   Real Sony shaders routinely exceed that, so if the field pointed at
   the pre-code table, it could not represent them. That makes the PSBC
   interpretation suspect, but does not prove the alternative.
2. Chunk usage data right before OrbShdr (after code): no pinned or
   public source describes such a chunk, its contents, whether
   `length`/CRC cover it, or how a loader finds the header table.
   Implementing a duplicated slot table after the code would invent ABI.

Conclusion: do not relax the validator and do not invent a layout.
`tools/validate_psbc_sb.py` stays fail-closed: it resolves the field to
the header slot table at `0x58` and rejects truncated values (regression
cases `truncated_chunk_offset` / `valid_large_no_slots` in self-test).

## Current state (local, `-n` PS4 Neo/GFX8, 11/11 converted)

| Shader | GCN code bytes | Needed offset (dwords) | Stored (truncated) |
|---|---:|---:|---:|
| block_vit | 42,044 | 10,512 | 16 |
| block_split_512 | 19,784 | 4,947 | 83 |
| block_input | 14,160 | 3,541 | 213 |
| block_final | 10,140 | 2,536 | 232 |
| block_fused | 3,624 | 907 | 139 |
| gemm_fp16_accum | 1,088 | 273 | 17 |

The other five pass (code ≤ 960 bytes). `-Od` was measured and is not a
path: it crashes PSBC on the block shaders and grows gemm_fp16_accum.

## Options, in order of evidence required

1. **Prove the real layout** from a genuine Sony-compiled `.sb` sample or
   authoritative GNM documentation: inspect bytes between code end and
   OrbShdr and the stored field for a >1 KB shader. If a usage chunk
   sits before OrbShdr, patch PSBC layout in the workflow (fail-closed,
   like the LDS patch) and teach the validator that exact layout.
2. **Split kernels below 1,016 code bytes** if the cap is real. This is
   a redesign, not a tweak: block_vit alone is 41x the cap. Split by
   existing stages with intermediate buffers, preserving summation order
   per output element, e.g. block_fused Conv/LayerNorm/Attention/FFN,
   block_vit per layer (projection+LN, attention, LN+residual, FFN),
   block_input read/project/attention/FFN, block_final
   read/project/attention/blend, block_split_512 QKV/attention/FFN
   halves, gemm_fp16_accum tile split (only 72 bytes over). Each split
   kernel must be re-measured; stage splits alone may still exceed the
   cap where loops are fully unrolled, requiring channel tiling with
   dynamic loops legalized for ACO GFX8 (no `store_deref`).
3. **Zero-slot ABI** (runtime sets user SGPRs directly, no indirect
   resource table): removes the field's purpose, but changes the
   dispatch ABI the runtime currently assumes
   (`PTR_INDIRECTRESOURCETABLE` at SGPR 2). Needs its own design/QA.

Until one option is proven, CI verification of the six large shaders
stays red honestly; that is preferable to a relaxed green.

## Resolution (2026-12-08): option 2 implemented

The six large kernels were redesigned below the cap without relaxing
the validator or inventing ABI: the five block shaders became stage
kernels with intermediate buffers (rolled loops, per-thread LDS
staging), and `gemm_fp16_accum` shrank via bit-exact compact FP16
conversions. All 19 shaders now pass `tools/validate_psbc_sb.py
verify` locally (largest stage: 1,004 B). Sequences, layouts, and
measured sizes: `docs/GCN8_SHADER_STAGES.md`. Runtime stage
sequencing/embedding remains open (see that document).
