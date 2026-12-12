#!/usr/bin/env python3
"""Boundary-vector host tool for the block_upsample transition blocks.

What this tool can do today, with evidence in this repo:

* ``probe-manifest``: read-only inventory of a candidate manifest
  (format/totals/stages fields only), e.g. the owner's
  ``models/test/manifest.json`` whose content is still unknown
  (docs/NEURAL_EVIDENCE_GATES.md blocker 1). No tensor payloads are
  read or printed.
* ``inventory``: validate a packed-v1 manifest (generic, plus the
  audited-export profile: 71 blocks / 153 tensors / full coverage /
  reference layout / one 147,683,778-byte stage with the pinned
  SHA-256) and inventory the four manifest transition records
  48/56/62/66 (name, stage offset, byte length, reference size,
  SHA-256 of the slice, and the size-formula segment boundaries).
  Slice bytes are hashed, never printed or copied. Optional
  ``--weights-bin`` / ``--extra-file`` arguments are inventoried by
  size + SHA-256 only and classified against the known pins; the
  known ``models/test/weights.bin`` is the source resource, NOT the
  packed stage, and must never satisfy the audited profile.
* ``check-vectors``: strict PNEBV001 parser mirroring
  platform/ps4/goldhen/plugin/boundary_vectors.h exactly. The pin
  compiled into the plugin is all-zero, so even a structurally exact
  file reports ``boundary_vectors_unpinned``: ingestion ready, proof
  absent.
* ``generate``: emits a PNEBV001 file ONLY from (a) a manifest that
  passes the audited profile and (b) a reference dump of real
  expected/candidate samples produced by executing the ceded model
  (schema ``pne-boundary-reference-dump-v1``, see below), writing a
  provenance sidecar next to the output for the pinning review.
  Without both, it fails closed, names the missing evidence, and
  creates no output file.

What this tool deliberately does NOT do: derive boundary samples
from weights alone. The boundary mathematics is not evidenced in
this repo (docs/NEURAL_EVIDENCE_GATES.md blockers 2-3;
block_upsample_reference.h): intra-record dtype/shape/order/layout
and scale/zero-point are unproven, per-block H/W and NCHW-vs-NHWC
are unknown, the skip source is absent, and no reference input
activations or expected outputs from a real model execution exist
here. Inventing samples from the size formulas would fake the very
proof the gate exists to require, so ``generate`` refuses instead.

Reference dump schema (produced on the owner's PC / runner from the
real model, never committed with weights):

    {
      "format": "pne-boundary-reference-dump-v1",
      "source_kind": "real_model_execution",
      "source_description": "<how/where the model was executed>",
      "export_sha256": "<audited stage SHA-256>",
      "tolerance_milli": <int > 0>,
      "records": [
        {"block": 48, "in_h": H, "in_w": W, "out_h": H, "out_w": W,
         "layout": "NCHW"|"NHWC", "dtype": "fp32"|"fp16"|"e4m3",
         "samples": [[expected, candidate], ...]},   // >= 16 pairs
        ... blocks 56, 62, 66 exactly ...
      ]
    }

Samples are plain numbers (activation values); they are stored in
PNEBV001 as i32 milli-units (value * 1000, rounded half-to-even).
The tool cannot verify that a dump really came from the model; the
sidecar records the dump/manifest/stage hashes so the human pinning
the output SHA-256 into boundary_vectors.h reviews the chain. The
device gate is unchanged: pin zero means no proof.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import struct
import sys
from pathlib import Path, PurePosixPath

try:  # package import (tests) and direct script execution both work
    from tools.validate_model_manifest import (
        ValidationError,
        reference_layout_sizes,
        validate,
    )
except ImportError:  # pragma: no cover - exercised by CLI use
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from validate_model_manifest import (  # type: ignore
        ValidationError,
        reference_layout_sizes,
        validate,
    )

# Audited DLSS-NR 310.8.3 export identity
# (docs/DLSSNR_310_8_3_LAYOUT_AUDIT.md, packed_model_loader.h).
AUDITED_BLOCKS = 71
AUDITED_TENSORS = 153
AUDITED_STAGE_BYTES = 147_683_778
AUDITED_STAGE_SHA256 = (
    "37a293b5b781b9351a8b4b5fbeb2ff68fbd8a84891378950812ff3b99d161116"
)
# Known owner-PC source resource; NOT the packed stage.
KNOWN_WEIGHTS_BIN_BYTES = 147_695_410
KNOWN_WEIGHTS_BIN_SHA256 = (
    "836f445d06ecd2e59bb9f17b84b91c143396fd76ccda1c9dc7fe81d5edd548f4"
)

# Manifest transition blocks: in = 2c, out = c.
TRANSITION_CHANNELS = {48: 256, 56: 128, 62: 64, 66: 32}

PNEBV_MAGIC = b"PNEBV001"
PNEBV_VERSION = 1
PNEBV_MAX_BYTES = 4 * 1024 * 1024
PNEBV_MIN_SAMPLES = 16
PNEBV_MAX_SAMPLES = 65536
LAYOUTS = {"NCHW": 0, "NHWC": 1}
DTYPES = {"fp32": 0, "fp16": 1, "e4m3": 2}

MISSING_EVIDENCE = [
    "reference_dump: expected/candidate samples from executing the "
    "real ceded model at blocks 48/56/62/66 (none exist in this repo)",
    "tensor_semantics: intra-record dtype/shape/order/layout and "
    "scale/zero-point for the transition records are unproven "
    "(docs/NEURAL_EVIDENCE_GATES.md blocker 2)",
    "upsample_semantics: per-block H/W, NCHW-vs-NHWC, skip source and "
    "the 1-record vs 8-binding split are unproven; "
    "block_upsample_reference() is gated and writes nothing "
    "(blocker 3)",
    "candidate_outputs: no PS4/host candidate implementation output "
    "exists to compare against the reference",
]


class BoundaryVectorError(ValueError):
    pass


# ---------------------------------------------------------------- segments
def _align_up(v: int, a: int) -> int:
    return (v + a - 1) // a * a


def _weights_end(c: int) -> int:
    expert = c >= 64
    count = c // 32 if expert else 0
    expand = count * c * 128 if expert else c * 128
    return expand + (count * 128 * 32 + count * 32 * c if expert else 128 * c)


def transition_segments(channels: int) -> list[dict]:
    """Size-formula segment boundaries of a transition record.

    Arithmetic replication of upsample_size(2c, c) in
    tools/validate_model_manifest.py. These are boundaries implied
    by the record-size formula ONLY; they are not proven
    intra-record tensor offsets, and no dtype/shape/order/layout is
    claimed for any segment.
    """
    c = channels
    heads = c // 32
    narrow = 16 if c == 32 else 0
    bounds = [
        ("pre_transition_weights", 0, _weights_end(c)),
    ]
    off = _weights_end(c)
    # 2c*c bytes: size delta consistent with a 2c->c projection
    # existing in the record; element width/order unproven.
    bounds.append(("transition_projection_bytes", off, off + 2 * c * c))
    off += 2 * c * c
    if narrow:
        bounds.append(("narrow_padding", off, off + narrow))
        off += narrow
    bounds.append(("transition_scale_bytes", off, off + 2 * c))
    off += 2 * c
    if narrow:
        bounds.append(("narrow_padding_2", off, off + narrow))
        off += narrow
    bounds.append(("pre_qkv_bytes", off, off + 2 * c))
    off += 2 * c
    bounds.append(("qkv_bytes", off, off + 3 * c * c))
    off += 3 * c * c
    bounds.append(("relative_bytes", off, off + heads * 8192))
    off += heads * 8192
    scale_len = _align_up(heads * 4, 16)
    bounds.append(("scale_bytes", off, off + scale_len))
    off += scale_len
    bounds.append(("attention_projection_bytes", off, off + c * c))
    off += c * c
    bounds.append(("tail_bytes", off, off + 2 * c + 16))
    off += 2 * c + 16
    return [
        {"name": name, "offset": start, "byte_length": end - start}
        for name, start, end in bounds
    ]


# ------------------------------------------------------------------ PNEBV
def parse_pnebv(data: bytes) -> dict:
    """Strict mirror of pne_boundary_vectors_parse() with the
    all-zero (unpinned) pin compiled into boundary_vectors.h."""
    result = {
        "blocker": "boundary_vectors_missing",
        "blocks": 0,
        "min_samples": 0,
        "max_abs_err_milli": 0,
        "tolerance_milli": 0,
        "file_sha256": hashlib.sha256(data).hexdigest() if data else None,
        "records": [],
    }
    if not data:
        return result
    result["blocker"] = "boundary_vectors_malformed"
    if len(data) > PNEBV_MAX_BYTES or len(data) < 52:
        return result
    if data[:8] != PNEBV_MAGIC:
        return result
    version, record_count, tolerance = struct.unpack_from("<III", data, 8)
    if version != PNEBV_VERSION or record_count != 4 or tolerance == 0:
        return result
    result["tolerance_milli"] = tolerance
    if data[20:52].hex() != AUDITED_STAGE_SHA256:
        result["blocker"] = "boundary_vectors_export_mismatch"
        return result
    off = 52
    seen = set()
    min_samples = None
    max_err = 0
    for _ in range(4):
        if len(data) - off < 40:
            return result
        (block, in_c, out_c, in_h, in_w, out_h, out_w, layout, dtype,
         samples) = struct.unpack_from("<10I", data, off)
        off += 40
        c = TRANSITION_CHANNELS.get(block)
        if c is None or block in seen:
            return result
        if in_c != 2 * c or out_c != c:
            return result
        if not all(1 <= d <= 4096 for d in (in_h, in_w, out_h, out_w)):
            return result
        if layout > 1 or dtype > 2:
            return result
        if not PNEBV_MIN_SAMPLES <= samples <= PNEBV_MAX_SAMPLES:
            return result
        if len(data) - off < samples * 8:
            return result
        for i in range(samples):
            expected, candidate = struct.unpack_from(
                "<ii", data, off + i * 8)
            max_err = max(max_err, abs(expected - candidate))
        off += samples * 8
        seen.add(block)
        min_samples = samples if min_samples is None else min(
            min_samples, samples)
        result["records"].append({
            "block": block, "in_c": in_c, "out_c": out_c,
            "in_h": in_h, "in_w": in_w, "out_h": out_h, "out_w": out_w,
            "layout": layout, "dtype": dtype, "samples": samples,
        })
    if off != len(data) or seen != set(TRANSITION_CHANNELS):
        result["records"] = []
        return result
    result["blocks"] = 4
    result["min_samples"] = min_samples or 0
    result["max_abs_err_milli"] = max_err
    if max_err > tolerance:
        # Structurally exact but the candidate samples themselves
        # exceed the declared milli tolerance: not a usable proof.
        result["blocker"] = "boundary_vectors_tolerance_exceeded"
        return result
    # Pin in boundary_vectors.h is all-zero today.
    result["blocker"] = "boundary_vectors_unpinned"
    return result


def _milli(value, label: str) -> int:
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise BoundaryVectorError(f"{label} must be a number")
    if not math.isfinite(value):
        raise BoundaryVectorError(f"{label} must be finite")
    milli = round(value * 1000)
    if not -(2**31) <= milli <= 2**31 - 1:
        raise BoundaryVectorError(f"{label} out of i32 milli range")
    return milli


def build_pnebv(dump: dict) -> bytes:
    """Encode a validated reference dump as PNEBV001.

    Mechanics only: callers (the CLI) must first establish the
    audited manifest; this function validates the dump schema,
    provenance fields and sample ranges, and refuses anything else.
    """
    if not isinstance(dump, dict):
        raise BoundaryVectorError("reference dump must be a JSON object")
    if dump.get("format") != "pne-boundary-reference-dump-v1":
        raise BoundaryVectorError(
            "reference dump format must be pne-boundary-reference-dump-v1")
    if dump.get("source_kind") != "real_model_execution":
        raise BoundaryVectorError(
            "source_kind must be real_model_execution; synthetic or "
            "derived samples must never be emitted as boundary vectors")
    description = dump.get("source_description")
    if not isinstance(description, str) or not description.strip():
        raise BoundaryVectorError("source_description must be non-empty")
    if dump.get("export_sha256") != AUDITED_STAGE_SHA256:
        raise BoundaryVectorError(
            "export_sha256 must equal the audited stage SHA-256")
    tolerance = dump.get("tolerance_milli")
    if (isinstance(tolerance, bool) or not isinstance(tolerance, int)
            or not 0 < tolerance <= 2**31 - 1):
        raise BoundaryVectorError(
            "tolerance_milli must be an integer in 1..2**31-1")
    records = dump.get("records")
    if not isinstance(records, list) or len(records) != 4:
        raise BoundaryVectorError("records must list exactly 4 blocks")
    by_block = {}
    for record in records:
        if not isinstance(record, dict):
            raise BoundaryVectorError("each record must be an object")
        block = record.get("block")
        if block not in TRANSITION_CHANNELS or block in by_block:
            raise BoundaryVectorError(
                f"records must be exactly blocks 48/56/62/66, got {block!r}")
        by_block[block] = record

    out = bytearray(PNEBV_MAGIC)
    out += struct.pack("<III", PNEBV_VERSION, 4, tolerance)
    out += bytes.fromhex(AUDITED_STAGE_SHA256)
    for block in sorted(by_block):
        record = by_block[block]
        c = TRANSITION_CHANNELS[block]
        dims = []
        for key in ("in_h", "in_w", "out_h", "out_w"):
            value = record.get(key)
            if (isinstance(value, bool) or not isinstance(value, int)
                    or not 1 <= value <= 4096):
                raise BoundaryVectorError(
                    f"block {block}: {key} must be an integer in 1..4096")
            dims.append(value)
        layout = LAYOUTS.get(record.get("layout"))
        dtype = DTYPES.get(record.get("dtype"))
        if layout is None:
            raise BoundaryVectorError(f"block {block}: layout NCHW|NHWC")
        if dtype is None:
            raise BoundaryVectorError(f"block {block}: dtype fp32|fp16|e4m3")
        samples = record.get("samples")
        if (not isinstance(samples, list)
                or not PNEBV_MIN_SAMPLES <= len(samples) <= PNEBV_MAX_SAMPLES):
            raise BoundaryVectorError(
                f"block {block}: samples must be "
                f"{PNEBV_MIN_SAMPLES}..{PNEBV_MAX_SAMPLES} pairs")
        out += struct.pack("<10I", block, 2 * c, c, *dims, layout, dtype,
                           len(samples))
        for i, pair in enumerate(samples):
            if not isinstance(pair, (list, tuple)) or len(pair) != 2:
                raise BoundaryVectorError(
                    f"block {block} sample {i} must be [expected, candidate]")
            expected_milli = _milli(
                pair[0], f"block {block} sample {i} expected")
            candidate_milli = _milli(
                pair[1], f"block {block} sample {i} candidate")
            # Tolerance is enforced in the stored milli units, not
            # on the float difference: rounding each side to milli
            # can push |expected-candidate| past tolerance_milli
            # even when the float error is within it (e.g. tol=1,
            # 0.0015 -> 2 milli vs 0.0005 -> 0 milli). Emitting
            # such a file would hand the device gate a proof that
            # fails its own declared tolerance.
            if abs(expected_milli - candidate_milli) > tolerance:
                raise BoundaryVectorError(
                    f"block {block} sample {i}: milli error "
                    f"{abs(expected_milli - candidate_milli)} exceeds "
                    f"tolerance_milli={tolerance}")
            out += struct.pack("<ii", expected_milli, candidate_milli)
    if len(out) > PNEBV_MAX_BYTES:
        raise BoundaryVectorError("encoded vectors exceed the 4 MiB cap")
    return bytes(out)


# -------------------------------------------------------------- inventory
def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def classify_file(path: Path) -> dict:
    """Size + SHA-256 only; content is never printed or copied."""
    size = path.stat().st_size
    digest = sha256_file(path)
    if size == AUDITED_STAGE_BYTES and digest == AUDITED_STAGE_SHA256:
        kind = "audited_packed_stage"
    elif size == KNOWN_WEIGHTS_BIN_BYTES and digest == KNOWN_WEIGHTS_BIN_SHA256:
        kind = "known_weights_bin_source_resource_not_packed_stage"
    else:
        kind = "unknown"
    return {"path": str(path), "bytes": size, "sha256": digest, "kind": kind}


def probe_manifest(path: Path) -> dict:
    """format/totals/stages fields only (evidence-gates blocker 1)."""
    try:
        m = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as e:
        raise BoundaryVectorError(f"cannot read manifest: {e}") from e
    if not isinstance(m, dict):
        raise BoundaryVectorError("manifest must be a JSON object")
    totals = m.get("totals") if isinstance(m.get("totals"), dict) else {}
    stages = []
    if isinstance(m.get("stages"), list):
        for s in m["stages"]:
            if isinstance(s, dict):
                stages.append({k: s.get(k) for k in
                               ("id", "file", "packedByteLength", "sha256")})
    tensors = m.get("tensors")
    return {
        "path": str(path),
        "bytes": path.stat().st_size,
        "sha256": sha256_file(path),
        "top_level_keys": sorted(m.keys()),
        "format": m.get("format"),
        "totals": {k: totals.get(k)
                   for k in ("blockCount", "tensorCount") if k in totals},
        "stages": stages,
        "tensor_count": len(tensors) if isinstance(tensors, list) else None,
        "is_packed_v1": m.get("format") == "PNE-exported-DLSSNR-packed-v1",
        "scope": "format/totals/stages inventory only; no payload read",
    }


def _safe_stage_path(manifest_path: Path, rel) -> Path:
    """<manifest-dir>/model/<rel> with validate_model_manifest's
    protections, re-checked here so inventory never follows a
    manifest path escape or symlink even if validation changes."""
    if not isinstance(rel, str) or not rel:
        raise BoundaryVectorError(f"unsafe stage path {rel!r}")
    pure = PurePosixPath(rel)
    if (pure.is_absolute() or "\\" in rel or ":" in rel
            or rel != pure.as_posix()
            or any(part in ("", ".", "..") for part in pure.parts)):
        raise BoundaryVectorError(f"unsafe stage path {rel!r}")
    root = manifest_path.parent.resolve()
    model_dir = root / "model"
    if model_dir.is_symlink():
        raise BoundaryVectorError("model directory is a symlink")
    stage = model_dir.joinpath(*pure.parts)
    cursor = model_dir
    for part in pure.parts:
        cursor = cursor / part
        if cursor.is_symlink():
            raise BoundaryVectorError(
                f"stage path symlink component {cursor}")
    model_base = model_dir.resolve()
    resolved = stage.resolve(strict=False)
    if resolved != model_base and model_base not in resolved.parents:
        raise BoundaryVectorError("stage path escapes model directory")
    return stage


def inventory_manifest(manifest_path: Path) -> dict:
    """Generic validation + audited profile + transition records."""
    generic = validate(manifest_path)  # raises ValidationError
    m = json.loads(manifest_path.read_text(encoding="utf-8"))
    stage_files = {s["id"]: _safe_stage_path(manifest_path, s["file"])
                   for s in m["stages"]}
    reference = reference_layout_sizes()
    records = []
    for tensor in m["tensors"]:
        block = tensor["block"]
        if block not in TRANSITION_CHANNELS:
            continue
        if tensor["name"] != f"block{block}.layer0.layer":
            continue
        stage_path = stage_files[tensor["stage"]]
        with stage_path.open("rb") as f:
            f.seek(tensor["stageOffset"])
            payload = f.read(tensor["byteLength"])
        if len(payload) != tensor["byteLength"]:
            raise BoundaryVectorError(
                f"{tensor['name']}: short read from stage")
        segments = transition_segments(TRANSITION_CHANNELS[block])
        records.append({
            "name": tensor["name"],
            "block": block,
            "channels_c": TRANSITION_CHANNELS[block],
            "in_c": 2 * TRANSITION_CHANNELS[block],
            "out_c": TRANSITION_CHANNELS[block],
            "stage": tensor["stage"],
            "stage_offset": tensor["stageOffset"],
            "byte_length": tensor["byteLength"],
            "reference_byte_length": reference[tensor["name"]],
            "reference_size_match":
                tensor["byteLength"] == reference[tensor["name"]],
            "slice_sha256": hashlib.sha256(payload).hexdigest(),
            "segments": segments,
            "segments_total_bytes":
                sum(s["byte_length"] for s in segments),
            "segments_scope": "size-formula boundaries only; "
                              "dtype/shape/order/layout unproven",
        })
    records.sort(key=lambda r: r["block"])

    audited = {"verified": False, "reasons": []}
    try:
        validate(manifest_path, expected_blocks=AUDITED_BLOCKS,
                 expected_tensors=AUDITED_TENSORS, full_coverage=True,
                 reference_layout=True)
    except ValidationError as e:
        audited["reasons"].append(str(e))
    stages = m["stages"]
    if len(stages) != 1:
        audited["reasons"].append(f"stage count {len(stages)} != 1")
    else:
        if stages[0]["packedByteLength"] != AUDITED_STAGE_BYTES:
            audited["reasons"].append("stage size != audited 147683778")
        if stages[0]["sha256"] != AUDITED_STAGE_SHA256:
            audited["reasons"].append("stage SHA-256 != audited pin")
    audited["verified"] = not audited["reasons"]
    return {
        "manifest": str(manifest_path),
        "generic_validation": generic,
        "audited_export": audited,
        "transition_records": records,
        "transition_blocks_present": [r["block"] for r in records],
        "scope": "container identity + record inventory only; no "
                 "tensor semantics or boundary samples derived",
    }


# -------------------------------------------------------------------- CLI
def _emit(payload: dict, stream=None) -> None:
    print(json.dumps(payload, indent=2), file=stream or sys.stdout)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="command", required=True)

    p = sub.add_parser("probe-manifest")
    p.add_argument("manifest", type=Path)

    p = sub.add_parser("inventory")
    p.add_argument("manifest", type=Path)
    p.add_argument("--weights-bin", type=Path)
    p.add_argument("--extra-file", type=Path, action="append", default=[])

    p = sub.add_parser("check-vectors")
    p.add_argument("vectors", type=Path)

    p = sub.add_parser("generate")
    p.add_argument("--manifest", type=Path, required=True)
    p.add_argument("--reference-dump", type=Path)
    p.add_argument("--out", type=Path, required=True)

    args = ap.parse_args(argv)
    try:
        if args.command == "probe-manifest":
            _emit(probe_manifest(args.manifest))
            return 0
        if args.command == "inventory":
            result = inventory_manifest(args.manifest)
            extra = []
            if args.weights_bin:
                extra.append(classify_file(args.weights_bin))
            extra.extend(classify_file(f) for f in args.extra_file)
            if extra:
                result["extra_files"] = extra
            _emit(result)
            return 0
        if args.command == "check-vectors":
            data = args.vectors.read_bytes()
            result = parse_pnebv(data)
            result["path"] = str(args.vectors)
            result["bytes"] = len(data)
            _emit(result)
            # Structurally exact still reports unpinned (pin is zero
            # in boundary_vectors.h); that is not proof, but the file
            # is well-formed, so exit 0 only for that blocker.
            return 0 if result["blocker"] == "boundary_vectors_unpinned" else 2
        if args.command == "generate":
            return _generate(args)
    except (BoundaryVectorError, ValidationError, OSError) as e:
        _emit({"status": "FAIL", "error": str(e)}, sys.stderr)
        return 2
    return 2


def _generate(args) -> int:
    if args.out.exists():
        _emit({"status": "FAIL_CLOSED",
               "error": f"refusing to overwrite existing {args.out}"},
              sys.stderr)
        return 2
    inventory = inventory_manifest(args.manifest)
    if not inventory["audited_export"]["verified"]:
        _emit({"status": "FAIL_CLOSED",
               "blocker": "audited_export_not_verified",
               "reasons": inventory["audited_export"]["reasons"],
               "missing_evidence": MISSING_EVIDENCE}, sys.stderr)
        return 2
    if args.reference_dump is None:
        _emit({"status": "FAIL_CLOSED",
               "blocker": "boundary_reference_dump_missing",
               "detail": "weights/manifest alone cannot yield boundary "
                         "samples; no output created",
               "missing_evidence": MISSING_EVIDENCE}, sys.stderr)
        return 2
    dump_bytes = args.reference_dump.read_bytes()
    try:
        dump = json.loads(dump_bytes.decode("utf-8"))
    except (UnicodeError, json.JSONDecodeError) as e:
        raise BoundaryVectorError(f"cannot read reference dump: {e}") from e
    encoded = build_pnebv(dump)
    parsed = parse_pnebv(encoded)
    if parsed["max_abs_err_milli"] > parsed["tolerance_milli"]:
        raise BoundaryVectorError(
            "milli error exceeds tolerance_milli; refusing to emit")
    if parsed["blocks"] != 4:  # encoder/parser disagreement: never emit
        raise BoundaryVectorError(
            f"internal check failed: {parsed['blocker']}")
    sidecar = {
        "format": "pne-boundary-vectors-provenance-v1",
        "vectors_file": str(args.out),
        "vectors_bytes": len(encoded),
        "vectors_sha256": parsed["file_sha256"],
        "export_sha256": AUDITED_STAGE_SHA256,
        "manifest": str(args.manifest),
        "reference_dump": str(args.reference_dump),
        "reference_dump_sha256": hashlib.sha256(dump_bytes).hexdigest(),
        "source_kind": dump["source_kind"],
        "source_description": dump["source_description"],
        "tolerance_milli": parsed["tolerance_milli"],
        "max_abs_err_milli": parsed["max_abs_err_milli"],
        "records": parsed["records"],
        "transition_records": [
            {k: r[k] for k in ("name", "stage_offset", "byte_length",
                               "slice_sha256")}
            for r in inventory["transition_records"]],
        "pin_status": "unpinned: pinning vectors_sha256 into "
                      "boundary_vectors.h is a separate reviewed step",
    }
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(encoded)
    sidecar_path = args.out.with_suffix(args.out.suffix + ".provenance.json")
    sidecar_path.write_text(json.dumps(sidecar, indent=2) + "\n",
                            encoding="utf-8")
    _emit({"status": "EMITTED_UNPINNED", **sidecar,
           "provenance_sidecar": str(sidecar_path)})
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
