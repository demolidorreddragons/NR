# Neural evidence gates (exact missing evidence)

Status at main `82acdd0`. Nothing here is proven by host tests alone.
Neural dispatch stays gated until every item below is evidenced; do
not relax a gate to make a test or a demo pass.

## What is proven

- Audited packed-v1 container identity: 71 blocks, 153 tensors,
  one stage of 147,683,778 bytes, SHA-256
  `37a293b5b781b9351a8b4b5fbeb2ff68fbd8a84891378950812ff3b99d161116`,
  reference-layout record sizes 153/153, 145 consumed + 8 unread
  ViT `layer3` records (`docs/DLSSNR_310_8_3_LAYOUT_AUDIT.md`).
- `load_packed_model` with `audited_dlssnr_packed_model_options()`
  pins that identity fail-closed and sets
  `audited_export_verified`; `packed_model_verify_audited_export()`
  re-validates counts/layout/full coverage and recomputes the
  stage SHA-256 at the point of use. A generic load only proves a
  manifest is self-consistent and must not feed dispatch.
- Known owner-PC files (read-only inventory, 2026-12-09):
  `models/test/weights.bin` 147,695,410 bytes, SHA-256
  `836f445d06ecd2e59bb9f17b84b91c143396fd76ccda1c9dc7fe81d5edd548f4`;
  `models/test/manifest.json` 82,095 bytes. `weights.bin` is the
  source resource, not the packed stage, and the audited profile
  rejects its size/SHA-256. Size delta is 11,632 bytes =
  5,512 + 153*40; the 40-byte-per-record reading is a hypothesis,
  not evidence of an on-disk record format.

## Missing evidence (blockers, in order)

1. **Real packed export location/content.** The packed-v1
   `manifest.json` + `model/` stage matching the pinned SHA-256 has
   not been located on the owner's PC or run through the C++ loader.
   Whether `models/test/manifest.json` (82,095 bytes) is that
   manifest is unknown; its content has not been read. Needed:
   read-only inventory of candidate manifest (format/totals/stages
   fields only) and stage size/SHA-256, without copying weights
   into this public repo.
2. **Tensor semantics.** Record sizes match the reference layout;
   shapes, dtypes, scale/zero-point, and intra-record offsets are
   not proven per tensor. Needed: decoded-shape table or numeric
   boundary vectors (the audit names 75 reference boundaries).
3. **Upsample semantics.** `block_upsample.comp` is a template/no-op
   and `semantics_complete=false`. Contradictions are enumerated in
   `block_upsample_reference.h`: 22 UPSAMPLE blocks vs 4 manifest
   transitions (48/56/62/66); pixel-shuffle 4c vs evidenced 2c->c;
   no per-block H/W; 1 manifest record vs 8 weight bindings with no
   split offsets/shapes/dtypes; skip binding with no skip tensor;
   NCHW vs NHWC. Needed: real record contents + per-block boundary
   vectors. Until then `block_upsample_reference()` writes nothing.
4. **PS4 loading path.** The loader uses host `std::filesystem` and
   loads the whole 147 MB stage into RAM. No PS4 I/O adaptation,
   memory budget, or garlic-arena placement for weights is proven.
5. **GPU execution.** No neural kernel dispatch has run on the
   PS4 Pro; descriptor binding, barriers/fences, tiling, and
   readback for the neural chain are unproven, and the GPU probe
   is still intermittent (`allowed=0` in the 2026-12-10 capture).
6. **Presentation.** No neural output has been presented in game;
   display-buffer identity correlation (flip_status) is necessary
   but not sufficient for writing an enhanced frame.

## Rule

Each blocker closes only with the named evidence, recorded with
hashes/run IDs. Synthetic fixtures prove loader/gate behaviour,
never model semantics or hardware execution.

## Pixels/export wiring (host, not device proof)
`frame_capture_evidence` builds coherent two-frame capture evidence
only from a qualified registered surface, proven layout flag,
distinct consecutive buffers/sequences/timestamps and complete
64x64 RGBA8 tile reads; `pixels_export_gate` additionally requires
`audited_export_verified`. This closes the host wiring path for
neural/FG inputs. It does not locate the real packed export, prove
layout/scanout coherency on device, or authorize dispatch/presentation.

## Boundary-vector host tool (inventory/validate, fail-closed)

`tools/boundary_vectors.py` is the host side of the PNEBV001
ingestion in `platform/ps4/goldhen/plugin/boundary_vectors.h`. It
does not close any blocker above and derives no samples from
weights: the boundary mathematics (blockers 2-3) is not evidenced,
so samples can only come from executing the real ceded model.

```sh
# Candidate manifest on the owner's PC (format/totals/stages only):
python3 tools/boundary_vectors.py probe-manifest <models/test/manifest.json>
# Packed-v1 manifest: generic + audited profile, transition records
# 48/56/62/66 (offset/length/reference size/slice SHA-256/segments);
# weights.bin and other files are sized+hashed only, never copied:
python3 tools/boundary_vectors.py inventory <manifest.json> \
  --weights-bin <models/test/weights.bin>
# Strict PNEBV001 check (mirror of the device parser; pin is still
# all-zero, so a well-formed file reports boundary_vectors_unpinned):
python3 tools/boundary_vectors.py check-vectors <vectors.bin>
# Emit PNEBV001: requires BOTH the audited manifest AND a reference
# dump (schema pne-boundary-reference-dump-v1, documented in the
# tool) of expected/candidate samples from real model execution.
# Without either it fails closed, names the missing evidence and
# creates no output. Emission writes a provenance sidecar
# (<out>.provenance.json) for the separate pinning review; the
# device pin stays zero until that review compiles the SHA-256 in.
python3 tools/boundary_vectors.py generate --manifest <manifest.json> \
  --reference-dump <dump.json> --out <vectors.bin>
```

Remaining concrete blocker for a real vector file: no reference
dump exists yet. Producing one needs, on the owner's PC/runner,
either executing the ceded model (or a reference implementation
proven against it) and capturing expected outputs plus candidate
outputs at blocks 48/56/62/66 with per-block H/W, layout and dtype,
or first evidencing the intra-record tensor semantics so a host
reference can compute them. Until then `generate` refuses and
semantics stays `boundary_vectors_unpinned`.
