# Reference-dump route (blocker 2): what can actually produce samples

Goal: a real `pne-boundary-reference-dump-v1` (expected/candidate
samples at transition blocks 48/56/62/66) for
`tools/boundary_vectors.py generate`. Nothing here fabricates samples
from weights; see `docs/NEURAL_EVIDENCE_GATES.md`.

## The three candidate routes, honestly

1. **Execute the ceded `nvngx_dlssnr.dll` (NGX).** Requires an NVIDIA
   GPU + driver + NGX runtime on the PC; without NVIDIA hardware the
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
what does it export/import, is an NVIDIA GPU evidenced, and is a
reference implementation (`nr_graph.cpp`) present. Every missing
piece is named as a blocker with the next step.

Once real captures exist (route 2), assemble and generate — both
fail closed without the audited manifest and real captures:

```sh
# capture.json: pne-boundary-capture-v1 (schema in
# tools/reference_dump_route.py assemble_dump docstring);
# per block, expected_file/candidate_file are f32le (or json)
# activation dumps with exactly out_c*out_h*out_w values.
python3 tools/reference_dump_route.py assemble-dump \
  --capture <capture.json> --manifest <manifest.json> \
  --out <dump.json>
python3 tools/boundary_vectors.py generate \
  --manifest <manifest.json> --reference-dump <dump.json> \
  --out <vectors.bin>
```

`assemble-dump` refuses synthetic sources, identical
expected/candidate files, all-zero error, wrong element counts and
unaudited manifests. Emission is still unpinned: pinning the vector
SHA-256 into `boundary_vectors.h` is a separate reviewed step.

## Concrete blockers today (until discovery runs on the PC)

- Real `models/test/manifest.json` content unknown: whether it is
  the packed-v1 audited manifest, and whether it carries semantic
  fields, is unproven (blocker 1/2).
- NVIDIA GPU presence on the PC unknown; NGX route cannot produce
  boundary samples regardless (black-box feature).
- No instrumented reference execution or capture exists; no
  candidate outputs at blocks 48/56/62/66 exist.

Next executable step: dispatch the discovery workflow above and
read the verdict artifact; it names exactly which of these remain.
