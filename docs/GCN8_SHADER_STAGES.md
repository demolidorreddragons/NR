# GCN8 shader stages — dispatch sequences after the chunk-offset redesign

Date: 2026-12-08. The five monolithic block shaders exceeded the
~1,016-byte GCN code ceiling imposed by the uint8
`chunkusagebaseoffsetdwords` field (see
`docs/GCN8_CHUNK_USAGE_OFFSET.md`). They were redesigned as stage
kernels with intermediate buffers, preserving operations, indexing
quirks, and ascending summation order. `gemm_fp16_accum` did not need
splitting: bit-exact compact FP16 conversions in
`dlss_nr_common.glsl` brought it from 1,088 B to 856 B
(host proof: `tests/test_fp16_conversion_equivalence.py`).

Technique per stage: per-thread LDS slice staging (no dynamically
indexed local arrays — ACO GFX8 has no `store_deref`), rolled loops
with constant bounds and `[[dont_unroll]]`
(`GL_EXT_control_flow_attributes`), only the bindings each stage uses
(original binding numbers kept), same push-constant layout and grid
as the original block. Stages ping-pong the intermediate buffers
(binding 11 <-> 12) so descriptors never move; the host must issue a
barrier between stage dispatches.

## Sequences and measured GCN code sizes (PSBC `-n`, validator PASS)

| Block | Stages (in order) | Code bytes | Final output |
|---|---|---|---|
| block_input | s1 proj+LN+conv+gelu -> s2 output proj | 628, 368 | binding 11 (as original) |
| block_fused | s1 proj+LN -> s2 attention+LN2 -> s3 FFN+LN3 | 600, 1004, 748 | binding 12 (as original) |
| block_split_512 | s1 LN+QKV+attn+proj -> s2 LN2 -> s3 FFN+LN3 | 980, 488, 876 | binding 12 plane 0 (as original); binding 12 buffer needs 2 planes (`2*spatial_size*channels` floats) |
| block_vit | s1 LN+QKV+scores+exp -> s2 attn proj+LN2 -> s3 FFN+LN3 | 984, 684, 856 | binding 12 (as original); binding 12 buffer needs 3 planes during s1->s2 |
| block_final | s1 LN+proj -> s2 blend+clamp | 584, 264 | binding 11 (**changed**: original wrote 12; two-stage ping-pong lands in 11) |
| gemm_fp16_accum | single kernel, compact FP16 conversions | 856 | unchanged |

Intermediate layouts are documented in each stage file header.
Notable: `block_vit_s2` recomputes `sum_exp` by re-summing the stored
exp plane in ascending order and recomputes `attn_out[j]` inside the
projection loop with identical operands/order, so results are
bit-identical to the monolithic shader. `block_final_s2` preserves
the original quirk write `output[base+32] = blend_weight` from lane 0
of subgroup 0.

## Runtime wiring status

- `host/stage_sequence.{h,cpp}` is the single source of truth for
  the 13 stage kernels: order, ping-pong read/write bindings
  (11 <-> 12), measured code sizes, final bindings (block_final
  lands in 11), plane counts (block_vit binding 12 = 3 planes,
  block_split_512 binding 12 = 2 planes) and intermediate buffer
  sizing. `build_stage_plan` emits dispatch steps with a barrier
  between every consecutive dispatch; `sr_stage_work` maps adaptive
  SR decisions (predicted/reconciled, chained x8/x16 = two passes)
  onto precompute/correction pass counts. Covered by
  `tests/test_gcn8_stage_sequence.cpp`.
- Semantic completeness (audit 2026-12-09): `block_upsample`
  is a template/no-op (24 B of GCN, writes no output), marked
  `semantics_complete=false` in `stage_sequence`. Every
  dispatch gate derives from that registry entry
  (`shader_semantics_incomplete` in the neural dispatch plan
  and plugin preflight, the latter via the bridge), so 20
  embedded, hash-verified .sb do not make the neural chain
  dispatchable until the kernel is implemented.
- `ps4/shader_binaries.{h,cpp}` now registers the 13 stage kernels
  plus block_upsample, the single kernels and image_enhance
  (20 entries). The old
  zero-filled fake-CPBS placeholders were removed: until real .sb
  blobs are embedded every entry is `data == nullptr`, `size == 0`,
  and pipeline creation fails closed.
- `ps4/block_graph.{h,cpp}` nodes carry their `StageSequence` and
  final output binding; `ps4/neural_inference.{h,cpp}` creates one
  pipeline per stage and dispatches stages in order, waiting on the
  producing pipeline's fence between stages.
- `tools/download_shader_artifacts.py` lists the stage kernels and
  refuses the legacy pre-redesign run 44739871394; embedding still
  requires a green build-gcn8-compute-shaders run on this branch
  plus `tools/validate_psbc_sb.py` on its artifact.

## CI failure diagnosis (run 48111358214, HEAD 4a500692)

build-shaders failed while host-tests/telemetry passed. Root cause:
the Contents-API push landed the new files (stage shaders,
validate_psbc_sb.py) but the modified files kept their old remote
versions at that HEAD: `.github/workflows/build-gcn8-compute-shaders.yml`
(no `-n`, invented CPBS/CRC32C verification, no LDS-limit fix),
`dlss_nr_common.glsl` (pre-compact FP16 conversions),
`tools/validate_gcn8_sources.py`, `validate_workflow.py`,
`host-tests.yml` and `CMakeLists.txt`. The workflow therefore
compiled for the PS5/GFX10.3 default and then rejected every real
.sb against the invented format. Fix: push the local versions of
those files (same approval-gated write path) and rerun; no shader
or validator change is needed.

## Host QA and .sb embedding tooling (2026-12-08)

- `host/block_final_reference.{h,cpp}` + 
  `tests/test_block_final_stage_equivalence.cpp`: CPU reference of
  block_final proving the s1->s2 decomposition is bit-identical to
  the monolithic math on deterministic synthetic data (blend 0/1,
  constant features/var=0, clamp extremes, quirk write preserved).
  Decomposition equivalence only; not GPU/hardware proof. The other
  four decomposed blocks still lack an executed numeric harness.
- `tools/embed_shader_binaries.py`: fail-closed generator that
  embeds all 20 registered .sb blobs into shader_binaries.cpp only
  after every blob passes `validate_psbc_sb.parse_sb` (missing,
  extra, or invalid aborts with no write; output replaced
  atomically), recording per-blob SHA-256/GCN SHA-256/CRC32 and
  VGPR/SGPR/LDS/scratch/threadgroup in a manifest JSON. Covered by
  `tests/test_embed_shader_binaries.py` (synthetic blobs) and
  verified against the local `shaders/sb/` set (19 blobs, generated
  C++ compiles). Real embedding still waits for the green CI
  artifact on this branch.

## Phase 2 runtime gate (host contract)

`platform/ps4/gcn8/ps4/shader_binaries.cpp` is now generated by
`tools/embed_shader_binaries.py` from the 20 validated local `.sb`
blobs (16,512 bytes total; per-blob SHA-256 in
`shader_binaries.cpp.manifest.json`, audited against the `.sb`
files). Regenerate from a green CI artifact before any deployment;
embedding proves format validity only, not hardware execution.

`platform/ps4/gcn8/host/plugin_runtime_contract.{h,cpp}` is the
fail-closed gate between the GoldHEN present hook (timing/display
metadata only, never dereferencing GPU addresses) and neural
dispatch. Its read-only preflight requires, positively established:
plugin loaded, firmware identified, title adapter present,
readback/fence qualified, a real GNM backend, 20 embedded shaders
with verified hashes, and explicit user activation confirmation.
Any missing gate, a non-recording session, or prediction
confidence <= 0 (scene cut) yields an observe-only plain flip.
No GNM backend or title adapter exists yet, so the current verdict
on real evidence is observe-only. Console preflight remains the
existing read-only control-plane process; nothing here installs or
activates anything on the PS4.
