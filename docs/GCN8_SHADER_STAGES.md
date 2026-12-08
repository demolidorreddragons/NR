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

## Remaining runtime wiring (not done here)

- `platform/ps4/gcn8/ps4/shader_binaries.{h,cpp}` still embeds
  placeholder binaries under the old monolithic names;
  `neural_inference.cpp` / `block_graph.cpp` still dispatch one
  pipeline per block. Sequencing the stages (pipelines per stage,
  host barriers, plane-sized intermediate buffers, final-binding
  handling for block_final) is the next runtime step, together with
  embedding the real `.sb` artifacts from CI.
- `tools/download_shader_artifacts.py` still pins the old artifact
  run and the five pre-redesign shaders; refresh it when embedding
  the new stage binaries.
