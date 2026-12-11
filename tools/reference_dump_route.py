#!/usr/bin/env python3
"""Executable route to a real pne-boundary-reference-dump-v1.

Honest scope (docs/NEURAL_EVIDENCE_GATES.md blockers 1-3,
docs/REFERENCE_DUMP_ROUTE.md):

* ``discover`` (read-only): scan owner-PC roots for the audited packed
  export (probe-manifest + inventory via tools/boundary_vectors.py),
  the ceded NGX DLLs (size/SHA-256 + PE export/import *names* parsed
  from bytes; the DLL is never loaded or executed), any reference
  implementation checkout (``nr_graph.cpp``), and NVIDIA GPU/NGX
  runtime evidence (``nvidia-smi`` query, System32 ``nvcuda.dll`` /
  ``nvngx*.dll`` names). Emits a verdict JSON naming every concrete
  blocker and the next executable step. Weights/DLL payloads are
  hashed, never printed, copied or uploaded.
* ``semantics-probe`` (read-only): inventory every metadata field a
  real manifest actually carries (tensor key sets, fields beyond the
  known container keys, transition-record metadata verbatim). If the
  manifest carries no dtype/shape/scale fields, the verdict says so;
  semantics are never inferred from record sizes.
* ``assemble-dump``: build pne-boundary-reference-dump-v1 ONLY from
  captured activation files produced by executing the real model /
  a proven reference (expected) and a candidate implementation
  (candidate), plus a manifest that passes the audited profile.
  Refuses synthetic sources, identical expected/candidate files and
  all-zero error (a copy is not proof). Without captures it cannot
  run, and nothing here fabricates samples from weights.

Why discovery alone cannot produce the dump: the ceded
``nvngx_dlssnr.dll`` is an NGX feature DLL. Even on a PC with an
NVIDIA GPU + driver + NGX runtime it exposes a black-box feature
(final frame out), not intermediate activations at blocks
48/56/62/66, and it does not run at all without NVIDIA hardware.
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


# ------------------------------------------------------------------- PE
def _cstr(data: bytes, off: int, limit: int = 512) -> str | None:
    if off < 0 or off >= len(data):
        return None
    end = data.find(b"\0", off, min(len(data), off + limit))
    if end < 0:
        return None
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
                 "error": None}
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
        imp_rva, _ = directory(1)
        if imp_rva:
            off = rva_to_off(imp_rva)
            for i in range(256):
                if off is None or off + i * 20 + 20 > len(data):
                    break
                desc = data[off + i * 20: off + i * 20 + 20]
                if desc == b"\0" * 20:
                    break
                name_rva = struct.unpack_from("<I", desc, 12)[0]
                name_off = rva_to_off(name_rva)
                name = _cstr(data, name_off) if name_off is not None else None
                if name:
                    out["imports"].append(name)
    except (struct.error, IndexError) as e:  # fail-soft inventory
        out["error"] = f"PE parse failed: {e}"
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
    has_semantics = bool(semantic_values)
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
        "semantic_field_values": {
            k: sorted(v)[:16] for k, v in sorted(semantic_values.items())},
        "transition_records": sorted(
            transition_records, key=lambda r: r.get("block", 0)),
        "intra_record_semantics_evidenced": has_semantics,
        "verdict": (
            "manifest carries semantic fields (see "
            "semantic_field_values); review them before claiming "
            "dtype/shape/scale" if has_semantics else
            "manifest carries NO dtype/shape/scale/layout fields "
            "beyond container keys; intra-record semantics are NOT "
            "evidenced by this manifest"),
        "scope": "metadata fields only; no tensor payload read",
    }


# ------------------------------------------------------------------ GPU
def gpu_probe(system32: Path | None = None, run=subprocess.run) -> dict:
    """Read-only NVIDIA evidence. Runs only nvidia-smi's query mode;
    never loads a ceded DLL."""
    result: dict = {"platform": platform.platform(),
                    "nvidia_smi": None, "gpus": [],
                    "system32_nvcuda": None, "system32_nvngx_dlls": []}
    smi = shutil.which("nvidia-smi")
    if smi:
        result["nvidia_smi"] = smi
        try:
            proc = run([smi, "--query-gpu=name,driver_version",
                        "--format=csv,noheader"],
                       capture_output=True, text=True, timeout=30)
            if proc.returncode == 0:
                result["gpus"] = [line.strip() for line in
                                  proc.stdout.splitlines() if line.strip()]
            else:
                result["nvidia_smi_error"] = (
                    f"exit {proc.returncode}: "
                    f"{(proc.stderr or proc.stdout).strip()[:256]}")
        except (OSError, subprocess.TimeoutExpired) as e:
            result["nvidia_smi_error"] = str(e)
    if system32 is None and os.name == "nt":
        system32 = Path(os.environ.get("SystemRoot", r"C:\Windows")) \
            / "System32"
    if system32 is not None and system32.is_dir():
        result["system32_nvcuda"] = (system32 / "nvcuda.dll").is_file()
        result["system32_nvngx_dlls"] = sorted(
            p.name for p in system32.glob("nvngx*.dll"))[:64]
    result["nvidia_gpu_evidenced"] = bool(result["gpus"])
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
    root_reports = []
    for root in roots:
        root_reports.append({"root": str(root), "exists": root.is_dir()})
        if not root.is_dir():
            continue
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = [d for d in dirnames
                           if d not in (".git", "__pycache__")
                           and not Path(dirpath, d).is_symlink()]
            for filename in filenames:
                scanned += 1
                if scanned > MAX_SCAN_FILES:
                    truncated = True
                    break
                path = Path(dirpath, filename)
                if path.is_symlink() or not path.is_file():
                    continue
                try:
                    size = path.stat().st_size
                except OSError:
                    continue
                kind = _interesting(path, size)
                if kind is None:
                    continue
                if kind == "manifest":
                    entry: dict = {"path": str(path)}
                    try:
                        entry["probe"] = probe_manifest(path)
                        entry["semantics"] = semantics_probe(path)
                    except (RouteError, BoundaryVectorError, OSError) as e:
                        entry["probe_error"] = str(e)
                    if entry.get("probe", {}).get("is_packed_v1"):
                        try:
                            inv = inventory_manifest(path)
                            entry["audited_export"] = inv["audited_export"]
                            entry["transition_blocks_present"] = inv[
                                "transition_blocks_present"]
                            entry["transition_records"] = [
                                {k: r[k] for k in
                                 ("name", "stage_offset", "byte_length",
                                  "reference_size_match", "slice_sha256")}
                                for r in inv["transition_records"]]
                        except Exception as e:  # inventory is evidence,
                            # a failure is a finding, not a crash
                            entry["inventory_error"] = str(e)
                    manifests.append(entry)
                elif kind in ("ngx_dll", "dll"):
                    entry = classify_file(path)
                    entry["kind"] = kind
                    if kind == "ngx_dll":
                        # Names only; DLL is parsed, never loaded.
                        entry["pe"] = parse_pe_names(path.read_bytes())
                    dlls.append(entry)
                elif kind == "weights_or_stage":
                    weights.append(classify_file(path))
                elif kind == "reference_impl":
                    reference_impl.append(
                        {"path": str(path), "bytes": size,
                         "sha256": sha256_file(path)})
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

    blockers: list[str] = []
    next_steps: list[str] = []
    if not manifests:
        blockers.append("no manifest.json found under scanned roots")
        next_steps.append(
            "point --root at Desktop\\NR\\models (and the folder "
            "holding the packed export) and rerun discover")
    elif not audited:
        blockers.append(
            "audited packed export not located/verified: no manifest "
            "passed the audited profile (71 blocks / 153 tensors / "
            f"stage {AUDITED_STAGE_BYTES} bytes / SHA-256 "
            f"{AUDITED_STAGE_SHA256})")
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
            "manifest carries dtype/shape/scale/layout fields")
    if not dlssnr:
        blockers.append("nvngx_dlssnr.dll not found under scanned roots")
        next_steps.append(
            "rerun with --root Desktop\\NR\\models\\original (where "
            "the ceded DLLs live) if that folder was not scanned")
    if not gpu.get("nvidia_gpu_evidenced"):
        blockers.append(
            "no NVIDIA GPU evidenced on this PC (nvidia-smi absent/"
            "failed or no GPU listed): the NGX DLL cannot execute "
            "here at all")
    blockers.append(
        "NGX boundary capture unavailable: nvngx_dlssnr.dll is a "
        "black-box NGX feature (final frame only); "
        + (f"exports hinting at boundary access: {boundary_exports} "
           "(review required)" if boundary_exports else
           "no export name evidences intermediate-activation access")
        + ", so executing it cannot yield block 48/56/62/66 samples")
    if not reference_impl:
        blockers.append(
            "no instrumented reference implementation found "
            "(nr_graph.cpp absent under scanned roots): the only "
            "route to boundary samples -- executing a reference "
            "graph proven against the ceded model with per-block "
            "capture -- is not present on this PC yet")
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
        "files_scanned": scanned,
        "scan_truncated_at_cap": truncated,
        "manifests": manifests,
        "dlls": dlls,
        "weights_or_stage_files": weights,
        "reference_impl_candidates": reference_impl,
        "gpu": gpu,
        "audited_export_located": bool(audited),
        "nvngx_dlssnr_located": bool(dlssnr),
        "boundary_export_hints": boundary_exports,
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
        expected_count = (TRANSITION_CHANNELS[block]
                          * dims["out_h"] * dims["out_w"])
        sides = {}
        for side in ("expected", "candidate"):
            rel = record.get(f"{side}_file")
            if not isinstance(rel, str) or not rel:
                raise RouteError(f"block {block}: {side}_file required")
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
                    f"expected out_c*out_h*out_w={expected_count}")
            if not all(math.isfinite(v) for v in values):
                raise RouteError(f"block {block}: {side} not finite")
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
        return obj.replace(home, "%USERPROFILE%") if home else obj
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
