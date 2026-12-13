#!/usr/bin/env python3
"""Stage the audited packed export onto the PS4 (v15 export path).

The device verifier (platform/ps4/goldhen/plugin/audited_export_verify.h)
only ever reads ``/data/GoldHEN/ps4_neural_engine_packed_stage.bin`` and
only trusts the audited pin: exactly 147,683,778 bytes, SHA-256
``37a293b5...161116`` (docs/DLSSNR_310_8_3_LAYOUT_AUDIT.md). That file
does not exist on the console, and nothing in this repo could put it
there: this tool is the missing half of the path.

What it does, in order, all fail-closed:

* ``locate`` / ``verify`` (read-only, runs anywhere): resolve the
  stage file from a packed-v1 manifest (``<manifest-dir>/model/<file>``,
  the same layout ``tools/boundary_vectors.py`` inventories), take a
  direct ``--stage`` path, or -- with neither -- auto-locate it by
  scanning bounded search roots (default: ``Desktop/NR/models``,
  ``Desktop/NR/original``, ``Desktop/NR/originals`` and ``Desktop/NR``
  under the home directory) for a packed-v1 manifest or a file whose
  exact size + streaming SHA-256 match the pin. Zero or multiple
  distinct verified stages fail closed; a truncated scan is reported
  as inconclusive, never as absence. Manifest stage paths are
  validated like ``tools/validate_model_manifest.py``: no absolute
  paths, no ``..``/drive/backslash escapes, no symlink components,
  and the resolved stage must stay inside ``<manifest-dir>/model``.
* ``stage`` (needs the PS4 on the LAN): verify locally first, then
  FTP-upload to a temp name in ``/data/GoldHEN``, read the temp file
  back over FTP and re-hash it streaming, and only then rename it onto
  the device path. Existence of a previous device file, and absence
  of the temp/backup names, must be proven by the directory listing:
  if the listing itself fails the run aborts before any upload,
  because a refused SIZE/listing probe must never let an existing
  file be overwritten without a backup (the same 550 class as
  collector failure #139). A pre-existing wrong file is renamed to a
  ``.pre-stage-<run-id>.bak`` backup first. ANY failure after that --
  rename, readback mismatch, or a raw FTP exception -- deletes the
  temp file, removes an unbacked bad final file, and restores the
  backup, with the restore outcome named in the error. If a device
  file already exists with the correct hash the run is an idempotent
  no-op (no upload).

What it never does: copy weights into this (public) repo, upload the
stage (or any payload) to GitHub/artifacts, load or execute a DLL, or
print payload bytes. Verdict JSONs carry only paths, sizes and hashes,
with the home directory always redacted to ``%USERPROFILE%`` (both
slash spellings, case-insensitive), and a verdict is written for every
failure, including non-StageError exceptions. The live transfer runs
on the self-hosted Windows runner (ps4-lan) via
``.github/workflows/nr-stage-audited-export.yml``; ``--dry-run`` is
the default and only locates + verifies locally.

FTP uses the same anonymous passive-FTP convention as the observe-only
PRX deploy workflow (``nr-prx-deploy-observeonly.yml``).
"""

from __future__ import annotations

import argparse
import ftplib
import hashlib
import ipaddress
import json
import os
import re
import sys
from pathlib import Path, PurePosixPath

try:  # package import (tests) and direct script execution both work
    from tools.boundary_vectors import (
        AUDITED_STAGE_BYTES,
        AUDITED_STAGE_SHA256,
        BoundaryVectorError,
        probe_manifest,
        sha256_file,
    )
except ImportError:  # pragma: no cover - exercised by CLI use
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from boundary_vectors import (  # type: ignore
        AUDITED_STAGE_BYTES,
        AUDITED_STAGE_SHA256,
        BoundaryVectorError,
        probe_manifest,
        sha256_file,
    )

DEVICE_DIR = "/data/GoldHEN"
DEVICE_NAME = "ps4_neural_engine_packed_stage.bin"
# DLSZIKA ceded pair (PR #145 real schema): models/test/manifest.json
# + weights.bin. The packed-v1 stage above does not exist on the
# runner PC (staging run 49036278090: wrong roots, 0 candidates);
# the ceded pair is the real export Deniz provided. Weights pin is
# the evidenced profile (ceded_neural.h); the manifest is validated
# against the real schema and its declared weights_sha256 must match
# the pin. Device names are new: the packed-stage verifier keeps its
# own path/gate untouched and never reads these files as packed-v1.
CEDED_WEIGHTS_BYTES = 147695410
CEDED_WEIGHTS_SHA256 = (
    "836f445d06ecd2e59bb9f17b84b91c143396fd76ccda1c9dc7fe81d5edd548f4")
CEDED_MANIFEST_DEVICE_NAME = "ps4_neural_engine_dlszika_manifest.json"
CEDED_WEIGHTS_DEVICE_NAME = "ps4_neural_engine_dlszika_weights.bin"
CEDED_BLOCK_COUNT = 106
CEDED_TENSOR_COUNT = 157
CEDED_BLOCK_KEYS = {
    "attrs", "block_id", "inputs", "name", "op_type", "outputs",
}
CEDED_MANIFEST_KEYS = {
    "blocks", "max_dispatch_threads", "max_intermediate_size",
    "model_name", "source_commit", "tensors", "topo_order",
    "total_weights_size", "version_major", "version_minor",
    "version_patch", "weights_sha256",
}
CEDED_TENSOR_KEYS = {
    "block_id", "dtype", "is_input", "is_intermediate", "is_output",
    "is_weight", "layout", "name", "offset", "shape", "size",
}
DEVICE_PATH = f"{DEVICE_DIR}/{DEVICE_NAME}"
CHUNK_BYTES = 1024 * 1024
MAX_SCAN_FILES = 20000
RUN_ID_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$")
DEFAULT_SEARCH_ROOTS = (
    ("Desktop", "NR", "models"),
    ("Desktop", "NR", "original"),
    ("Desktop", "NR", "originals"),
    ("Desktop", "NR"),
)


class StageError(Exception):
    """Fail-closed staging failure; message names the blocker."""


# ------------------------------------------------------------------ redact
def _home_variants() -> list[str]:
    homes = {str(Path.home())}
    for var in ("USERPROFILE", "HOME"):
        value = os.environ.get(var)
        if value:
            homes.add(value)
    variants = set()
    for home in homes:
        home = home.rstrip("\\/")
        if len(home) < 3:
            continue
        variants.add(home)
        variants.add(home.replace("\\", "/"))
        variants.add(home.replace("/", "\\"))
    return sorted(variants, key=len, reverse=True)


def redact_home(obj):
    """Replace the home-dir prefix with %USERPROFILE% everywhere.

    Both slash spellings and any case: a Windows verdict must never
    leak ``C:\\Users\\<name>`` (or its forward-slash twin) into the
    uploaded artifact, whatever path spelling produced it.
    """
    if isinstance(obj, str):
        out = obj
        for home in _home_variants():
            out = re.sub(re.escape(home), "%USERPROFILE%", out,
                         flags=re.IGNORECASE)
        return out
    if isinstance(obj, list):
        return [redact_home(v) for v in obj]
    if isinstance(obj, dict):
        return {k: redact_home(v) for k, v in obj.items()}
    return obj


# ------------------------------------------------------------------ verify
def verify_stage_file(path: Path, expected_bytes: int = AUDITED_STAGE_BYTES,
                      expected_sha256: str = AUDITED_STAGE_SHA256) -> dict:
    """Exact size + streaming SHA-256 against the pin. No payload read
    beyond hashing; the file is never loaded whole into RAM."""
    if path.is_symlink():
        raise StageError(f"stage_is_symlink path={path}")
    if not path.is_file():
        raise StageError(f"stage_not_found path={path}")
    size = path.stat().st_size
    if size != expected_bytes:
        raise StageError(
            f"stage_size_mismatch path={path} bytes={size} "
            f"expected={expected_bytes}")
    digest = sha256_file(path)
    if digest != expected_sha256:
        raise StageError(
            f"stage_sha256_mismatch path={path} bytes={size} "
            f"sha256={digest} expected={expected_sha256}")
    return {"path": str(path), "bytes": size, "sha256": digest,
            "kind": "audited_packed_stage"}


def resolve_stage_path(manifest_path: Path) -> Path:
    """Stage file for a packed-v1 manifest: <dir>/model/<file>.

    Same path protections as tools/validate_model_manifest.py: the
    manifest's stage ``file`` must be a plain relative POSIX path
    (no absolute/drive/backslash/``..`` escapes), no component of
    ``model/<file>`` may be a symlink, and the resolved stage must
    stay inside the resolved ``model`` directory. A hostile or
    corrupted manifest must never point the staging tool at an
    arbitrary file on the runner PC.
    """
    if manifest_path.is_symlink():
        raise StageError(f"manifest_is_symlink path={manifest_path}")
    try:
        probe = probe_manifest(manifest_path)
    except BoundaryVectorError as e:
        raise StageError(f"manifest_unreadable: {e}") from e
    if not probe.get("is_packed_v1"):
        raise StageError(
            f"manifest_not_packed_v1 path={manifest_path} "
            f"format={probe.get('format')}")
    stages = probe.get("stages") or []
    if len(stages) != 1 or not stages[0].get("file"):
        raise StageError(
            f"manifest_stage_ambiguous path={manifest_path} "
            f"stages={len(stages)}")
    rel = stages[0]["file"]
    if not isinstance(rel, str) or not rel:
        raise StageError(f"manifest_stage_unsafe_path file={rel!r}")
    pure = PurePosixPath(rel)
    if (pure.is_absolute() or "\\" in rel or ":" in rel
            or rel != pure.as_posix()
            or any(part in ("", ".", "..") for part in pure.parts)):
        raise StageError(f"manifest_stage_unsafe_path file={rel!r}")
    manifest_dir = manifest_path.resolve().parent
    model_dir = manifest_dir / "model"
    if model_dir.is_symlink():
        raise StageError(f"manifest_model_is_symlink path={model_dir}")
    stage = model_dir.joinpath(*pure.parts)
    cursor = model_dir
    for part in pure.parts:
        cursor = cursor / part
        if cursor.is_symlink():
            raise StageError(
                f"manifest_stage_symlink_component path={cursor}")
    model_base = model_dir.resolve()
    resolved = stage.resolve(strict=False)
    if resolved != model_base and model_base not in resolved.parents:
        raise StageError(
            f"manifest_stage_escapes_model_dir stage={stage}")
    if not stage.is_file():
        raise StageError(
            f"manifest_stage_missing manifest={manifest_path} "
            f"stage={stage}")
    return stage


def default_search_roots(home: Path | None = None) -> list[Path]:
    home = home or Path.home()
    return [home.joinpath(*parts) for parts in DEFAULT_SEARCH_ROOTS]


def auto_locate_stage(search_roots: list[Path] | None = None,
                      expected_bytes: int = AUDITED_STAGE_BYTES,
                      expected_sha256: str = AUDITED_STAGE_SHA256) -> dict:
    """Find the audited stage under bounded roots, fail-closed.

    Candidates are packed-v1 manifests (stage resolved + verified)
    and regular files whose size equals the pin (then hashed).
    Exactly one distinct verified stage must exist; zero (with the
    scan completeness named) or several distinct stages abort.
    Symlinked dirs/files are never followed, overlapping roots are
    scanned once, and the file cap makes absence inconclusive --
    it is reported as such, never as "not there".
    """
    roots = search_roots if search_roots is not None \
        else default_search_roots()
    found: dict[str, dict] = {}
    scanned = 0
    truncated = False
    manifests_seen = 0
    size_candidates = 0
    skipped_symlinks = 0
    scan_errors: list[str] = []
    roots_missing: list[str] = []
    visited_dirs: set[str] = set()

    def consider(verdict: dict, via: str, manifest: Path | None = None):
        key = str(Path(verdict["path"]).resolve())
        entry = found.setdefault(key, dict(verdict))
        entry.setdefault("discovered_via", []).append(via)
        if manifest is not None:
            entry.setdefault("manifest", str(manifest))

    for root in roots:
        if not root.is_dir() or root.is_symlink():
            roots_missing.append(str(root))
            continue
        for dirpath, dirnames, filenames in os.walk(
                root, onerror=lambda e: scan_errors.append(str(e))):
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
                lower = filename.lower()
                if lower == "manifest.json" or \
                        lower.endswith("-manifest.json"):
                    manifests_seen += 1
                    try:
                        stage = resolve_stage_path(path)
                        consider(verify_stage_file(
                            stage, expected_bytes, expected_sha256),
                            "manifest", path)
                    except (StageError, OSError):
                        continue
                    continue
                try:
                    size = path.stat().st_size
                except OSError as e:
                    scan_errors.append(f"{path}: {e}")
                    continue
                if size != expected_bytes:
                    continue
                size_candidates += 1
                try:
                    consider(verify_stage_file(
                        path, expected_bytes, expected_sha256),
                        "size_and_sha256")
                except (StageError, OSError):
                    continue
            if truncated:
                break
        if truncated:
            break

    scan = {"search_roots": [str(r) for r in roots],
            "roots_missing": roots_missing,
            "files_scanned": scanned,
            "scan_truncated_at_cap": truncated,
            "manifests_seen": manifests_seen,
            "size_candidates_hashed": size_candidates,
            "skipped_symlinks": skipped_symlinks,
            "scan_errors": scan_errors[:16]}
    if len(found) > 1:
        raise StageError(
            "stage_auto_locate_ambiguous: multiple distinct verified "
            f"stages {sorted(found)}; pass --manifest or --stage")
    if not found:
        incomplete = (truncated or bool(scan_errors)
                      or skipped_symlinks or bool(roots_missing))
        raise StageError(
            "stage_auto_locate_failed: no verified audited stage "
            f"under search roots scan={json.dumps(scan, sort_keys=True)}"
            + ("; scan incomplete, absence is NOT proven"
               if incomplete else ""))
    verdict = next(iter(found.values()))
    verdict["auto_locate"] = scan
    return verdict


def locate_and_verify(manifest_path: Path | None = None,
                      stage_path: Path | None = None,
                      expected_bytes: int = AUDITED_STAGE_BYTES,
                      expected_sha256: str = AUDITED_STAGE_SHA256,
                      search_roots: list[Path] | None = None) -> dict:
    """At most one explicit source; neither means auto-locate."""
    if manifest_path is not None and stage_path is not None:
        raise StageError(
            "locate requires at most one of --manifest/--stage "
            "(neither auto-locates under the search roots)")
    if manifest_path is not None:
        stage = resolve_stage_path(manifest_path)
        verdict = verify_stage_file(stage, expected_bytes, expected_sha256)
        verdict["manifest"] = str(manifest_path)
        return verdict
    if stage_path is not None:
        return verify_stage_file(stage_path, expected_bytes,
                                 expected_sha256)
    return auto_locate_stage(search_roots, expected_bytes,
                             expected_sha256)


# ------------------------------------------------------- DLSZIKA ceded pair
def _is_uint(v) -> bool:
    return isinstance(v, int) and not isinstance(v, bool) and v >= 0


def _is_name_list(v) -> bool:
    return isinstance(v, list) and all(
        isinstance(x, str) or _is_uint(x) for x in v)


def decode_weights_sha256(value) -> str | None:
    """Real ceded schema: weights_sha256 is a list of 4 uint64.

    Staging run 49037045959 declared
    [9470863707722273509, 11221265459380296724,
     3717437229125737629, 14411098613450361076], which is the
    evidenced pin 836f445d...edd548f4 read as four big-endian
    uint64 words (each word formatted as 16 hex digits, in
    order). Anything else -- hex string, wrong length, bool,
    negative, >= 2**64, float -- is refused (None), fail-closed.
    """
    if not isinstance(value, list) or len(value) != 4:
        return None
    if any(not _is_uint(v) or v >= 1 << 64 for v in value):
        return None
    return "".join(f"{v:016x}" for v in value)


def validate_ceded_pair(manifest_path: Path, weights_path: Path,
                        expected_bytes: int = CEDED_WEIGHTS_BYTES,
                        expected_sha256: str = CEDED_WEIGHTS_SHA256,
                        block_count: int = CEDED_BLOCK_COUNT,
                        tensor_count: int = CEDED_TENSOR_COUNT) -> dict:
    """Validate the ceded DLSZIKA pair fail-closed (real schema).

    Manifest: exact top-level keys, block_count blocks in the real
    schema (attrs/block_id/inputs/name/op_type/outputs) with unique
    ids, topo_order an exact permutation, tensor_count tensors with
    exact keys, float16/nchw, signed tensor block_id (-1 inputs,
    71 output, else weight owner), consistent flags, weight slices
    non-overlapping with size == shape*2 and payload sum ==
    total_weights_size, and the declared weights_sha256 equal to
    the evidenced pin. Slice extent may exceed the weights file
    (real manifest: file+24, layout unproven, dispatch gated);
    the file itself is pinned by exact size + SHA-256. Weights:
    exact size + streaming SHA-256 against the pin. No payload is
    returned, only paths/sizes/hashes.
    """
    for p, label in ((manifest_path, "manifest"),
                     (weights_path, "weights")):
        if p.is_symlink():
            raise StageError(f"ceded_{label}_is_symlink path={p}")
        if not p.is_file():
            raise StageError(f"ceded_{label}_not_found path={p}")
    weights = verify_stage_file(weights_path, expected_bytes,
                                expected_sha256)
    try:
        manifest = json.loads(
            manifest_path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as e:
        raise StageError(f"ceded_manifest_unreadable: {e}") from e
    if not isinstance(manifest, dict) \
            or set(manifest) != CEDED_MANIFEST_KEYS:
        raise StageError(
            "ceded_manifest_schema_mismatch keys="
            f"{sorted(manifest) if isinstance(manifest, dict) else type(manifest).__name__}")
    declared_sha256 = decode_weights_sha256(manifest["weights_sha256"])
    if declared_sha256 != expected_sha256:
        raise StageError(
            "ceded_manifest_weights_sha256_mismatch declared="
            f"{manifest['weights_sha256']!r} "
            f"decoded={declared_sha256!r} expected={expected_sha256}")
    total = manifest["total_weights_size"]
    if not _is_uint(total) or total > expected_bytes:
        raise StageError(
            f"ceded_total_weights_size_invalid value={total!r} "
            f"weights_bytes={expected_bytes}")
    blocks, topo, tensors = (manifest["blocks"], manifest["topo_order"],
                             manifest["tensors"])
    if not isinstance(blocks, list) or len(blocks) != block_count:
        raise StageError(
            f"ceded_block_count_mismatch expected={block_count}")
    block_ids = []
    for b in blocks:
        if not isinstance(b, dict) or set(b) != CEDED_BLOCK_KEYS \
                or not _is_uint(b["block_id"]) \
                or not isinstance(b["name"], str) or not b["name"] \
                or not isinstance(b["op_type"], str) \
                or not b["op_type"] \
                or not isinstance(b["attrs"], (list, dict)) \
                or not _is_name_list(b["inputs"]) \
                or not _is_name_list(b["outputs"]):
            raise StageError(
                "ceded_block_invalid real schema "
                "attrs/block_id/inputs/name/op_type/outputs")
        block_ids.append(b["block_id"])
    if len(set(block_ids)) != len(block_ids):
        raise StageError("ceded_block_ids_duplicated")
    if not isinstance(topo, list) or sorted(
            [t for t in topo if _is_uint(t)]) != sorted(block_ids) \
            or len(topo) != len(block_ids):
        raise StageError("ceded_topo_order_not_permutation")
    if not isinstance(tensors, list) or len(tensors) != tensor_count:
        raise StageError(
            f"ceded_tensor_count_mismatch expected={tensor_count}")
    slices = []
    weight_payload = 0
    weight_extent = 0
    tensor_names = set()
    for t in tensors:
        if not isinstance(t, dict) or set(t) != CEDED_TENSOR_KEYS:
            raise StageError("ceded_tensor_schema_mismatch")
        if not isinstance(t["name"], str) or not t["name"] \
                or t["name"] in tensor_names:
            raise StageError("ceded_tensor_name_invalid_or_duplicated")
        tensor_names.add(t["name"])
        if t["dtype"] != "float16" or t["layout"] != "nchw":
            raise StageError(
                f"ceded_tensor_dtype_layout_unproven name={t['name']!r}")
        # Signed owner id: -1 inputs, 71 output, else weight owner
        # block number; it is not a graph block_id reference.
        if not isinstance(t["block_id"], int) \
                or isinstance(t["block_id"], bool) \
                or t["block_id"] < -1 or t["block_id"] > 100000:
            raise StageError(
                f"ceded_tensor_block_id_invalid name={t['name']!r}")
        flags = [t[k] for k in ("is_input", "is_intermediate",
                                "is_output", "is_weight")]
        if not all(isinstance(f, bool) for f in flags) \
                or not any(flags) \
                or (t["is_weight"] and any(flags[:3])):
            raise StageError(
                f"ceded_tensor_flags_inconsistent name={t['name']!r}")
        if not _is_uint(t["offset"]) or not _is_uint(t["size"]) \
                or not isinstance(t["shape"], list) \
                or not 1 <= len(t["shape"]) <= 8 \
                or not all(_is_uint(d) and d > 0 for d in t["shape"]):
            raise StageError(
                f"ceded_tensor_slice_invalid name={t['name']!r}")
        if t["is_weight"]:
            prod = 1
            for d in t["shape"]:
                prod *= d
            if t["size"] != prod * 2:
                raise StageError(
                    f"ceded_weight_size_not_shape_x2 name={t['name']!r}")
            weight_payload += t["size"]
            weight_extent = max(weight_extent,
                                t["offset"] + t["size"])
            if t["size"]:
                slices.append((t["offset"], t["offset"] + t["size"],
                               t["name"]))
    if weight_payload != total:
        raise StageError(
            "ceded_weight_payload_sum_mismatch "
            f"payload={weight_payload} total_weights_size={total}")
    slices.sort()
    for (_, prev_end, prev), (start, _, name) in zip(slices, slices[1:]):
        if start < prev_end:
            raise StageError(
                f"ceded_weight_slices_overlap {prev!r} {name!r}")
    manifest_bytes = manifest_path.stat().st_size
    return {
        "kind": "dlszika_ceded_pair",
        "manifest": {"path": str(manifest_path),
                     "bytes": manifest_bytes,
                     "sha256": sha256_file(manifest_path),
                     "device_name": CEDED_MANIFEST_DEVICE_NAME},
        "weights": {**weights, "device_name": CEDED_WEIGHTS_DEVICE_NAME},
        "blocks": block_count, "tensors": tensor_count,
        "total_weights_size": total,
        "weight_stream_extent": weight_extent,
        "weight_slices_fit_file": weight_extent <= expected_bytes,
    }


def locate_ceded_pair(search_roots: list[Path] | None = None,
                      **validate_kwargs) -> dict | None:
    """Find models/test/manifest.json + weights.bin under the roots.

    Missing roots (the old original/originals) are reported, never
    fatal by themselves. Returns None only when no candidate pair
    exists at all; a candidate that fails validation, or several
    distinct valid pairs, fail closed.
    """
    roots = search_roots if search_roots is not None \
        else default_search_roots()
    candidates: dict[str, tuple[Path, Path]] = {}
    roots_missing = []
    for root in roots:
        if not root.is_dir() or root.is_symlink():
            roots_missing.append(str(root))
            continue
        for rel in (("test",), (), ("models", "test"), ("models",)):
            d = root.joinpath(*rel)
            manifest, weights = d / "manifest.json", d / "weights.bin"
            if manifest.is_file() and weights.is_file() \
                    and not manifest.is_symlink() \
                    and not weights.is_symlink():
                candidates[str(d.resolve())] = (manifest, weights)
    if not candidates:
        return None
    valid = []
    for manifest, weights in candidates.values():
        valid.append(validate_ceded_pair(manifest, weights,
                                         **validate_kwargs))
    distinct = {v["weights"]["sha256"] + v["manifest"]["sha256"]
                for v in valid}
    if len(distinct) > 1:
        raise StageError(
            "ceded_pair_ambiguous: multiple distinct valid pairs "
            f"{sorted(candidates)}")
    verdict = valid[0]
    verdict["search"] = {"roots": [str(r) for r in roots],
                         "roots_missing": roots_missing,
                         "candidates": sorted(candidates)}
    return verdict


# --------------------------------------------------------------------- FTP
def _hash_ftp_download(ftp, remote_name: str) -> tuple[int, str]:
    """Stream a remote file through RETR and hash it; never hold it."""
    h = hashlib.sha256()
    total = 0

    def sink(data: bytes) -> None:
        nonlocal total
        h.update(data)
        total += len(data)

    ftp.retrbinary(f"RETR {remote_name}", sink)
    return total, h.hexdigest()


def _remote_size(ftp, remote_name: str) -> int | None:
    try:
        return int(ftp.size(remote_name))
    except Exception:
        return None


def _remote_listing(ftp) -> set[str] | None:
    """Basenames in the remote directory, or None if listing failed.

    SIZE alone cannot prove absence: the GoldHEN FTP server refuses
    SIZE on some paths (the same 550 class as collector failure
    #139). The listing is the witness for existence of the previous
    device file and for absence of the temp/backup names; when the
    listing itself fails, existence is unknown and staging must
    abort before uploading -- never guess "absent" and overwrite
    without a backup.
    """
    try:
        names = ftp.nlst()
    except Exception:
        return None
    return {Path(n).name for n in names}


def _restore_backup(ftp, backup_name: str, final_name: str,
                    expected_old_bytes: int | None) -> str:
    """Rename a backup back onto the device path and prove it.

    Returns "restored" (rename ok, size proven against the known
    pre-backup size), "restored_unverified" (rename ok but the old
    size was never known, so the size could not be proven),
    "restore_failed" (the rename itself failed) or
    "restore_unverified" (rename ok but the restored size differs).
    Never raises: the caller still has to report the original
    failure, with the restore outcome attached.
    """
    try:
        try:
            ftp.delete(final_name)
        except Exception:
            pass
        ftp.rename(backup_name, final_name)
    except Exception:
        return "restore_failed"
    if expected_old_bytes is None:
        return "restored_unverified"
    restored_size = _remote_size(ftp, final_name)
    if restored_size == expected_old_bytes:
        return "restored"
    if restored_size is None:
        return "restored_unverified"
    return "restore_unverified"


def stage_to_console(ftp, local_path: Path, *, run_id: str,
                     expected_bytes: int = AUDITED_STAGE_BYTES,
                     expected_sha256: str = AUDITED_STAGE_SHA256,
                     remote_dir: str = DEVICE_DIR,
                     final_name: str = DEVICE_NAME) -> dict:
    """Upload a locally verified stage to the PS4 over an open FTP
    connection. Temp upload -> size + streaming readback hash ->
    rename onto the device path only on match; a pre-existing wrong
    device file is backed up first and restored on ANY failure
    (mismatch or raw FTP exception). ``ftp`` needs
    storbinary/retrbinary/rename/size/delete/cwd/nlst.
    Returns a metadata-only verdict (no payload)."""
    if not RUN_ID_RE.fullmatch(run_id or ""):
        raise StageError(f"stage_unsafe_run_id run_id={run_id!r}")
    if (not final_name or "/" in final_name or "\\" in final_name
            or final_name in (".", "..")
            or any(ch in final_name for ch in "\r\n")):
        raise StageError(f"stage_unsafe_final_name name={final_name!r}")
    if (not remote_dir.startswith("/") or ".." in remote_dir.split("/")
            or any(ch in remote_dir for ch in "\r\n")):
        raise StageError(f"stage_unsafe_remote_dir dir={remote_dir!r}")
    verified = verify_stage_file(local_path, expected_bytes, expected_sha256)
    try:
        ftp.cwd(remote_dir)
    except Exception as e:
        raise StageError(f"stage_ftp_cwd_failed dir={remote_dir}: {e}") \
            from e
    temp_name = f"{final_name}.tmp-{run_id}"
    backup_name = f"{final_name}.pre-stage-{run_id}.bak"

    existing = _remote_size(ftp, final_name)
    listing = _remote_listing(ftp)
    if listing is None:
        raise StageError(
            "stage_remote_existence_unknown: directory listing failed, "
            "so a previous device file / temp / backup cannot be "
            "proven absent; refusing to upload or overwrite without "
            "a proven backup")
    collisions = [n for n in (temp_name, backup_name) if n in listing]
    if collisions:
        raise StageError(
            f"stage_remote_name_collision names={collisions}: stale "
            "temp/backup from an earlier run with this run-id; "
            "refusing to overwrite or delete them")
    should_back_up = final_name in listing or existing is not None

    # Idempotent no-op: the correct stage is already on the console.
    if existing == expected_bytes:
        try:
            got_bytes, got_sha = _hash_ftp_download(ftp, final_name)
        except Exception as e:
            raise StageError(
                f"stage_existing_readback_failed remote={final_name}: "
                f"{e}") from e
        if got_bytes == expected_bytes and got_sha == expected_sha256:
            verdict = dict(verified)
            verdict.update({"status": "already_present",
                            "remote_path": f"{remote_dir}/{final_name}",
                            "remote_bytes": got_bytes,
                            "remote_sha256": got_sha})
            return verdict

    backed_up = False
    temp_created = False
    final_installed = False
    try:
        temp_created = True  # a failed STOR may leave a partial temp
        with local_path.open("rb") as f:
            ftp.storbinary(f"STOR {temp_name}", f)
        temp_size = _remote_size(ftp, temp_name)
        # A refused SIZE probe is not a size mismatch: the streaming
        # readback hash below is the authoritative check for the temp
        # file. Only a SIZE that answers and disagrees fails here.
        if temp_size is not None and temp_size != expected_bytes:
            raise StageError(
                f"stage_temp_size_mismatch remote={temp_name} "
                f"bytes={temp_size} expected={expected_bytes}")
        temp_bytes, temp_sha = _hash_ftp_download(ftp, temp_name)
        if temp_bytes != expected_bytes or temp_sha != expected_sha256:
            raise StageError(
                f"stage_temp_readback_mismatch remote={temp_name} "
                f"bytes={temp_bytes} sha256={temp_sha}")
        if should_back_up:
            ftp.rename(final_name, backup_name)
            backed_up = True
            backup_size = _remote_size(ftp, backup_name)
            if (existing is not None and backup_size is not None
                    and backup_size != existing):
                raise StageError(
                    f"stage_backup_size_mismatch remote={backup_name} "
                    f"bytes={backup_size} expected={existing}")
        try:
            ftp.rename(temp_name, final_name)
        except Exception as e:
            raise StageError(f"stage_rename_failed: {e}") from e
        final_installed = True
        temp_created = False
        final_bytes, final_sha = _hash_ftp_download(ftp, final_name)
        if final_bytes != expected_bytes or final_sha != expected_sha256:
            raise StageError(
                f"stage_final_readback_mismatch remote={final_name} "
                f"bytes={final_bytes} sha256={final_sha}")
    except BaseException as e:
        # Roll back on every failure class, not just StageError: a
        # raw FTP exception after the backup/final rename must not
        # strand the console without its previous device file.
        if backed_up:
            restore = _restore_backup(
                ftp, backup_name, final_name, existing)
        elif final_installed:
            try:
                ftp.delete(final_name)
                restore = "removed_unbacked_final"
            except Exception:
                restore = "remove_unbacked_final_failed"
        else:
            restore = "restore_not_needed"
        if temp_created:
            try:
                ftp.delete(temp_name)
            except Exception:
                pass
        if isinstance(e, StageError):
            if "backup_restore=" in str(e):
                raise
            raise StageError(
                f"{e} backup_restore={restore}") from e
        if isinstance(e, Exception):
            raise StageError(
                f"stage_ftp_failed: {type(e).__name__}: {e} "
                f"backup_restore={restore}") from e
        raise
    verdict = dict(verified)
    verdict.update({"status": "staged",
                    "remote_path": f"{remote_dir}/{final_name}",
                    "remote_bytes": final_bytes,
                    "remote_sha256": final_sha,
                    "backup": backup_name if backed_up else None})
    return verdict


def stage_pair_to_console(ftp, pair: dict, *, run_id: str,
                          remote_dir: str = DEVICE_DIR) -> dict:
    """Stage the DLSZIKA pair as one unit over an open FTP session.

    Both temps upload and readback-verify before any final is
    touched; existing finals are backed up, weights rename first
    and manifest last (a manifest on the console always has its
    weights beside it), finals readback-verify, and ANY failure
    restores both backups / removes unbacked finals and deletes
    temps. Idempotent when both finals already match.
    """
    if not RUN_ID_RE.fullmatch(run_id or ""):
        raise StageError(f"stage_unsafe_run_id run_id={run_id!r}")
    items = []
    for key in ("weights", "manifest"):  # manifest lands last
        info = pair[key]
        local = Path(info["path"])
        verified = verify_stage_file(local, info["bytes"], info["sha256"])
        items.append({**info, **verified,
                      "temp": f"{info['device_name']}.tmp-{run_id}",
                      "backup": f"{info['device_name']}"
                                f".pre-stage-{run_id}.bak"})
    try:
        ftp.cwd(remote_dir)
    except Exception as e:
        raise StageError(f"stage_ftp_cwd_failed dir={remote_dir}: {e}") \
            from e
    listing = _remote_listing(ftp)
    if listing is None:
        raise StageError(
            "stage_remote_existence_unknown: directory listing failed; "
            "refusing to upload or overwrite without a proven backup")
    collisions = [i[n] for i in items for n in ("temp", "backup")
                  if i[n] in listing]
    if collisions:
        raise StageError(
            f"stage_remote_name_collision names={collisions}")
    for i in items:
        i["existing"] = _remote_size(ftp, i["device_name"])
        i["should_back_up"] = i["device_name"] in listing \
            or i["existing"] is not None
        i["already"] = False
        if i["existing"] == i["bytes"]:
            got, sha = _hash_ftp_download(ftp, i["device_name"])
            i["already"] = got == i["bytes"] and sha == i["sha256"]
    if all(i["already"] for i in items):
        return {**pair, "status": "already_present",
                "remote_paths": [f"{remote_dir}/{i['device_name']}"
                                 for i in items]}
    backed_up, installed, temps = [], [], []
    try:
        for i in items:
            if i["already"]:
                continue
            temps.append(i)
            with Path(i["path"]).open("rb") as f:
                ftp.storbinary(f"STOR {i['temp']}", f)
            got, sha = _hash_ftp_download(ftp, i["temp"])
            if got != i["bytes"] or sha != i["sha256"]:
                raise StageError(
                    f"stage_temp_readback_mismatch remote={i['temp']} "
                    f"bytes={got} sha256={sha}")
        for i in items:
            if i["already"]:
                continue
            if i["should_back_up"]:
                ftp.rename(i["device_name"], i["backup"])
                backed_up.append(i)
            ftp.rename(i["temp"], i["device_name"])
            installed.append(i)
            temps.remove(i)
            got, sha = _hash_ftp_download(ftp, i["device_name"])
            if got != i["bytes"] or sha != i["sha256"]:
                raise StageError(
                    f"stage_final_readback_mismatch "
                    f"remote={i['device_name']} bytes={got} sha256={sha}")
    except BaseException as e:
        restores = []
        for i in reversed(items):
            if i in backed_up:
                restores.append(
                    f"{i['device_name']}:"
                    + _restore_backup(ftp, i["backup"],
                                      i["device_name"], i["existing"]))
            elif i in installed:
                try:
                    ftp.delete(i["device_name"])
                    restores.append(
                        f"{i['device_name']}:removed_unbacked_final")
                except Exception:
                    restores.append(
                        f"{i['device_name']}:remove_unbacked_final_failed")
        for i in temps:
            try:
                ftp.delete(i["temp"])
            except Exception:
                pass
        restore = ",".join(restores) or "restore_not_needed"
        if isinstance(e, StageError):
            raise StageError(f"{e} backup_restore={restore}") from e
        if isinstance(e, Exception):
            raise StageError(
                f"stage_ftp_failed: {type(e).__name__}: {e} "
                f"backup_restore={restore}") from e
        raise
    return {**pair, "status": "staged",
            "remote_paths": [f"{remote_dir}/{i['device_name']}"
                             for i in items],
            "backups": [i["backup"] if i in backed_up else None
                        for i in items]}


def connect_ftp(host: str, port: int = 2121, timeout: int = 30) -> ftplib.FTP:
    """Anonymous passive FTP, same convention as the PRX deploy."""
    try:
        ipaddress.ip_address(host)
    except ValueError as e:
        raise StageError(f"stage_unsafe_ps4_ip ip={host!r}") from e
    if not 1 <= port <= 65535:
        raise StageError(f"stage_unsafe_ps4_port port={port}")
    ftp = ftplib.FTP()
    ftp.connect(host, port, timeout=timeout)
    ftp.login("anonymous", "anonymous@example.com")
    ftp.set_pasv(True)
    return ftp


# --------------------------------------------------------------------- CLI
def _write_verdict(out: Path | None, verdict: dict) -> None:
    if out is not None:
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(
            json.dumps(redact_home(verdict), indent=2, sort_keys=True)
            + "\n", encoding="utf-8")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Locate, verify and stage the audited packed export.")
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("locate", "verify", "stage"):
        p = sub.add_parser(name)
        p.add_argument("--manifest", type=Path)
        p.add_argument("--stage", type=Path)
        p.add_argument("--search-root", type=Path, action="append",
                       default=None,
                       help="auto-locate root when neither --manifest "
                            "nor --stage is given (repeatable)")
        p.add_argument("--redact-home", action="store_true",
                       help="accepted for compatibility; home is "
                            "always redacted in verdicts")
        p.add_argument("--ceded", action="store_true",
                       help="stage the DLSZIKA ceded pair "
                            "(models/test/manifest.json + weights.bin); "
                            "default auto-locate tries it first")
        p.add_argument("--out", type=Path)
        if name == "stage":
            p.add_argument("--ps4-ip", default="192.168.0.17")
            p.add_argument("--ps4-port", type=int, default=2121)
            p.add_argument("--run-id", default="manual")
            p.add_argument("--live", action="store_true",
                           help="actually FTP-transfer; default is dry-run")
    args = parser.parse_args(argv)
    try:
        # No explicit source: the ceded DLSZIKA pair is the real
        # export on the runner PC, so it wins over the packed-v1
        # scan (whose roots original/originals do not exist and
        # which found 0 candidates in run 49036278090). An invalid
        # ceded candidate fails closed inside locate_ceded_pair;
        # only its total absence falls through to packed-v1.
        pair = None
        if args.manifest is None and args.stage is None:
            pair = locate_ceded_pair(args.search_root)
            if pair is None and args.ceded:
                raise StageError(
                    "ceded_pair_not_found: no models/test/manifest.json"
                    " + weights.bin under search roots "
                    f"{args.search_root}")
        elif args.ceded:
            raise StageError(
                "--ceded auto-locates; do not combine with "
                "--manifest/--stage")
        verdict = pair if pair is not None else locate_and_verify(
            args.manifest, args.stage, search_roots=args.search_root)
        if args.command in ("locate", "verify"):
            verdict = {"status": "verified", **verdict}
        elif not args.live:
            remote = ([f"{DEVICE_DIR}/{CEDED_WEIGHTS_DEVICE_NAME}",
                       f"{DEVICE_DIR}/{CEDED_MANIFEST_DEVICE_NAME}"]
                      if pair is not None else DEVICE_PATH)
            verdict = {"status": "dry_run_verified", **verdict,
                       "remote_path": remote,
                       "note": "dry-run: no FTP connection, nothing "
                               "uploaded; rerun with --live to stage"}
        else:
            ftp = connect_ftp(args.ps4_ip, args.ps4_port)
            try:
                verdict = (stage_pair_to_console(
                               ftp, pair, run_id=args.run_id)
                           if pair is not None else
                           stage_to_console(
                               ftp, Path(verdict["path"]),
                               run_id=args.run_id))
            finally:
                try:
                    ftp.quit()
                except Exception:
                    pass
        _write_verdict(args.out, verdict)
        print(json.dumps(redact_home(verdict), indent=2, sort_keys=True))
        return 0
    except Exception as e:
        # Every failure class writes a verdict: an FTP/OSError/
        # manifest error must not leave the workflow with no
        # artifact and no named blocker.
        verdict = {"status": "failed",
                   "blocker": f"{type(e).__name__}: {e}"
                   if not isinstance(e, StageError) else str(e)}
        try:
            _write_verdict(args.out, verdict)
        except Exception as write_error:  # still report the blocker
            print(f"BLOCKER verdict_write_failed: {write_error}",
                  file=sys.stderr)
        print(f"BLOCKER {redact_home(verdict['blocker'])}",
              file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
