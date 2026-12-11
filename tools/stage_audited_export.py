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
  the same layout ``tools/boundary_vectors.py`` inventories) or take a
  direct ``--stage`` path, then verify exact size + streaming SHA-256
  (1 MiB chunks; the 147 MB stage is never held in RAM). The known
  ``models/test/weights.bin`` (147,695,410 bytes, resource hash) is
  rejected by size/SHA-256, as it must be: it is the source resource,
  not the packed stage.
* ``stage`` (needs the PS4 on the LAN): verify locally first, then
  FTP-upload to a temp name in ``/data/GoldHEN``, read the temp file
  back over FTP and re-hash it streaming, and only then rename it onto
  the device path. A mismatched readback never renames: the temp file
  is removed and the previous device file (if any) is untouched. If a
  device file already exists with the correct hash the run is an
  idempotent no-op (no upload). If it exists with a wrong hash it is
  first renamed to a ``.pre-stage-<run-id>.bak`` backup, and restored
  if the final readback fails. Existence is proven by SIZE or by the
  directory listing, so a refused SIZE probe never lets an existing
  file be overwritten without a backup, and a refused SIZE probe on
  the temp file never discards it before the readback hash -- the
  same 550 class as collector failure #139. A restore is verified
  against the pre-backup size when that size was known.

What it never does: copy weights into this (public) repo, upload the
stage (or any payload) to GitHub/artifacts, load or execute a DLL, or
print payload bytes. Verdict JSONs carry only paths, sizes and hashes.
The live transfer runs on the self-hosted Windows runner (ps4-lan)
via ``.github/workflows/nr-stage-audited-export.yml``; ``--dry-run``
is the default and only locates + verifies locally.

FTP uses the same anonymous passive-FTP convention as the observe-only
PRX deploy workflow (``nr-prx-deploy-observeonly.yml``).
"""

from __future__ import annotations

import argparse
import ftplib
import hashlib
import json
import sys
from pathlib import Path

try:  # package import (tests) and direct script execution both work
    from tools.boundary_vectors import (
        AUDITED_STAGE_BYTES,
        AUDITED_STAGE_SHA256,
        probe_manifest,
        sha256_file,
    )
except ImportError:  # pragma: no cover - exercised by CLI use
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from boundary_vectors import (  # type: ignore
        AUDITED_STAGE_BYTES,
        AUDITED_STAGE_SHA256,
        probe_manifest,
        sha256_file,
    )

DEVICE_DIR = "/data/GoldHEN"
DEVICE_NAME = "ps4_neural_engine_packed_stage.bin"
DEVICE_PATH = f"{DEVICE_DIR}/{DEVICE_NAME}"
CHUNK_BYTES = 1024 * 1024


class StageError(Exception):
    """Fail-closed staging failure; message names the blocker."""


# ------------------------------------------------------------------ verify
def verify_stage_file(path: Path, expected_bytes: int = AUDITED_STAGE_BYTES,
                      expected_sha256: str = AUDITED_STAGE_SHA256) -> dict:
    """Exact size + streaming SHA-256 against the pin. No payload read
    beyond hashing; the file is never loaded whole into RAM."""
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
    """Stage file for a packed-v1 manifest: <dir>/model/<file>."""
    probe = probe_manifest(manifest_path)
    if not probe.get("is_packed_v1"):
        raise StageError(
            f"manifest_not_packed_v1 path={manifest_path} "
            f"format={probe.get('format')}")
    stages = probe.get("stages") or []
    if len(stages) != 1 or not stages[0].get("file"):
        raise StageError(
            f"manifest_stage_ambiguous path={manifest_path} "
            f"stages={len(stages)}")
    stage = (manifest_path.resolve().parent / "model" /
             Path(*Path(stages[0]["file"]).parts))
    if not stage.is_file():
        raise StageError(
            f"manifest_stage_missing manifest={manifest_path} "
            f"stage={stage}")
    return stage


def locate_and_verify(manifest_path: Path | None = None,
                      stage_path: Path | None = None,
                      expected_bytes: int = AUDITED_STAGE_BYTES,
                      expected_sha256: str = AUDITED_STAGE_SHA256) -> dict:
    """Exactly one source. Returns the verified stage identity."""
    if bool(manifest_path) == bool(stage_path):
        raise StageError("locate requires exactly one of --manifest/--stage")
    if manifest_path is not None:
        stage = resolve_stage_path(manifest_path)
        verdict = verify_stage_file(stage, expected_bytes, expected_sha256)
        verdict["manifest"] = str(manifest_path)
        return verdict
    assert stage_path is not None
    return verify_stage_file(stage_path, expected_bytes, expected_sha256)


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


def _remote_listed(ftp, remote_name: str) -> bool:
    """True when the name appears in the remote directory listing.

    SIZE alone cannot prove absence: the GoldHEN FTP server refuses
    SIZE on some paths (the same 550 class as collector failure
    #139), so a refused SIZE must never be read as "no file there"
    and must never let an existing file be overwritten without a
    backup. Listing membership is the second witness.
    """
    try:
        names = ftp.nlst()
    except Exception:
        return False
    return any(Path(n).name == remote_name for n in names)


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
    device file is backed up first and restored on readback failure.
    ``ftp`` needs storbinary/retrbinary/rename/size/delete/cwd.
    Returns a metadata-only verdict (no payload)."""
    verified = verify_stage_file(local_path, expected_bytes, expected_sha256)
    ftp.cwd(remote_dir)
    temp_name = f"{final_name}.tmp-{run_id}"
    backup_name = f"{final_name}.pre-stage-{run_id}.bak"

    # Idempotent no-op: the correct stage is already on the console.
    existing = _remote_size(ftp, final_name)
    if existing == expected_bytes:
        got_bytes, got_sha = _hash_ftp_download(ftp, final_name)
        if got_bytes == expected_bytes and got_sha == expected_sha256:
            verdict = dict(verified)
            verdict.update({"status": "already_present",
                            "remote_path": f"{remote_dir}/{final_name}",
                            "remote_bytes": got_bytes,
                            "remote_sha256": got_sha})
            return verdict
    # Existence needs two witnesses: a SIZE number proves the file
    # is there, a listing hit proves it when SIZE is refused. Only
    # when both are silent is the path treated as absent. An existing
    # file is always backed up before the rename, never overwritten
    # in place, even when its SIZE probe was refused.
    listed = _remote_listed(ftp, final_name)
    should_back_up = listed or existing is not None

    backed_up = False
    with local_path.open("rb") as f:
        ftp.storbinary(f"STOR {temp_name}", f)
    try:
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
        try:
            ftp.rename(temp_name, final_name)
        except Exception as e:
            restore = "restore_not_needed"
            if backed_up:
                restore = _restore_backup(
                    ftp, backup_name, final_name, existing)
            raise StageError(
                f"stage_rename_failed: {e} backup_restore={restore}") from e
        final_bytes, final_sha = _hash_ftp_download(ftp, final_name)
        if final_bytes != expected_bytes or final_sha != expected_sha256:
            # Roll back to the previous device file, if one was kept,
            # and report whether the restore itself was proven.
            restore = "restore_not_needed"
            if backed_up:
                restore = _restore_backup(
                    ftp, backup_name, final_name, existing)
            raise StageError(
                f"stage_final_readback_mismatch remote={final_name} "
                f"bytes={final_bytes} sha256={final_sha} "
                f"backup_restore={restore}")
    except StageError:
        try:
            ftp.delete(temp_name)
        except Exception:
            pass
        raise
    verdict = dict(verified)
    verdict.update({"status": "staged",
                    "remote_path": f"{remote_dir}/{final_name}",
                    "remote_bytes": final_bytes,
                    "remote_sha256": final_sha,
                    "backup": backup_name if backed_up else None})
    return verdict


def connect_ftp(host: str, port: int = 2121, timeout: int = 30) -> ftplib.FTP:
    """Anonymous passive FTP, same convention as the PRX deploy."""
    ftp = ftplib.FTP()
    ftp.connect(host, port, timeout=timeout)
    ftp.login("anonymous", "anonymous@example.com")
    ftp.set_pasv(True)
    return ftp


# --------------------------------------------------------------------- CLI
def _write_verdict(out: Path | None, verdict: dict) -> None:
    if out is not None:
        out.write_text(json.dumps(verdict, indent=2, sort_keys=True) + "\n",
                       encoding="utf-8")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Locate, verify and stage the audited packed export.")
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("locate", "verify", "stage"):
        p = sub.add_parser(name)
        p.add_argument("--manifest", type=Path)
        p.add_argument("--stage", type=Path)
        p.add_argument("--out", type=Path)
        if name == "stage":
            p.add_argument("--ps4-ip", default="192.168.0.17")
            p.add_argument("--ps4-port", type=int, default=2121)
            p.add_argument("--run-id", default="manual")
            p.add_argument("--live", action="store_true",
                           help="actually FTP-transfer; default is dry-run")
    args = parser.parse_args(argv)
    try:
        if args.command in ("locate", "verify"):
            verdict = locate_and_verify(args.manifest, args.stage)
            verdict = {"status": "verified", **verdict}
        else:
            verdict = locate_and_verify(args.manifest, args.stage)
            if not args.live:
                verdict = {"status": "dry_run_verified", **verdict,
                           "remote_path": DEVICE_PATH,
                           "note": "dry-run: no FTP connection, nothing "
                                   "uploaded; rerun with --live to stage"}
            else:
                ftp = connect_ftp(args.ps4_ip, args.ps4_port)
                try:
                    verdict = stage_to_console(
                        ftp, Path(verdict["path"]), run_id=args.run_id)
                finally:
                    try:
                        ftp.quit()
                    except Exception:
                        pass
        _write_verdict(args.out, verdict)
        print(json.dumps(verdict, indent=2, sort_keys=True))
        return 0
    except StageError as e:
        verdict = {"status": "failed", "blocker": str(e)}
        _write_verdict(args.out, verdict)
        print(f"BLOCKER {e}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
