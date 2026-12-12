#!/usr/bin/env python3
"""Executable route to a real pne-boundary-reference-dump-v1.

Honest scope (docs/NEURAL_EVIDENCE_GATES.md blockers 1-3,
docs/REFERENCE_DUMP_ROUTE.md):

* ``discover`` (read-only): scan owner-PC roots for the audited packed
  export (probe-manifest + inventory via tools/boundary_vectors.py),
  the ceded NGX DLLs (size/SHA-256 + PE export/import *names* parsed
  from bytes; the DLL is never loaded or executed), any reference
  implementation checkout (``nr_graph.cpp``), and external GPU/NGX
  runtime evidence (``nvidia-smi`` query, System32 ``nvcuda.dll`` /
  ``nvngx*.dll`` names). Emits a verdict JSON naming every concrete
  blocker and the next executable step. Weights/DLL payloads are
  hashed, never printed, copied or uploaded.
* ``semantics-probe`` (read-only): inventory every metadata field a
  real manifest actually carries (tensor key sets, fields beyond the
  known container keys, transition-record metadata verbatim). If the
  manifest carries no dtype/shape/scale fields, the verdict says so;
  semantics are never inferred from record sizes.
* ``capture-plan``: exact per-block capture spec for one valid
  frame size, replicating Geometry::fromValid and the decoder
  stage table of the pinned OpenDLSS-NR commit (input/skip/
  expected/candidate files, element counts, NHWC/E4M3). The stock
  reference captureBoundaries() records post-block "block-N"
  outputs only, never the decoder skip-merge output, so the plan
  names the instrumentation point a real run must add.
* ``assemble-dump``: build pne-boundary-reference-dump-v1 ONLY from
  captured activation files produced by executing the real model /
  a proven reference (expected) and a candidate implementation
  (candidate), plus a manifest that passes the audited profile.
  Requires structured provenance (pinned reference repo/commit/
  capture point/instrumentation, input-features SHA-256 + valid
  size, candidate implementation/version), input+skip captures
  per block (candidate reproducibility), dims/layout/dtype equal
  to the pinned geometry, expected/input/skip values exactly on
  the E4M3 grid, and max error within tolerance. Refuses
  synthetic sources, identical expected/candidate files and
  all-zero error (a copy is not proof). Without captures it cannot
  run, and nothing here fabricates samples from weights.

Why discovery alone cannot produce the dump: the ceded
``nvngx_dlssnr.dll`` is an NGX feature DLL. Even on a PC with an
External GPU + driver + NGX runtime it exposes a black-box feature
(final frame out), not intermediate activations at blocks
48/56/62/66, and it does not run at all without that hardware.
Boundary samples therefore need an instrumented reference execution
(e.g. the OpenDLSS-NR graph pinned in the layout audit) proven
against the ceded model, or manifest semantics evidenced well
enough to compute them -- neither exists in this repo today.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import platform
import re
import shutil
import struct
import subprocess
import sys
from collections import Counter
from pathlib import Path

try:  # package import (tests) and direct script execution both work
    from tools.boundary_vectors import (
        AUDITED_STAGE_BYTES,
        AUDITED_STAGE_SHA256,
        KNOWN_WEIGHTS_BIN_BYTES,
        TRANSITION_CHANNELS,
        BoundaryVectorError,
        build_pnebv,
        classify_file,
        inventory_manifest,
        probe_manifest,
        sha256_file,
    )
except ImportError:  # pragma: no cover - exercised by CLI use
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from boundary_vectors import (  # type: ignore
        AUDITED_STAGE_BYTES,
        AUDITED_STAGE_SHA256,
        KNOWN_WEIGHTS_BIN_BYTES,
        TRANSITION_CHANNELS,
        BoundaryVectorError,
        build_pnebv,
        classify_file,
        inventory_manifest,
        probe_manifest,
        sha256_file,
    )

KNOWN_TENSOR_KEYS = {"name", "block", "layer", "parameter", "stage",
                     "stageOffset", "byteLength"}
SEMANTIC_KEY_HINTS = ("dtype", "shape", "scale", "zero", "layout",
                      "order", "stride", "quant", "format", "type")
BOUNDARY_EXPORT_HINTS = ("boundary", "activation", "block", "debug",
                         "capture", "intermediate", "tensor")
MAX_SCAN_FILES = 20000
MAX_PE_NAMES = 512


class RouteError(ValueError):
    pass


# Pinned instrumented reference (docs/DLSSNR_310_8_3_LAYOUT_AUDIT.md):
# OpenDLSS-NR at this commit; its layout formulas match all 153
# audited records. Its stock captureBoundaries() records "block-N"
# AFTER each whole block and never the decoder skip-merge output,
# so a transition capture additionally requires instrumentation at
# the merged activation (see capture_plan()).
PINNED_REFERENCE_REPO = "maanHimself/OpenDLSS-NR"
PINNED_REFERENCE_COMMIT = "9d08f4184bbcb9d858e2fb7a7834ec0837a9d2f1"
REQUIRED_CAPTURE_POINT = "decoder_skip_merge_merged"
# Decoder stages in pinned src/nr_graph.cpp (decoderStages[]):
# block -> (channels c, low level index, high level index,
#           skip source block whose output is the skip tensor).
# Transition: 2c->c GEMM at the low level (f16), nearest 2x
# upsample, + skip * transitionScale (f16 FMA), E4M3 publication
# at the high level (docs/network.md "Transitions").
TRANSITION_STAGES = {
    48: {"channels": 256, "low_level": 4, "high_level": 3,
         "skip_source_block": 22, "stage_blocks": [48, 55]},
    56: {"channels": 128, "low_level": 3, "high_level": 2,
         "skip_source_block": 14, "stage_blocks": [56, 61]},
    62: {"channels": 64, "low_level": 2, "high_level": 1,
         "skip_source_block": 8, "stage_blocks": [62, 65]},
    66: {"channels": 32, "low_level": 1, "high_level": 0,
         "skip_source_block": 4, "stage_blocks": [66, 69]},
}


def _align_up(v: int, a: int) -> int:
    return (v + a - 1) // a * a


def _field_alignment(valid: int) -> int:
    reductions, size = 0, valid
    for level in range(6):
        half = _align_up((size + 1) // 2, 4)
        if half < size:
            reductions += 1
        if level == 0 and half % 8:
            reductions += 1
        size = half
    return 1 << reductions


def reference_geometry(valid_width: int, valid_height: int) -> dict:
    """Geometry::fromValid replication (pinned nr_graph.cpp).

    Raises RouteError for sizes the reference itself refuses
    (level 0 not a whole number of 8-pixel windows).
    """
    for v in (valid_width, valid_height):
        if isinstance(v, bool) or not isinstance(v, int) or v < 1:
            raise RouteError("valid width/height must be integers >= 1")
    align_w = _field_alignment(valid_width)
    align_h = _field_alignment(valid_height)
    full_w = max(320, _align_up(valid_width, align_w))
    full_h = max(320, _align_up(valid_height, align_h))
    if full_w % (4 * align_w) == 0 and full_h % (4 * align_h) == 0:
        full_w += align_w
    levels, w, h = [], full_w, full_h
    for _ in range(6):
        w = _align_up((w + 1) // 2, 4)
        h = _align_up((h + 1) // 2, 4)
        levels.append({"width": w, "height": h})
    if levels[0]["width"] % 8 or levels[0]["height"] % 8:
        raise RouteError(
            f"unsupported size {valid_width}x{valid_height}: level 0 "
            f"({levels[0]['width']}x{levels[0]['height']}) is not a "
            "whole number of 8-pixel windows (reference refuses it; "
            "use at least 33 pixels on each axis)")
    return {"valid_width": valid_width, "valid_height": valid_height,
            "field_width": full_w, "field_height": full_h,
            "levels": levels}


def capture_plan(valid_width: int, valid_height: int) -> dict:
    """Exact capture spec for one real reference+candidate run.

    Per transition block: input = stage input at the low level
    ([low_rows][2c] E4M3), skip = encoder skip at the high level
    ([high_rows][c] E4M3), expected = decoder skip-merge output
    ([high_rows][c] E4M3, NHWC token-major), candidate = candidate
    implementation output for the same input+skip+weights. All
    files f32le decoded values. This is a plan only: it contains
    no samples and proves nothing until a real run fills it.
    """
    geo = reference_geometry(valid_width, valid_height)
    records = []
    for block in sorted(TRANSITION_STAGES):
        stage = TRANSITION_STAGES[block]
        c = stage["channels"]
        low = geo["levels"][stage["low_level"]]
        high = geo["levels"][stage["high_level"]]
        records.append({
            "block": block, "in_c": 2 * c, "out_c": c,
            "in_h": low["height"], "in_w": low["width"],
            "out_h": high["height"], "out_w": high["width"],
            "layout": "NHWC", "dtype": "e4m3",
            "capture_format": "f32le",
            "capture_point": REQUIRED_CAPTURE_POINT,
            "stock_boundary_name": f"block-{block}",
            "stock_boundary_warning": (
                f"stock captureBoundaries 'block-{block}' is the "
                "post-block output at the same high-level shape; "
                "it is NOT the transition merged output and must "
                "not be used as expected"),
            "skip_source_block": stage["skip_source_block"],
            "files": {
                "input_file": {
                    "name": f"b{block}_input.f32",
                    "elements": 2 * c * low["width"] * low["height"],
                    "contents": "[low_rows][2c] E4M3 stage input, "
                                "decoded to f32"},
                "skip_file": {
                    "name": f"b{block}_skip.f32",
                    "elements": c * high["width"] * high["height"],
                    "contents": "[high_rows][c] E4M3 encoder skip "
                                f"(block {stage['skip_source_block']} "
                                "output), decoded to f32"},
                "expected_file": {
                    "name": f"b{block}_expected.f32",
                    "elements": c * high["width"] * high["height"],
                    "contents": "[high_rows][c] E4M3 decoder "
                                "skip-merge output, decoded to f32"},
                "candidate_file": {
                    "name": f"b{block}_candidate.f32",
                    "elements": c * high["width"] * high["height"],
                    "contents": "candidate output for the same "
                                "input+skip+transition weights"},
            },
        })
    return {
        "format": "pne-boundary-capture-plan-v1",
        "reference": {"repo": PINNED_REFERENCE_REPO,
                      "commit": PINNED_REFERENCE_COMMIT,
                      "capture_point": REQUIRED_CAPTURE_POINT,
                      "instrumentation_required": (
                          "stock captureBoundaries does not record "
                          "the decoder skip-merge output; patch the "
                          "pinned graph to also dump, per decoder "
                          "stage, stageInput (input), stage.skip "
                          "(skip) and merged (expected) activations "
                          "decoded E4M3->f32le, and record the "
                          "instrumentation diff/hash in the capture "
                          "manifest provenance")},
        "geometry": geo,
        "records": records,
        "capture_manifest_requirements": (
            "pne-boundary-capture-v1 with structured provenance: "
            "reference{repo,commit,capture_point,instrumentation}, "
            "input{valid_width,valid_height,features_sha256,"
            "description}, candidate{implementation,version}; "
            "assemble-dump validates all of it fail-closed"),
        "scope": "plan only; no samples, no proof",
    }


def _e4m3_values() -> frozenset:
    """Exact OCP E4M3 finite values (NaN pattern excluded)."""
    values = set()
    for bits in range(256):
        sign = -1.0 if bits & 0x80 else 1.0
        exp, mant = (bits >> 3) & 0xF, bits & 0x7
        if exp == 0xF and mant == 0x7:
            continue  # NaN
        if exp == 0:
            values.add(sign * (mant / 8) * 2 ** -6)
        else:
            values.add(sign * (1 + mant / 8) * 2 ** (exp - 7))
    return frozenset(values)


E4M3_VALUES = _e4m3_values()


def _require_e4m3_grid(values, label: str) -> None:
    off_grid = set(values) - E4M3_VALUES
    if off_grid:
        raise RouteError(
            f"{label}: value {sorted(off_grid)[0]!r} is not on the "
            "E4M3 grid; an E4M3 publication decoded to f32 must be "
            "exact (wrong capture point, dtype or scaling?)")


def _is_sha256_hex(value) -> bool:
    return (isinstance(value, str) and len(value) == 64
            and all(ch in "0123456789abcdef" for ch in value))


def validate_capture_provenance(capture: dict) -> dict:
    """Structured provenance, fail-closed. Returns the geometry
    the capture records must match exactly."""
    ref = capture.get("reference")
    if not isinstance(ref, dict):
        raise RouteError("capture provenance: reference{} required")
    if ref.get("repo") != PINNED_REFERENCE_REPO:
        raise RouteError(
            f"reference.repo must be {PINNED_REFERENCE_REPO}")
    if ref.get("commit") != PINNED_REFERENCE_COMMIT:
        raise RouteError(
            "reference.commit must be the pinned "
            f"{PINNED_REFERENCE_COMMIT}")
    if ref.get("capture_point") != REQUIRED_CAPTURE_POINT:
        raise RouteError(
            f"reference.capture_point must be "
            f"{REQUIRED_CAPTURE_POINT} (stock block-N boundaries "
            "are post-block outputs, not transition outputs)")
    if not (isinstance(ref.get("instrumentation"), str)
            and ref["instrumentation"].strip()):
        raise RouteError(
            "reference.instrumentation must describe the capture "
            "instrumentation (diff/hash) applied to the pinned "
            "graph")
    inp = capture.get("input")
    if not isinstance(inp, dict):
        raise RouteError("capture provenance: input{} required")
    if not _is_sha256_hex(inp.get("features_sha256")):
        raise RouteError(
            "input.features_sha256 must be the SHA-256 of the "
            "exact input-features file fed to both reference and "
            "candidate")
    if not (isinstance(inp.get("description"), str)
            and inp["description"].strip()):
        raise RouteError("input.description must be non-empty")
    geo = reference_geometry(inp.get("valid_width"),
                             inp.get("valid_height"))
    cand = capture.get("candidate")
    if not isinstance(cand, dict):
        raise RouteError("capture provenance: candidate{} required")
    for key in ("implementation", "version"):
        if not (isinstance(cand.get(key), str)
                and cand[key].strip()):
            raise RouteError(f"candidate.{key} must be non-empty")
    return geo


# ------------------------------------------------------------------- PE
def _cstr(data: bytes, off: int, limit: int = 512) -> str | None:
    if off < 0 or off >= len(data):
        return None
    end = data.find(b"\0", off, min(len(data), off + limit))
    if end < 0:
        return None  # overlong/unterminated: caller flags truncation
    try:
        return data[off:end].decode("ascii")
    except UnicodeDecodeError:
        return None


def parse_pe_names(data: bytes) -> dict:
    """Export/import names from PE bytes. Never loads the DLL.

    Bounded and fail-soft: malformed input yields an ``error`` field,
    not an exception, so discovery can inventory unknown binaries.
    """
    out: dict = {"exports": [], "imports": [], "machine": None,
                 "error": None, "exports_total": None,
                 "exports_truncated": False,
                 "imports_truncated": False,
                 "names_truncated": False}
    try:
        if len(data) < 0x40 or data[:2] != b"MZ":
            out["error"] = "not a PE (no MZ header)"
            return out
        pe_off = struct.unpack_from("<I", data, 0x3C)[0]
        if pe_off + 24 > len(data) or data[pe_off:pe_off + 4] != b"PE\0\0":
            out["error"] = "not a PE (no PE signature)"
            return out
        machine, n_sections = struct.unpack_from("<HH", data, pe_off + 4)
        opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
        out["machine"] = hex(machine)
        opt = pe_off + 24
        if opt + opt_size > len(data) or opt_size < 96:
            out["error"] = "truncated optional header"
            return out
        magic = struct.unpack_from("<H", data, opt)[0]
        dd_base = opt + (112 if magic == 0x20B else 96)  # PE32+ / PE32
        sections = []
        sec_off = opt + opt_size
        for i in range(min(n_sections, 96)):
            off = sec_off + i * 40
            if off + 40 > len(data):
                break
            vsize, vaddr, raw_size, raw_ptr = struct.unpack_from(
                "<IIII", data, off + 8)
            sections.append((vaddr, max(vsize, raw_size), raw_ptr))

        def rva_to_off(rva: int) -> int | None:
            for vaddr, span, raw_ptr in sections:
                if vaddr <= rva < vaddr + span:
                    return raw_ptr + (rva - vaddr)
            return rva if rva < len(data) else None

        def directory(index: int) -> tuple[int, int]:
            off = dd_base + index * 8
            if off + 8 > opt + opt_size:
                return 0, 0
            return struct.unpack_from("<II", data, off)

        exp_rva, _ = directory(0)
        if exp_rva:
            off = rva_to_off(exp_rva)
            if off is not None and off + 40 <= len(data):
                n_names = struct.unpack_from("<I", data, off + 24)[0]
                out["exports_total"] = n_names
                # A capped name list must never be read as "no
                # boundary export": the hint could sit past the cap.
                out["exports_truncated"] = n_names > MAX_PE_NAMES
                names_rva = struct.unpack_from("<I", data, off + 32)[0]
                names_off = rva_to_off(names_rva)
                if names_off is not None:
                    for i in range(min(n_names, MAX_PE_NAMES)):
                        if names_off + i * 4 + 4 > len(data):
                            break
                        name_rva = struct.unpack_from(
                            "<I", data, names_off + i * 4)[0]
                        name_off = rva_to_off(name_rva)
                        name = (_cstr(data, name_off)
                                if name_off is not None else None)
                        if name:
                            out["exports"].append(name)
                        elif name_rva:
                            out["names_truncated"] = True
        imp_rva, _ = directory(1)
        if imp_rva:
            off = rva_to_off(imp_rva)
            out["imports_truncated"] = True
            for i in range(256):
                if off is None or off + i * 20 + 20 > len(data):
                    break
                desc = data[off + i * 20: off + i * 20 + 20]
                if desc == b"\0" * 20:
                    out["imports_truncated"] = False
                    break
                name_rva = struct.unpack_from("<I", desc, 12)[0]
                name_off = rva_to_off(name_rva)
                name = _cstr(data, name_off) if name_off is not None else None
                if name:
                    out["imports"].append(name)
                elif name_rva:
                    out["names_truncated"] = True
    except (struct.error, IndexError) as e:  # fail-soft inventory
        out["error"] = f"PE parse failed: {e}"
    if len(set(out["exports"])) > MAX_PE_NAMES:
        out["exports_truncated"] = True
    if len(set(out["imports"])) > MAX_PE_NAMES:
        out["imports_truncated"] = True
    out["exports"] = sorted(set(out["exports"]))[:MAX_PE_NAMES]
    out["imports"] = sorted(set(out["imports"]))[:MAX_PE_NAMES]
    return out


# --------------------------------------------------------- semantics probe
def _bounded(value):
    """Manifest metadata verbatim, bounded so a stray huge field
    cannot turn the probe into a payload dump."""
    if isinstance(value, str):
        return value[:256]
    if isinstance(value, list):
        return [_bounded(v) for v in value[:32]]
    if isinstance(value, dict):
        return {k: _bounded(v) for k, v in list(value.items())[:32]}
    return value


# Graph metadata caps: generous enough for the real ceded manifest
# (67 blocks / 157 tensors evidenced 2026-12-12) to be emitted
# whole, finite so a stray huge manifest cannot flood the artifact.
# Every cap that bites is reported with a *_truncated flag; a
# truncated list must never be read as the complete graph.
MAX_GRAPH_BLOCKS = 512
MAX_GRAPH_TENSORS = 1024
MAX_GRAPH_LIST = 1024
MAX_SEMANTIC_VALUES = 1024
GRAPH_TENSOR_KEYS = ("name", "block_id", "shape", "offset", "size",
                     "dtype", "layout", "is_input", "is_intermediate",
                     "is_output", "is_weight")


def _bounded_graph(value, depth=0):
    """Declared graph metadata verbatim under graph caps (strings
    512, lists MAX_GRAPH_LIST, dicts 64 keys, depth 8). Returns
    (value, truncated)."""
    if isinstance(value, str):
        return value[:512], len(value) > 512
    if isinstance(value, list):
        if depth >= 8:
            return [], bool(value)
        out, truncated = [], len(value) > MAX_GRAPH_LIST
        for item in value[:MAX_GRAPH_LIST]:
            bounded, cut = _bounded_graph(item, depth + 1)
            out.append(bounded)
            truncated = truncated or cut
        return out, truncated
    if isinstance(value, dict):
        if depth >= 8:
            return {}, bool(value)
        out, truncated = {}, len(value) > 64
        for key, item in list(value.items())[:64]:
            bounded, cut = _bounded_graph(item, depth + 1)
            out[key] = bounded
            truncated = truncated or cut
        return out, truncated
    return value, False


def _decode_weights_sha256(value):
    """Real ceded schema: list of 4 uint64, big-endian words
    (staging run 49037045959 declared words decode exactly to
    the evidenced pin 836f445d...edd548f4). Valid list -> hex
    string; anything else stays verbatim (bounded), never
    invented."""
    if (isinstance(value, list) and len(value) == 4 and all(
            isinstance(v, int) and not isinstance(v, bool)
            and 0 <= v < 1 << 64 for v in value)):
        return "".join(f"{v:016x}" for v in value)
    return _bounded_graph(value)[0]


def _graph_metadata(m: dict, tensors: list) -> dict:
    """Complete-but-bounded graph metadata exactly as declared:
    blocks verbatim, topo_order, version, source_commit, totals
    and the tensor inventory (metadata only, never payload).
    Absent fields stay absent (None), never invented."""
    blocks = m.get("blocks") if isinstance(m.get("blocks"), list) else []
    bounded_blocks, blocks_truncated = _bounded_graph(
        blocks[:MAX_GRAPH_BLOCKS])
    blocks_truncated = blocks_truncated or len(blocks) > MAX_GRAPH_BLOCKS
    topo = m.get("topo_order")
    topo_list = topo if isinstance(topo, list) else None
    block_ids = [b.get("id") for b in blocks if isinstance(b, dict)]
    topo_is_permutation = None
    if topo_list is not None and len(block_ids) == len(blocks) and all(
            isinstance(i, int) and not isinstance(i, bool)
            for i in block_ids):
        topo_is_permutation = (
            len(topo_list) == len(block_ids)
            and sorted(topo_list, key=repr)
            == sorted(block_ids, key=repr)
            and len(set(map(repr, topo_list))) == len(topo_list))
    tensor_rows = []
    for t in tensors[:MAX_GRAPH_TENSORS]:
        if not isinstance(t, dict):
            continue
        # Shape verbatim (no 16-value cap): it is a short dim list.
        tensor_rows.append({k: _bounded_graph(t[k])[0]
                            for k in GRAPH_TENSOR_KEYS if k in t})
    version = None
    if any(k in m for k in ("version_major", "version_minor",
                            "version_patch")):
        version = {k: _bounded_graph(m.get(k))[0] for k in
                   ("version_major", "version_minor", "version_patch")}
    return {
        "model_name": _bounded_graph(m.get("model_name"))[0],
        "source_commit": _bounded_graph(m.get("source_commit"))[0],
        "version": version,
        "total_weights_size": _bounded_graph(
            m.get("total_weights_size"))[0],
        "max_dispatch_threads": _bounded_graph(
            m.get("max_dispatch_threads"))[0],
        "max_intermediate_size": _bounded_graph(
            m.get("max_intermediate_size"))[0],
        "weights_sha256": _decode_weights_sha256(m.get("weights_sha256")),
        "block_count": len(blocks),
        "block_key_sets": [
            {"keys": list(keys), "count": count}
            for keys, count in sorted(Counter(
                tuple(sorted(b.keys())) for b in blocks
                if isinstance(b, dict)).items())],
        "blocks": bounded_blocks,
        "blocks_truncated": blocks_truncated,
        "topo_order": (topo_list[:MAX_GRAPH_LIST]
                       if topo_list is not None else None),
        "topo_order_truncated": bool(
            topo_list is not None and len(topo_list) > MAX_GRAPH_LIST),
        "topo_order_is_permutation_of_block_ids": topo_is_permutation,
        "tensor_count": len(tensors),
        "tensors": tensor_rows,
        "tensors_truncated": len(tensors) > MAX_GRAPH_TENSORS,
    }


def semantics_probe(manifest_path: Path) -> dict:
    try:
        m = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as e:
        raise RouteError(f"cannot read manifest: {e}") from e
    if not isinstance(m, dict):
        raise RouteError("manifest must be a JSON object")
    tensors = m.get("tensors") if isinstance(m.get("tensors"), list) else []
    key_sets = Counter()
    extra_keys: Counter = Counter()
    semantic_values: dict[str, set] = {}
    transition_records = []
    for t in tensors:
        if not isinstance(t, dict):
            continue
        key_sets[tuple(sorted(t.keys()))] += 1
        for key in t:
            if key not in KNOWN_TENSOR_KEYS:
                extra_keys[key] += 1
                if any(h in key.lower() for h in SEMANTIC_KEY_HINTS):
                    semantic_values.setdefault(key, set()).add(
                        json.dumps(_bounded(t[key]), sort_keys=True))
        if (t.get("block") in TRANSITION_CHANNELS
                and t.get("name") == f"block{t.get('block')}.layer0.layer"):
            transition_records.append(
                {k: _bounded(v) for k, v in t.items()})
    stages = m.get("stages") if isinstance(m.get("stages"), list) else []
    graph = _graph_metadata(m, tensors)
    has_graph = bool(graph["block_count"] or graph["topo_order"])
    has_semantics = bool(semantic_values)
    semantic_sorted = {k: sorted(v)
                       for k, v in sorted(semantic_values.items())}
    return {
        "path": str(manifest_path),
        "bytes": manifest_path.stat().st_size,
        "sha256": sha256_file(manifest_path),
        "top_level_keys": sorted(m.keys()),
        "format": m.get("format"),
        "totals": _bounded(m.get("totals")),
        "stage_key_sets": sorted({tuple(sorted(s.keys()))
                                   for s in stages
                                   if isinstance(s, dict)}),
        "tensor_count": len(tensors),
        "tensor_key_sets": [
            {"keys": list(keys), "count": count}
            for keys, count in sorted(key_sets.items())],
        "extra_tensor_keys": dict(sorted(extra_keys.items())),
        # All distinct declared values (shapes included), capped
        # only at MAX_SEMANTIC_VALUES with truncation reported --
        # the old [:16] cap hid most real shapes.
        "semantic_field_values": {
            k: v[:MAX_SEMANTIC_VALUES]
            for k, v in semantic_sorted.items()},
        "semantic_field_values_truncated": {
            k: len(v) > MAX_SEMANTIC_VALUES
            for k, v in semantic_sorted.items()},
        "graph": graph,
        "transition_records": sorted(
            transition_records, key=lambda r: r.get("block", 0)),
        "intra_record_semantics_evidenced": has_semantics,
        "verdict": (
            "manifest carries semantic fields (see "
            "semantic_field_values) and declared graph metadata "
            "(see graph: blocks/topo_order verbatim); review both "
            "before claiming dtype/shape/scale/op/order"
            if has_semantics and has_graph else
            "manifest carries semantic fields (see "
            "semantic_field_values); review them before claiming "
            "dtype/shape/scale" if has_semantics else
            "manifest declares graph metadata (see graph: "
            "blocks/topo_order verbatim) but NO dtype/shape/scale/"
            "layout tensor fields; intra-record semantics are NOT "
            "evidenced by this manifest" if has_graph else
            "manifest carries NO dtype/shape/scale/layout fields "
            "beyond container keys; intra-record semantics are NOT "
            "evidenced by this manifest"),
        "scope": "metadata fields only; no tensor payload read",
    }


# ------------------------------------------------------------------ GPU
# The pinned reference graph needs Ada-or-newer (compute capability
# >= 8.9; Hopper 9.0 and Blackwell 10.x/12.x also qualify) plus
# Vulkan cooperative-matrix and FP8 shader extensions
# (docs/REFERENCE_DUMP_ROUTE.md). "An external GPU exists" evidences
# none of that, so gpu_probe reports each requirement separately
# and only from tool output: nvidia-smi compute_cap and the
# vulkaninfo extension list. Absent tools mean "not evidenced",
# never "hardware lacks it".
ADA_MIN_COMPUTE_CAP = 8.9
VULKAN_COOP_MATRIX_EXTENSIONS = ("VK_KHR_cooperative_matrix",
                                 "VK_NV_cooperative_matrix2")
VULKAN_FP8_EXTENSIONS = ("VK_EXT_shader_float8",
                         "VK_KHR_shader_float8")


def _parse_compute_cap(value: str):
    try:
        return float(value.strip())
    except (ValueError, AttributeError):
        return None


def gpu_probe(system32: Path | None = None, run=subprocess.run,
              vulkaninfo: str | None = None) -> dict:
    """Read-only external-GPU evidence. Runs only nvidia-smi's query mode
    and vulkaninfo --summary; never loads a ceded DLL."""
    result: dict = {"platform": platform.platform(),
                    "nvidia_smi": None, "gpus": [], "gpus_detail": [],
                    "system32_nvcuda": None, "system32_nvngx_dlls": [],
                    "vulkaninfo": None,
                    "vulkan_cooperative_matrix_extensions": [],
                    "vulkan_fp8_extensions": []}
    smi = shutil.which("nvidia-smi")
    if smi:
        result["nvidia_smi"] = smi
        # compute_cap first; older drivers reject the field, then
        # fall back to name/driver with compute_cap unknown (Ada+
        # stays unevidenced rather than guessed from the name).
        for query, with_cap in (
                ("name,driver_version,compute_cap", True),
                ("name,driver_version", False)):
            try:
                proc = run([smi, f"--query-gpu={query}",
                            "--format=csv,noheader"],
                           capture_output=True, text=True, timeout=30)
            except (OSError, subprocess.TimeoutExpired) as e:
                result["nvidia_smi_error"] = str(e)
                break
            if proc.returncode != 0:
                result["nvidia_smi_error"] = (
                    f"exit {proc.returncode}: "
                    f"{(proc.stderr or proc.stdout).strip()[:256]}")
                continue
            result.pop("nvidia_smi_error", None)
            for line in proc.stdout.splitlines():
                if not line.strip():
                    continue
                parts = [part.strip() for part in line.rsplit(",", 2)]
                if with_cap and len(parts) == 3:
                    name, driver, cap = parts
                    compute_cap = _parse_compute_cap(cap)
                elif len(parts) >= 2:
                    name, driver = parts[0], parts[-1]
                    compute_cap = None
                else:
                    name, driver, compute_cap = line.strip(), None, None
                result["gpus"].append(
                    f"{name}, {driver}" if driver else name)
                result["gpus_detail"].append({
                    "name": name, "driver_version": driver,
                    "compute_cap": compute_cap,
                    "ada_or_newer": bool(
                        compute_cap is not None
                        and compute_cap >= ADA_MIN_COMPUTE_CAP)})
            break
    if vulkaninfo is None:
        vulkaninfo = shutil.which("vulkaninfo")
    if vulkaninfo:
        result["vulkaninfo"] = vulkaninfo
        try:
            proc = run([vulkaninfo, "--summary"],
                       capture_output=True, text=True, timeout=30)
            if proc.returncode == 0:
                extensions = sorted({
                    token.strip(" :\t")
                    for line in proc.stdout.splitlines()
                    for token in line.split()
                    if token.strip(" :\t").startswith("VK_")})
                result["vulkan_extensions_evidenced"] = extensions
                result["vulkan_cooperative_matrix_extensions"] = [
                    e for e in VULKAN_COOP_MATRIX_EXTENSIONS
                    if e in extensions]
                result["vulkan_fp8_extensions"] = [
                    e for e in VULKAN_FP8_EXTENSIONS
                    if e in extensions]
            else:
                result["vulkaninfo_error"] = (
                    f"exit {proc.returncode}: "
                    f"{(proc.stderr or proc.stdout).strip()[:256]}")
        except (OSError, subprocess.TimeoutExpired) as e:
            result["vulkaninfo_error"] = str(e)
    if system32 is None and os.name == "nt":
        system32 = Path(os.environ.get("SystemRoot", r"C:\Windows")) \
            / "System32"
    if system32 is not None and system32.is_dir():
        result["system32_nvcuda"] = (system32 / "nvcuda.dll").is_file()
        dlls = sorted(p.name for p in system32.glob("nvngx*.dll"))
        result["system32_nvngx_dlls"] = dlls[:64]
        result["system32_nvngx_dlls_truncated"] = len(dlls) > 64
    result["nvidia_gpu_evidenced"] = bool(result["gpus"])
    result["ada_or_newer_evidenced"] = any(
        g["ada_or_newer"] for g in result["gpus_detail"])
    result["vulkan_cooperative_matrix_evidenced"] = bool(
        result["vulkan_cooperative_matrix_extensions"])
    result["vulkan_fp8_evidenced"] = bool(
        result["vulkan_fp8_extensions"])
    result["reference_gpu_requirements_evidenced"] = bool(
        result["ada_or_newer_evidenced"]
        and result["vulkan_cooperative_matrix_evidenced"]
        and result["vulkan_fp8_evidenced"])
    return result


# -------------------------------------------------------------- discovery
def _interesting(path: Path, size: int) -> str | None:
    name = path.name.lower()
    if name == "manifest.json" or name.endswith("-manifest.json"):
        return "manifest"
    if name.startswith("nvngx") and name.endswith(".dll"):
        return "ngx_dll"
    if name == "weights.bin" or size in (AUDITED_STAGE_BYTES,
                                         KNOWN_WEIGHTS_BIN_BYTES):
        return "weights_or_stage"
    if name == "nr_graph.cpp":
        return "reference_impl"
    if name.endswith(".dll"):
        return "dll"
    return None


def discover(roots: list[Path], gpu: dict | None = None) -> dict:
    manifests, dlls, weights, reference_impl = [], [], [], []
    scanned = 0
    truncated = False
    skipped_symlinks = 0
    scan_errors: list[str] = []
    root_reports = []
    visited_dirs: set[str] = set()
    for root in roots:
        exists = root.is_dir() and not root.is_symlink()
        root_reports.append({"root": str(root), "exists": exists})
        if not exists:
            continue
        for dirpath, dirnames, filenames in os.walk(
                root, onerror=lambda e: scan_errors.append(str(e))):
            # Overlapping roots (models + NR) scan each dir once.
            resolved_dir = str(Path(dirpath).resolve())
            if resolved_dir in visited_dirs:
                dirnames[:] = []
                continue
            visited_dirs.add(resolved_dir)
            kept = []
            for d in sorted(dirnames):
                if d in (".git", "__pycache__"):
                    continue
                if Path(dirpath, d).is_symlink():
                    skipped_symlinks += 1
                    continue
                kept.append(d)
            dirnames[:] = kept
            for filename in sorted(filenames):
                if scanned >= MAX_SCAN_FILES:
                    truncated = True
                    break
                scanned += 1
                path = Path(dirpath, filename)
                if path.is_symlink():
                    skipped_symlinks += 1
                    continue
                if not path.is_file():
                    continue
                try:
                    size = path.stat().st_size
                except OSError as e:
                    scan_errors.append(f"{path}: {e}")
                    continue
                kind = _interesting(path, size)
                if kind is None:
                    continue
                try:
                    if kind == "manifest":
                        entry: dict = {"path": str(path)}
                        try:
                            entry["probe"] = probe_manifest(path)
                            entry["semantics"] = semantics_probe(path)
                        except (RouteError, BoundaryVectorError,
                                OSError) as e:
                            entry["probe_error"] = str(e)
                        if entry.get("probe", {}).get("is_packed_v1"):
                            try:
                                inv = inventory_manifest(path)
                                entry["audited_export"] = inv[
                                    "audited_export"]
                                entry["transition_blocks_present"] = inv[
                                    "transition_blocks_present"]
                                entry["transition_records"] = [
                                    {k: r[k] for k in
                                     ("name", "stage_offset",
                                      "byte_length",
                                      "reference_size_match",
                                      "slice_sha256")}
                                    for r in inv["transition_records"]]
                            except Exception as e:  # inventory is
                                # evidence, a failure is a finding
                                entry["inventory_error"] = str(e)
                        manifests.append(entry)
                    elif kind in ("ngx_dll", "dll"):
                        entry = classify_file(path)
                        entry["kind"] = kind
                        if kind == "ngx_dll":
                            # Names only; DLL is parsed, never loaded.
                            # A huge file is not read whole into RAM.
                            if size > 512 * 1024 * 1024:
                                entry["pe"] = {
                                    "exports": [], "imports": [],
                                    "machine": None,
                                    "error": "dll too large to parse "
                                             "in memory; PE names "
                                             "not evidenced",
                                    "exports_truncated": True}
                            else:
                                entry["pe"] = parse_pe_names(
                                    path.read_bytes())
                        dlls.append(entry)
                    elif kind == "weights_or_stage":
                        weights.append(classify_file(path))
                    elif kind == "reference_impl":
                        reference_impl.append(
                            {"path": str(path), "bytes": size,
                             "sha256": sha256_file(path)})
                except OSError as e:
                    scan_errors.append(f"{path}: {e}")
            if truncated:
                break
        if truncated:
            break

    if gpu is None:
        gpu = gpu_probe()
    audited = [m for m in manifests
               if m.get("audited_export", {}).get("verified")]
    ngx_dlls = [d for d in dlls if d["kind"] == "ngx_dll"]
    dlssnr = [d for d in ngx_dlls
              if Path(d["path"]).name.lower() == "nvngx_dlssnr.dll"]
    boundary_exports = sorted({
        name for d in dlssnr
        for name in d.get("pe", {}).get("exports", [])
        if any(h in name.lower() for h in BOUNDARY_EXPORT_HINTS)})
    pe_incomplete = any(
        d.get("pe", {}).get("error")
        or d.get("pe", {}).get("exports_truncated")
        or d.get("pe", {}).get("names_truncated")
        for d in dlssnr)
    roots_missing = [r["root"] for r in root_reports if not r["exists"]]
    # An incomplete scan (cap hit, unreadable dirs/files, skipped
    # symlinks, missing roots) cannot prove absence: every
    # "not found" below becomes "not found in the scanned portion".
    scan_complete = not (truncated or scan_errors or skipped_symlinks
                         or roots_missing)
    absence = ("" if scan_complete else
               " in the scanned portion; the scan was incomplete "
               f"(truncated={truncated}, scan_errors="
               f"{len(scan_errors)}, skipped_symlinks="
               f"{skipped_symlinks}, roots_missing={roots_missing}), "
               "so absence is NOT proven")

    blockers: list[str] = []
    next_steps: list[str] = []
    if not scan_complete:
        blockers.append(
            "discovery scan incomplete: "
            f"files_scanned={scanned} truncated_at_cap={truncated} "
            f"scan_errors={scan_errors[:4]} "
            f"skipped_symlinks={skipped_symlinks} "
            f"roots_missing={roots_missing}; absence findings below "
            "are inconclusive, not proof")
        next_steps.append(
            "narrow --root to the model/original folders (or fix the "
            "unreadable/missing roots) and rerun discover so the scan "
            "completes under the cap")
    if not manifests:
        blockers.append(
            f"no manifest.json found under scanned roots{absence}")
        next_steps.append(
            "point --root at Desktop\\NR\\models (and the folder "
            "holding the packed export) and rerun discover")
    elif not audited:
        blockers.append(
            "audited packed export not located/verified: no manifest "
            "passed the audited profile (71 blocks / 153 tensors / "
            f"stage {AUDITED_STAGE_BYTES} bytes / SHA-256 "
            f"{AUDITED_STAGE_SHA256})" + absence)
        next_steps.append(
            "read each manifest probe/semantics verdict above; if "
            "models\\test\\manifest.json is not packed-v1, locate the "
            "exported model directory (manifest.json + model\\ stage) "
            "from the 310.8.3 archive on the PC and rerun with that "
            "--root; do not copy weights into the repo")
    if not any(m.get("semantics", {}).get(
            "intra_record_semantics_evidenced") for m in manifests):
        blockers.append(
            "intra-record tensor semantics not evidenced: no scanned "
            "manifest carries dtype/shape/scale/layout fields" + absence)
    if not dlssnr:
        blockers.append(
            f"nvngx_dlssnr.dll not found under scanned roots{absence}")
        next_steps.append(
            "rerun with --root Desktop\\NR\\models\\original (where "
            "the ceded DLLs live) if that folder was not scanned")
    if not gpu.get("nvidia_gpu_evidenced"):
        blockers.append(
            "no external GPU evidenced on this PC (nvidia-smi absent/"
            "failed or no GPU listed): the NGX DLL cannot execute "
            "here at all")
    elif not gpu.get("ada_or_newer_evidenced"):
        blockers.append(
            "External GPU evidenced but Ada-or-newer is NOT evidenced "
            f"(gpus_detail={gpu.get('gpus_detail')}): the pinned "
            "reference graph requires compute capability >= 8.9; a "
            "GPU name/driver alone does not prove it")
    elif not (gpu.get("vulkan_cooperative_matrix_evidenced")
              and gpu.get("vulkan_fp8_evidenced")):
        blockers.append(
            "Ada-or-newer GPU evidenced but Vulkan cooperative-matrix"
            "/FP8 extensions are NOT evidenced "
            f"(cooperative_matrix={gpu.get('vulkan_cooperative_matrix_extensions')}, "
            f"fp8={gpu.get('vulkan_fp8_extensions')}, "
            f"vulkaninfo={gpu.get('vulkaninfo')!r}): the pinned "
            "reference graph cannot be claimed runnable until "
            "vulkaninfo evidences both extension classes")
    if boundary_exports:
        boundary_note = (
            f"exports hinting at boundary access: {boundary_exports} "
            "(review required)")
    elif pe_incomplete:
        boundary_note = (
            "PE export list incomplete (parse error or truncation), "
            "so absence of a boundary-access export is NOT proven")
    else:
        boundary_note = \
            "no export name evidences intermediate-activation access"
    blockers.append(
        "NGX boundary capture unavailable: nvngx_dlssnr.dll is a "
        "black-box NGX feature (final frame only); " + boundary_note
        + ", so executing it cannot yield block 48/56/62/66 samples")
    if not reference_impl:
        blockers.append(
            "no instrumented reference implementation found "
            "(nr_graph.cpp absent under scanned roots" + absence +
            "): the only route to boundary samples -- executing a "
            "reference graph proven against the ceded model with "
            "per-block capture -- is not present on this PC yet")
        next_steps.append(
            "on the PC, obtain/build the OpenDLSS-NR reference graph "
            "pinned in docs/DLSSNR_310_8_3_LAYOUT_AUDIT.md "
            "(commit 9d08f4184bbcb9d858e2fb7a7834ec0837a9d2f1), "
            "instrument blocks 48/56/62/66 to write expected "
            "activations (f32le) + capture manifest, run the "
            "candidate implementation for candidate activations, "
            "then assemble-dump (see docs/REFERENCE_DUMP_ROUTE.md)")
    next_steps.append(
        "candidate outputs at blocks 48/56/62/66 must also exist "
        "(host/PS4 candidate implementation); expected-only captures "
        "cannot form [expected, candidate] pairs")

    return {
        "format": "pne-reference-dump-discovery-v1",
        "roots": root_reports,
        "roots_missing": roots_missing,
        "files_scanned": scanned,
        "scan_truncated_at_cap": truncated,
        "scan_complete": scan_complete,
        "scan_errors": scan_errors[:16],
        "skipped_symlinks": skipped_symlinks,
        "manifests": manifests,
        "dlls": dlls,
        "weights_or_stage_files": weights,
        "reference_impl_candidates": reference_impl,
        "gpu": gpu,
        "audited_export_located": bool(audited),
        "nvngx_dlssnr_located": bool(dlssnr),
        "boundary_export_hints": boundary_exports,
        "boundary_export_absence_proven": bool(
            dlssnr and not pe_incomplete and not boundary_exports),
        "dump_possible_now": False,
        "dump_possible_reason": (
            "discovery is read-only evidence; a dump additionally "
            "needs captured expected+candidate activations from real "
            "execution (assemble-dump), which do not exist yet"),
        "blockers": blockers,
        "next_steps": next_steps,
        "scope": "read-only; payloads hashed, never copied/uploaded; "
                 "no DLL loaded or executed",
    }


# ----------------------------------------------------------- assemble-dump
def _read_capture_values(path: Path, fmt: str) -> list[float]:
    if fmt == "f32le":
        data = path.read_bytes()
        if len(data) % 4:
            raise RouteError(f"{path}: f32le size not multiple of 4")
        return list(struct.unpack(f"<{len(data) // 4}f", data))
    if fmt == "json":
        values = json.loads(path.read_text(encoding="utf-8"))
        if not isinstance(values, list) or not all(
                isinstance(v, (int, float)) and not isinstance(v, bool)
                for v in values):
            raise RouteError(f"{path}: json capture must be a number list")
        return [float(v) for v in values]
    raise RouteError(f"capture format must be f32le|json, got {fmt!r}")


def assemble_dump(capture_path: Path, manifest_path: Path,
                  max_samples: int = 1024) -> tuple[dict, dict]:
    """Capture manifest -> (dump, provenance). Fail-closed throughout.

    Capture schema ``pne-boundary-capture-v1``: same provenance fields
    as the dump, records carry expected_file/candidate_file (relative
    to the capture manifest) + capture_format instead of samples.
    Element count per file must equal out_c*out_h*out_w exactly.
    """
    if max_samples < 16:
        raise RouteError("max_samples must be >= 16")
    inventory = inventory_manifest(manifest_path)
    if not inventory["audited_export"]["verified"]:
        raise RouteError(
            "audited export not verified for --manifest: "
            + "; ".join(inventory["audited_export"]["reasons"]))
    try:
        capture = json.loads(capture_path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as e:
        raise RouteError(f"cannot read capture manifest: {e}") from e
    if not isinstance(capture, dict) or \
            capture.get("format") != "pne-boundary-capture-v1":
        raise RouteError("capture format must be pne-boundary-capture-v1")
    if capture.get("source_kind") != "real_model_execution":
        raise RouteError(
            "source_kind must be real_model_execution; synthetic or "
            "derived captures must never become boundary vectors")
    if capture.get("export_sha256") != AUDITED_STAGE_SHA256:
        raise RouteError("export_sha256 must equal the audited stage "
                         "SHA-256")
    tolerance = capture.get("tolerance_milli")
    if (isinstance(tolerance, bool) or not isinstance(tolerance, int)
            or tolerance <= 0):
        raise RouteError("tolerance_milli must be an integer > 0")
    geo = validate_capture_provenance(capture)
    plan = {r["block"]: r for r in capture_plan(
        geo["valid_width"], geo["valid_height"])["records"]}
    records_in = capture.get("records")
    if not isinstance(records_in, list) or len(records_in) != 4:
        raise RouteError("capture records must list exactly 4 blocks")
    base = capture_path.parent.resolve()
    records, provenance_records = [], []
    seen = set()
    for record in records_in:
        if not isinstance(record, dict):
            raise RouteError("each capture record must be an object")
        block = record.get("block")
        if block not in TRANSITION_CHANNELS or block in seen:
            raise RouteError(
                f"capture records must be exactly 48/56/62/66, "
                f"got {block!r}")
        seen.add(block)
        dims = {}
        for key in ("in_h", "in_w", "out_h", "out_w"):
            value = record.get(key)
            if (isinstance(value, bool) or not isinstance(value, int)
                    or not 1 <= value <= 4096):
                raise RouteError(f"block {block}: {key} must be 1..4096")
            dims[key] = value
        # Dims/layout/dtype must equal the pinned-reference geometry
        # for the declared valid size; a capture at other dims is a
        # different (unprovenanced) run, not this one.
        want = plan[block]
        for key in ("in_h", "in_w", "out_h", "out_w"):
            if dims[key] != want[key]:
                raise RouteError(
                    f"block {block}: {key}={dims[key]} != geometry "
                    f"{want[key]} for valid "
                    f"{geo['valid_width']}x{geo['valid_height']}")
        if record.get("layout") != "NHWC" \
                or record.get("dtype") != "e4m3":
            raise RouteError(
                f"block {block}: layout/dtype must be NHWC/e4m3 "
                "(token-major E4M3 publication of the pinned graph)")
        c = TRANSITION_CHANNELS[block]
        counts = {
            "input": 2 * c * dims["in_h"] * dims["in_w"],
            "skip": c * dims["out_h"] * dims["out_w"],
            "expected": c * dims["out_h"] * dims["out_w"],
            "candidate": c * dims["out_h"] * dims["out_w"],
        }
        sides = {}
        for side, expected_count in counts.items():
            rel = record.get(f"{side}_file")
            if not isinstance(rel, str) or not rel:
                raise RouteError(
                    f"block {block}: {side}_file required (input and "
                    "skip captures make the candidate reproducible "
                    "and chain its provenance)")
            path = (base / rel).resolve()
            if base not in path.parents and path != base:
                raise RouteError(
                    f"block {block}: {side}_file escapes capture dir")
            if not path.is_file() or path.is_symlink():
                raise RouteError(f"block {block}: {side}_file missing")
            values = _read_capture_values(
                path, record.get("capture_format", "f32le"))
            if len(values) != expected_count:
                raise RouteError(
                    f"block {block}: {side} has {len(values)} values, "
                    f"expected {expected_count}")
            if not all(math.isfinite(v) for v in values):
                raise RouteError(f"block {block}: {side} not finite")
            if side != "candidate":
                _require_e4m3_grid(values, f"block {block} {side}")
            sides[side] = (path, values)
        exp_path, exp = sides["expected"]
        cand_path, cand = sides["candidate"]
        if sha256_file(exp_path) == sha256_file(cand_path):
            raise RouteError(
                f"block {block}: expected and candidate files are "
                "identical; a copy is not proof")
        errors = [abs(a - b) for a, b in zip(exp, cand)]
        if max(errors) == 0:
            raise RouteError(
                f"block {block}: candidate exactly equals expected "
                "everywhere; refusing trivially-identical proof")
        max_milli_err = max(
            abs(round(a * 1000) - round(b * 1000))
            for a, b in zip(exp, cand))
        if max_milli_err > tolerance or \
                round(max(errors) * 1000) > tolerance:
            raise RouteError(
                f"block {block}: max |expected-candidate| "
                f"{max(errors)} exceeds tolerance_milli={tolerance}; "
                "a failing candidate must not become a vector file "
                "(device gate would report boundary_vector_error)")
        n = len(exp)
        k = min(max_samples, n)
        indices = sorted({i * (n - 1) // (k - 1) for i in range(k)})
        if len(indices) < 16:
            raise RouteError(f"block {block}: fewer than 16 samples")
        records.append({
            "block": block, **dims,
            "layout": record.get("layout"), "dtype": record.get("dtype"),
            "samples": [[exp[i], cand[i]] for i in indices],
        })
        provenance_records.append({
            "block": block, "elements": n, "samples_taken": len(indices),
            "max_abs_err": max(errors),
            "input_file": str(sides["input"][0]),
            "input_sha256": sha256_file(sides["input"][0]),
            "skip_file": str(sides["skip"][0]),
            "skip_sha256": sha256_file(sides["skip"][0]),
            "expected_file": str(exp_path),
            "expected_sha256": sha256_file(exp_path),
            "candidate_file": str(cand_path),
            "candidate_sha256": sha256_file(cand_path),
        })
    dump = {
        "format": "pne-boundary-reference-dump-v1",
        "source_kind": capture["source_kind"],
        "source_description": capture.get("source_description"),
        "export_sha256": AUDITED_STAGE_SHA256,
        "tolerance_milli": capture.get("tolerance_milli"),
        "records": sorted(records, key=lambda r: r["block"]),
    }
    build_pnebv(dump)  # schema/provenance validation, mechanics only
    provenance = {
        "format": "pne-boundary-capture-provenance-v1",
        "capture_manifest": str(capture_path),
        "capture_manifest_sha256": sha256_file(capture_path),
        "manifest": str(manifest_path),
        "export_sha256": AUDITED_STAGE_SHA256,
        "source_description": capture.get("source_description"),
        "reference": capture["reference"],
        "input": capture["input"],
        "candidate": capture["candidate"],
        "geometry": geo,
        "records": provenance_records,
        "note": "hashes chain captures to the dump for the pinning "
                "review; this tool cannot verify the captures really "
                "came from the ceded model",
    }
    return dump, provenance


# -------------------------------------------------------------------- CLI
def _emit(payload: dict, stream=None) -> None:
    print(json.dumps(payload, indent=2), file=stream or sys.stdout)


def _redact(obj, home: str):
    if isinstance(obj, str):
        out = obj
        homes = {home, os.environ.get("USERPROFILE", ""),
                 os.environ.get("HOME", "")}
        variants = set()
        for h in homes:
            h = (h or "").rstrip("\\/")
            if len(h) >= 3:
                variants.update({h, h.replace("\\", "/"),
                                 h.replace("/", "\\")})
        for variant in sorted(variants, key=len, reverse=True):
            out = re.sub(re.escape(variant), "%USERPROFILE%", out,
                         flags=re.IGNORECASE)
        return out
    if isinstance(obj, list):
        return [_redact(v, home) for v in obj]
    if isinstance(obj, dict):
        return {k: _redact(v, home) for k, v in obj.items()}
    return obj


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="command", required=True)
    p = sub.add_parser("discover")
    p.add_argument("--root", type=Path, action="append", required=True)
    p.add_argument("--out", type=Path,
                   help="also write verdict JSON here (metadata only)")
    p.add_argument("--redact-home", action="store_true",
                   help="replace the home-dir prefix with %%USERPROFILE%%")
    p = sub.add_parser("semantics-probe")
    p.add_argument("manifest", type=Path)
    p = sub.add_parser("capture-plan")
    p.add_argument("--width", type=int, required=True,
                   help="valid (requested) frame width")
    p.add_argument("--height", type=int, required=True,
                   help="valid (requested) frame height")
    p = sub.add_parser("assemble-dump")
    p.add_argument("--capture", type=Path, required=True)
    p.add_argument("--manifest", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--max-samples", type=int, default=1024)
    args = ap.parse_args(argv)
    try:
        if args.command == "discover":
            result = discover(args.root)
            if args.redact_home:
                result = _redact(result, str(Path.home()))
            if args.out:
                if args.out.exists():
                    raise RouteError(
                        f"refusing to overwrite existing {args.out}")
                args.out.parent.mkdir(parents=True, exist_ok=True)
                args.out.write_text(json.dumps(result, indent=2) + "\n",
                                    encoding="utf-8")
            _emit(result)
            return 0
        if args.command == "semantics-probe":
            _emit(semantics_probe(args.manifest))
            return 0
        if args.command == "capture-plan":
            _emit(capture_plan(args.width, args.height))
            return 0
        if args.command == "assemble-dump":
            if args.out.exists():
                raise RouteError(
                    f"refusing to overwrite existing {args.out}")
            dump, provenance = assemble_dump(
                args.capture, args.manifest, args.max_samples)
            args.out.parent.mkdir(parents=True, exist_ok=True)
            args.out.write_text(json.dumps(dump, indent=2) + "\n",
                                encoding="utf-8")
            sidecar = args.out.with_suffix(
                args.out.suffix + ".provenance.json")
            sidecar.write_text(json.dumps(provenance, indent=2) + "\n",
                               encoding="utf-8")
            _emit({"status": "DUMP_ASSEMBLED_UNPINNED",
                   "out": str(args.out), "provenance": str(sidecar),
                   "next": "python3 tools/boundary_vectors.py generate "
                           "--manifest <manifest.json> "
                           "--reference-dump <out> --out <vectors.bin>"})
            return 0
    except (RouteError, BoundaryVectorError, OSError) as e:
        _emit({"status": "FAIL_CLOSED", "error": str(e)}, sys.stderr)
        return 2
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
