# GCN8 Neural Inference Runtime — SUPERSEDED

> **This document is superseded as of main `6bfd061` (merge of PR
> #129). Do not use it as a description of the current runtime.**
> It describes a pre-redesign state that is false today:
> five monolithic shaders, a CI run `44739871394` that predates
> the stage redesign (refused by `tools/download_shader_artifacts.py`),
> placeholder zero arrays in `shader_binaries.cpp`, and the PRX
> identity conflict as the remaining blocker. The authoritative
> sources are `docs/GCN8_SHADER_STAGES.md` and
> `docs/NEURAL_EVIDENCE_GATES.md`.

## What is actually true at main `6bfd061`

- **Shaders:** the five monolithic block shaders exceeded the
  ~1,016-byte GCN code ceiling (`chunkusagebaseoffsetdwords`,
  see `docs/GCN8_CHUNK_USAGE_OFFSET.md`) and were redesigned as
  **13 stage kernels** plus the single kernels and
  `image_enhance` — **20 entries** registered in
  `platform/ps4/gcn8/ps4/shader_binaries.{h,cpp}`, with real
  `.sb` blobs embedded (16,512 bytes total; per-blob SHA-256 in
  `shader_binaries.cpp.manifest.json`). The old zero-filled
  fake-CPBS placeholders were removed; an entry with no real
  blob is `data == nullptr`, `size == 0`, and pipeline
  creation fails closed.
- **Stages:** `host/stage_sequence.{h,cpp}` is the single source
  of truth for the 13 stage kernels (order, ping-pong bindings
  11 <-> 12, barriers between dispatches, final bindings,
  plane counts). See `docs/GCN8_SHADER_STAGES.md`.
- **Remaining blocker (not the PRX identity conflict):**
  `block_upsample` is a template/no-op (24 B of GCN, writes no
  output), marked `semantics_complete=false` in
  `stage_sequence`. Every dispatch gate derives from that
  registry entry, so 20 embedded, hash-verified `.sb` do not
  make the neural chain dispatchable until the kernel is
  implemented. The packed-v1 model identity itself is audited
  (71 blocks, 153 tensors, one stage of 147,683,778 bytes,
  SHA-256 `37a293b5b781b9351a8b4b5fbeb2ff68fbd8a84891378950812ff3b99d161116`).
- **Model/semantics:** boundary-vector semantics, tensor
  dtype/shape/scale/offsets, and the upsample semantics are
  still unevidenced; no neural kernel dispatch has run on the
  PS4 Pro. See the blockers in `docs/NEURAL_EVIDENCE_GATES.md`.

## Original content (retained below the line for history only)

The tables, file lists, API sketches, and validation status
that followed in the original version of this document are
removed: they described the pre-redesign runtime and would
mislead anyone reading them as current. Do not restore them
without re-verifying every claim against the current tree.
