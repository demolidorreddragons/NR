# Reference-dump route (blocker 2): what can actually produce samples

Goal: a real `pne-boundary-reference-dump-v1` (expected/candidate
samples at transition blocks 48/56/62/66) for
`tools/boundary_vectors.py generate`. Nothing here fabricates samples
from weights; see `docs/NEURAL_EVIDENCE_GATES.md`.

## The three candidate routes, honestly

1. **Execute the ceded `nvngx_dlssnr.dll` (NGX).** Requires an external
   GPU + driver + NGX runtime on the PC; without that hardware the
   DLL does not run at all. Even with one, NGX is a black-box feature
   API (frame in, enhanced frame out): it exposes no intermediate
   activations, so it **cannot** yield block 48/56/62/66 boundary
   samples. It could only ever validate final-frame behaviour.
   `discover` evidences this from the DLL's own PE export names
   (parsed, never loaded) plus `nvidia-smi`/System32 runtime checks.
2. **Instrumented reference execution (the viable route).** Run a
   reference graph proven against the ceded model — the OpenDLSS-NR
   graph pinned in `docs/DLSSNR_310_8_3_LAYOUT_AUDIT.md`
   (commit `9d08f4184bbcb9d858e2fb7a7834ec0837a9d2f1`, whose layout
   formulas match all 153 records) — with per-block capture of the
   transition-block outputs (`expected`), and run the candidate
   implementation for the same inputs (`candidate`). Provenance
   (how the reference was proven against the ceded model, input
   identity, H/W/layout/dtype per block) is recorded in the capture
   manifest and hashed into the dump sidecar for the pinning review.
   Evidenced at the pinned commit (`src/nr_graph.cpp`,
   `docs/network.md`): decoder stages 48-55 (c=256, low level 4 →
   high level 3, skip = block 22 output), 56-61 (c=128, 3→2, skip
   block 14), 62-65 (c=64, 2→1, skip block 8), 66-69 (c=32, 1→0,
   skip block 4); the transition is a 2c→c GEMM at the low level
   (f16 out), nearest 2x upsample, `+ skip * transitionScale` as
   one f16 FMA, E4M3 publication, token-major `[rows][c]` (NHWC).
   **Stock `captureBoundaries()` does not capture that merged
   output** — it records `block-N` after each whole block, at the
   same high-level shape, so a stock boundary file used as
   `expected` would silently be the wrong tensor. The pinned graph
   must be instrumented to also dump, per decoder stage, the stage
   input, the skip and the merged activation. The reference also
   requires Windows + an Ada-or-newer external GPU with Vulkan
   cooperative-matrix/FP8 extensions and a model directory in its
   own layout (eleven stage files; our audited export is a
   one-stage repack of the same 153 records), so the run belongs
   on the owner's PC and only activates if discovery evidences
   that GPU.
3. **Manifest semantics.** If the real `manifest.json` carried
   dtype/shape/scale/layout fields, a host reference could compute
   samples. `semantics-probe` inventories every metadata field the
   real manifest actually carries; a container-only manifest
   evidences no semantics, and record-size formulas alone must not
   be promoted to tensor semantics.

## Executable steps

Read-only discovery on the owner's PC/runner (`ps4-lan`), manual
dispatch, verdict JSON artifact only (no weights/DLLs uploaded):

```text
GitHub → Actions → "NR reference dump route (read-only discovery)"
→ Run workflow
```

Equivalent local commands:

```sh
python3 tools/reference_dump_route.py discover \
  --root "$USERPROFILE/Desktop/NR/models" \
  --root "$USERPROFILE/Desktop/NR/original" --redact-home
python3 tools/reference_dump_route.py semantics-probe \
  "$USERPROFILE/Desktop/NR/models/test/manifest.json"
```

Discovery answers, with hashes: is the audited packed export
(71 blocks / 153 tensors / 147,683,778-byte stage / pinned SHA-256)
present and verified, is `models/test/manifest.json` that manifest,
does it carry semantic fields, is `nvngx_dlssnr.dll` present and
what does it export/import, is an external GPU evidenced, and is a
reference implementation (`nr_graph.cpp`) present. Every missing
piece is named as a blocker with the next step. An incomplete scan
(file cap hit, unreadable entries, skipped symlinks, missing roots)
reports absence as inconclusive, never as proof, and a truncated
PE export list likewise cannot prove a boundary export absent. GPU
evidence is per requirement: `nvidia-smi` compute capability
>= 8.9 (Ada-or-newer) and `vulkaninfo` cooperative-matrix + FP8
(`VK_EXT_shader_float8`/`VK_KHR_shader_float8`) extensions; a GPU
name/driver alone evidences none of those.

Plan the capture first — exact geometry/dims/file spec for one
valid frame size, replicating the pinned `Geometry::fromValid`
(verified against its documented 512x512 and 1920x1080 examples):

```sh
python3 tools/reference_dump_route.py capture-plan \
  --width 1920 --height 1080
# block 48: in 60x36x512 -> out 120x72x256, skip block 22
# block 56: in 120x72x256 -> out 240x144x128, skip block 14
# block 62: in 240x144x128 -> out 480x288x64, skip block 8
# block 66: in 480x288x64 -> out 960x576x32, skip block 4
```

Once real captures exist (route 2), assemble and generate — both
fail closed without the audited manifest and real captures:

```sh
# capture.json: pne-boundary-capture-v1 with structured provenance
# reference{repo,commit,capture_point="decoder_skip_merge_merged",
# instrumentation}, input{valid_width,valid_height,
# features_sha256,description}, candidate{implementation,version};
# per block input_file/skip_file/expected_file/candidate_file are
# f32le decoded activations with exactly the capture-plan counts.
python3 tools/reference_dump_route.py assemble-dump \
  --capture <capture.json> --manifest <manifest.json> \
  --out <dump.json>
python3 tools/boundary_vectors.py generate \
  --manifest <manifest.json> --reference-dump <dump.json> \
  --out <vectors.bin>
```

`assemble-dump` refuses synthetic sources, unpinned reference
repo/commit, any capture point other than the decoder skip-merge
output, missing input-features hash or candidate identity, dims/
layout/dtype differing from the pinned geometry for the declared
valid size (NHWC/E4M3), expected/input/skip values off the exact
E4M3 grid, max error above tolerance, identical
expected/candidate files, all-zero error, wrong element counts
and unaudited manifests. Input+skip captures are required so the
candidate run is reproducible from the same tensors. Emission is
still unpinned: pinning the vector SHA-256 into
`boundary_vectors.h` is a separate reviewed step.

## Concrete blockers today (until discovery runs on the PC)

- Real `models/test/manifest.json` content unknown: whether it is
  the packed-v1 audited manifest, and whether it carries semantic
  fields, is unproven (blocker 1/2).
- External GPU presence on the PC unknown; NGX route cannot produce
  boundary samples regardless (black-box feature). The reference
  route additionally needs Ada-or-newer + Vulkan cooperative
  matrix/FP8, and a model directory in the reference's eleven-
  stage layout (conversion from the audited one-stage repack must
  itself be hash-verified per record, never assumed).
- No instrumented reference execution or capture exists (stock
  boundaries are post-block, not the transition merged output);
  no candidate implementation/outputs at blocks 48/56/62/66 exist.

Next executable step: dispatch the discovery workflow above and
read the verdict artifact; it names exactly which of these remain.
