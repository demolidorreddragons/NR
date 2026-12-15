#!/usr/bin/env python3
"""Read-only DLSZIKA semantics discovery (no boundary vectors).

v2: the declared slice extent ends 24 bytes past weights.bin, so
declared offsets may diverge from file positions by a framing
delta.  Pad scoring alone only identifies displacement =
delta + payload_shift (the payload window is offset+displacement);
the gap-name probe identifies delta separately, because gap
positions depend on delta only.  payload_shift is derived only
when both are exact and unique; a unique exact displacement with
unproven delta is reported as partial progress and the framing
blocker stays.

Reads only the ceded manifest/weights and, optionally, DLL bytes.
It never uploads weights/DLL content: output is counts, hashes and
verdicts.  The payload-shift probe uses structural evidence already
pinned in this repo: every ceded record is reference_size+40 and the
reference layout contains known zero-padding segments.  For each
candidate payload shift 0..40 it scores those pads (must be zero),
f16 scale segments (finite) and E4M3 matrix segments (NaN codes
0x7f/0xff should be rare).  A shift is only *derived* when it is
unanimous/exact on pads; otherwise the blocker stays named.
DLL handling is strings-only (ASCII/UTF-16 keyword counts), the DLL
is never loaded or executed.
"""
import argparse, collections, hashlib, json, math, mmap, re, struct, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from tools.validate_model_manifest import reference_layout_sizes

KEYWORDS = [b"dlss", b"neural", b"blend", b"history", b"motion",
            b"depth", b"color", b"style", b"tone", b"mask",
            b"e4m3", b"fp8", b"attention", b"window", b"transition"]

def channels(owner):
    for lo, hi, c in [(1,4,32),(5,8,64),(9,14,128),(15,22,256),
                      (48,55,256),(56,61,128),(62,65,64),(66,69,32)]:
        if lo <= owner <= hi: return c
    return 0

def weights_end(c):
    e = c >= 64; n = c // 32 if e else 0
    return (n*c*128 if e else c*128) + (n*128*32 + n*32*c if e else 128*c)

def segments(name):
    """(kind, offset, size); kind in pad/f16/e4m3 for fused records."""
    m = re.fullmatch(r"block(\d+)\.layer(\d+)\.(.+)", name)
    if not m: return []
    owner, c = int(m.group(1)), channels(int(m.group(1)))
    if not c or m.group(3) != "layer": return []
    transition = owner in (48, 56, 62, 66)
    out, pos = [], 0
    def add(kind, size):
        nonlocal pos
        if size: out.append((kind, pos, size)); pos += size
    add("e4m3", weights_end(c))
    if transition:
        narrow = 16 if c == 32 else 0
        add("e4m3", 2*c*c); add("pad", narrow); add("f16", 2*c)
        add("pad", narrow); add("f16", 2*c)
    else:
        add("pad", 16); add("f16", 2*c); add("pad", 16)
    add("e4m3", 3*c*c)                    # qkv
    add("f16", (c//32)*8192)              # relative prior
    add("f32", ((c//32)*4 + 15)//16*16)   # head scales + pad
    add("e4m3", c*c)                      # projection
    add("f16", 2*c)                       # attn skip
    # Record tail to the exact reference size: 16 B pad, except
    # downsample owners 4/8/14/22 whose tail is the c->2c
    # projection (2c*c bytes; owner 4 adds the 16 B pad, order
    # between projection and pad unproven, scored as e4m3 only).
    if owner in (4, 8, 14, 22):
        add("e4m3", 2*c*c + (16 if c == 32 else 0))
    else:
        add("pad", 16)
    return out

def f16_finite(mm, off, size):
    ok = total = 0
    for i in range(off, off + size - 1, 2):
        total += 1
        if struct.unpack_from("<H", mm, i)[0] & 0x7c00 != 0x7c00: ok += 1
    return ok, total

def discover(manifest_path, weights_path, dll_path=None):
    manifest = json.loads(Path(manifest_path).read_text())
    tensors = [t for t in manifest.get("tensors", []) if t.get("is_weight")]
    tensors.sort(key=lambda t: t["offset"])
    ref = reference_layout_sizes()
    result = {"schema": "dlszika-semantics-discovery-v2",
              "manifest": {"blocks": len(manifest.get("blocks", [])),
                           "tensors": len(manifest.get("tensors", [])),
                           "weights": len(tensors),
                           "source_commit": manifest.get("source_commit"),
                           "attrs_empty": sum(1 for b in manifest.get("blocks", [])
                                              if not b.get("attrs"))},
              "blockers": []}
    blocks = manifest.get("blocks", [])
    all_tensors = manifest.get("tensors", [])
    by_name = {t.get("name"): t for t in all_tensors}
    weight_names = {t["name"] for t in tensors}
    io_names = {t.get("name") for t in all_tensors if not t.get("is_weight")}
    edges = collections.Counter(); activation_edges = 0
    for b in blocks:
        for src in b.get("inputs", []) or []:
            kind = ("weight" if src in weight_names else
                    "io" if src in io_names else "undeclared")
            edges[kind] += 1
            if kind == "io" and b.get("op_type") != "Output":
                activation_edges += 1
    result["graph"] = {
        "op_counts": dict(sorted(collections.Counter(
            b.get("op_type") for b in blocks).items(), key=lambda kv: str(kv[0]))),
        "topo_order_is_sequential": manifest.get("topo_order") == list(range(len(blocks))),
        "input_edge_kinds": dict(edges),
        "declared_activation_edges": activation_edges,
        "intermediate_tensors": sum(1 for t in all_tensors
            if not t.get("is_weight") and t.get("name") not in
            {"input_color", "input_depth", "input_motion_vectors", "output_color"}),
        "io_shapes": {t.get("name"): t.get("shape") for t in all_tensors
                      if not t.get("is_weight")},
        "weight_shape_kinds": dict(collections.Counter(
            "flat" if len(t.get("shape") or []) == 1 else
            f"rank{len(t.get('shape') or [])}" for t in tensors)),
        "attrs_nonempty": sum(1 for b in blocks if b.get("attrs")),
    }
    manifest_keys = set()
    def collect_keys(obj):
        if isinstance(obj, dict):
            manifest_keys.update(str(k).lower() for k in obj)
            for v in obj.values(): collect_keys(v)
        elif isinstance(obj, list):
            for v in obj: collect_keys(v)
    collect_keys(manifest)
    result["boundary_vectors"] = {
        "manifest_keys_present": sorted(k for k in manifest_keys
            if "vector" in k or "expected" in k or "golden" in k),
        "pinned": False}
    with open(weights_path, "rb") as fh:
        mm = mmap.mmap(fh.fileno(), 0, access=mmap.ACCESS_READ)
        result["weights_bytes"] = len(mm)
        result["weights_sha256"] = hashlib.sha256(mm).hexdigest()
        # --- Framing delta probe ---------------------------------
        # Declared extent = file+24, so declared offsets may be
        # stream coordinates diverging from file positions by a
        # constant delta.  Gap windows depend on delta only: if
        # every gap carries the next tensor name at one consistent
        # position for exactly one delta, delta is derived.
        gap_pairs = [(a, b) for a, b in zip(tensors, tensors[1:])
                     if b["offset"] > a["offset"] + a["size"]]
        delta_sweep = []
        for delta in range(-80, 17):
            found, positions = 0, collections.Counter()
            for prev, cur in gap_pairs:
                start = prev["offset"] + prev["size"] + delta
                end = cur["offset"] + delta
                if 0 <= start < end <= len(mm):
                    at = mm[start:end].find(cur["name"].encode())
                    if at >= 0:
                        found += 1; positions[at] += 1
            delta_sweep.append({"delta": delta, "gaps": len(gap_pairs),
                                "next_name_in_gap": found,
                                "name_positions": dict(positions)})
        # Name-in-gap alone cannot fix delta: sliding the window
        # by up to 16 keeps every name inside (position shifts).
        # Candidates are deltas where all gaps carry the name at
        # one consistent position; the 16 other bytes must then
        # break the tie (below) or delta stays unproven.
        delta_candidates = [d["delta"] for d in delta_sweep
                            if d["gaps"] > 0
                            and d["next_name_in_gap"] == d["gaps"]
                            and len(d["name_positions"]) == 1
                            and all(b["offset"] - (a["offset"] + a["size"])
                                    == 16 + len(b["name"])
                                    for a, b in gap_pairs)]
        framing_delta = None  # set after gap-field tie-break
        at_zero = next(d for d in delta_sweep if d["delta"] == 0)
        result["framing"] = {
            "first_offset": tensors[0]["offset"] if tensors else None,
            "gaps": len(gap_pairs),
            "next_name_in_gap": at_zero["next_name_in_gap"],
            "extent_minus_file":
                max(t["offset"]+t["size"] for t in tensors) - len(mm)
                if tensors else None,
            "delta_candidates": [d for d in delta_sweep
                                 if d["next_name_in_gap"] > 0],
            "framing_delta": None,
            "framing_delta_candidates": delta_candidates,
            "framing_delta_verdict": "unproven"}
        # Gap field probe: the 16 non-name bytes of each gap,
        # tested against values already declared in the manifest
        # (verdict counts only, no raw bytes emitted).
        def gap_fields(delta):
            hits = collections.Counter(); checked = 0
            for prev, cur in gap_pairs:
                start = prev["offset"] + prev["size"] + delta
                end = cur["offset"] + delta
                if not (0 <= start < end <= len(mm)): continue
                gap = bytes(mm[start:end]); name = cur["name"].encode()
                at = gap.find(name)
                if at < 0: continue
                other = gap[:at] + gap[at+len(name):]
                if len(other) != 16: continue
                checked += 1
                known = {"name_len": len(name), "size": cur["size"],
                         "ref_size": ref.get(cur["name"]),
                         "offset": cur["offset"],
                         "end": cur["offset"] + cur["size"],
                         "prev_size": prev["size"]}
                for off in (0, 4, 8, 12):
                    for fmt, width in (("<I", 4), (">I", 4),
                                       ("<Q", 8), (">Q", 8)):
                        if off + width > 16: continue
                        v = struct.unpack_from(fmt, other, off)[0]
                        for label, want in known.items():
                            if want is not None and v == want:
                                hits[f"off{off}_{fmt}_{label}"] += 1
                if other.count(0) == 16: hits["all_zero"] += 1
            return {"delta": delta, "gaps_checked": checked,
                    "field_matches": dict(hits)}
        field_reports = {d: gap_fields(d) for d in
                         sorted({0} | set(delta_candidates))}
        result["framing"]["gap_fields"] = list(field_reports.values())
        # Tie-break: exactly one candidate whose 16 other bytes
        # match a declared value (or are all zero) in every gap.
        def field_exact(d):
            r = field_reports.get(d)
            return bool(r and r["gaps_checked"] == len(gap_pairs)
                        and len(gap_pairs) > 0
                        # Small values (name_len) match spuriously
                        # in shifted windows; only large per-gap
                        # values or all-zero fields break the tie.
                        and any(v == len(gap_pairs) and
                                (label == "all_zero" or
                                 label.endswith(("_size", "_offset",
                                                 "_end")))
                                for label, v in
                                r["field_matches"].items()))
        exact_field = [d for d in delta_candidates if field_exact(d)]
        if len(exact_field) == 1:
            framing_delta = exact_field[0]
            result["framing"]["framing_delta"] = framing_delta
            result["framing"]["framing_delta_verdict"] = (
                "derived_exact_gap_names_and_fields")
        # Header/trailer classification at candidate deltas:
        # counts and the first tensor name position only.
        def header_trailer(delta):
            first = tensors[0]; head_end = first["offset"] + delta
            head = bytes(mm[:head_end]) if head_end > 0 else b""
            last_end = max(t["offset"] + t["size"] for t in tensors) + delta
            tail = bytes(mm[last_end:]) if 0 <= last_end < len(mm) else b""
            return {"delta": delta, "header_bytes": len(head),
                    "header_zero": head.count(0),
                    "first_name_at": head.find(first["name"].encode()),
                    "trailer_bytes": len(tail),
                    "trailer_zero": tail.count(0),
                    "declared_end_minus_file": last_end - len(mm)}
        if tensors:
            result["framing"]["header_trailer"] = [
                header_trailer(d) for d in sorted(
                    {0} | ({framing_delta} if framing_delta is not None
                           else set()))]
        # --- Displacement probe ----------------------------------
        # Payload window = offset + displacement, displacement =
        # delta + shift, shift in 0..40.  Pad segments of the 44
        # fused/transition records (1952 pad bytes in the real
        # graph) must be exactly zero at the true displacement.
        eligible = [t for t in tensors if segments(t["name"])
                    and t["name"] in ref
                    and t["size"] == ref[t["name"]] + 40]
        disp = {}
        per_record_exact = collections.Counter()
        for d in range(-80, 57):
            pad = pad_zero = records = exact_records = 0
            for t in eligible:
                base = t["offset"] + d
                if base < 0 or base + ref[t["name"]] > len(mm): continue
                records += 1; rec_pad = rec_zero = 0
                for kind, off, size in segments(t["name"]):
                    if kind != "pad": continue
                    rec_pad += size
                    rec_zero += mm[base+off:base+off+size].count(0)
                pad += rec_pad; pad_zero += rec_zero
                if rec_pad and rec_zero == rec_pad: exact_records += 1
            disp[d] = {"displacement": d, "pad": pad,
                       "pad_zero": pad_zero, "records": records,
                       "exact_records": exact_records}
        for t in eligible:
            exact = [d for d in range(-80, 57)
                     if t["offset"] + d >= 0
                     and t["offset"] + d + ref[t["name"]] <= len(mm)
                     and all(mm[t["offset"]+d+off:
                                t["offset"]+d+off+size].count(0) == size
                             for kind, off, size in segments(t["name"])
                             if kind == "pad")]
            per_record_exact[len(exact) if len(exact) <= 1 else 2] += 1
        exact_disps = [d for d, v in disp.items()
                       if v["pad"] > 0 and v["pad_zero"] == v["pad"]
                       and v["records"] >= 2
                       and v["exact_records"] == v["records"]]
        displacement = exact_disps[0] if len(exact_disps) == 1 else None
        ranked = sorted(disp.values(),
                        key=lambda v: (-(v["pad_zero"]/v["pad"]
                                         if v["pad"] else 0),
                                       -v["pad"]))
        result["shift_probe"] = ranked[:5]
        result["eligible_records"] = len(eligible)
        result["per_record_exact_displacements"] = {
            "none": per_record_exact[0], "exactly_one": per_record_exact[1],
            "multiple": per_record_exact[2]}
        result["displacement"] = displacement
        result["displacement_verdict"] = (
            "derived_exact_zero_pads" if displacement is not None
            else "unproven")
        # Full segment statistics at the best displacement only
        # (corroboration; never proof of internal order).
        best = ranked[0] if ranked else {"displacement": 0}
        stats = {"f16_ok": 0, "f16": 0, "f32_ok": 0, "f32": 0,
                 "e4m3_nan": 0, "e4m3": 0}
        for t in eligible:
            base = t["offset"] + best["displacement"]
            if base < 0 or base + ref[t["name"]] > len(mm): continue
            for kind, off, size in segments(t["name"]):
                chunk = mm[base+off:base+off+size]
                if kind == "f16":
                    ok, total = f16_finite(mm, base+off, size)
                    stats["f16_ok"] += ok; stats["f16"] += total
                elif kind == "f32":
                    for i in range(base+off, base+off+size-3, 4):
                        stats["f32"] += 1
                        v = struct.unpack_from("<f", mm, i)[0]
                        if math.isfinite(v) and abs(v) < 1e4:
                            stats["f32_ok"] += 1
                elif kind == "e4m3":
                    stats["e4m3"] += size
                    stats["e4m3_nan"] += chunk.count(0x7f) + chunk.count(0xff)
        second = ranked[1] if len(ranked) > 1 else best
        result["shift_margin"] = {
            "best_displacement": best["displacement"],
            "best_pad_zero_ratio": (best["pad_zero"]/best["pad"]
                                    if best["pad"] else 0),
            "second_displacement": second["displacement"],
            "second_pad_zero_ratio": (second["pad_zero"]/second["pad"]
                                      if second["pad"] else 0),
            "best_f16_finite_ratio": (stats["f16_ok"]/stats["f16"]
                                      if stats["f16"] else 0),
            "best_f32_sane_ratio": (stats["f32_ok"]/stats["f32"]
                                    if stats["f32"] else 0),
            "best_e4m3_nan_ratio": (stats["e4m3_nan"]/stats["e4m3"]
                                    if stats["e4m3"] else 0)}
        # Shift is derived only when delta and displacement are
        # separately exact and their difference is a legal shift.
        shift = None
        if framing_delta is not None and displacement is not None:
            cand = displacement - framing_delta
            if 0 <= cand <= 40: shift = cand
        result["payload_shift"] = shift
        result["payload_shift_verdict"] = (
            "derived_exact_zero_pads_and_gap_names"
            if shift is not None else "unproven")
        result["internal_order_verdict"] = (
            "corroborated_by_segment_statistics_not_proven"
            if shift is not None else "unproven")
        if shift is None:
            result["blockers"].append("record_framing_payload_unproven")
        mm.close()
    if dll_path:
        data = Path(dll_path).read_bytes()
        low = data.lower()
        # Tensor-name presence: does the DLL reference the ceded
        # graph's own names?  Aggregate counts only.
        def present(name):
            raw = name.encode()
            return raw in data or raw.decode().encode("utf-16le") in data
        result["dll"] = {"bytes": len(data),
                         "sha256": hashlib.sha256(data).hexdigest(),
                         "keyword_counts": {k.decode(): low.count(k) +
                                            low.count(b"\x00".join(
                                                bytes([c]) for c in k))
                                            for k in KEYWORDS},
                         "manifest_tensor_names_present":
                             sum(1 for t in all_tensors
                                 if t.get("name") and present(t["name"])),
                         "manifest_tensor_names_total": len(all_tensors),
                         "io_names_present": sorted(
                             t["name"] for t in all_tensors
                             if not t.get("is_weight") and t.get("name")
                             and present(t["name"]))}
    # Semantics that weights/manifest/DLL strings alone cannot prove.
    result["blockers"] += ["activation_wiring_undeclared",
                           "activation_shapes_undeclared",
                           "attrs_empty_106_of_106",
                           "weight_internal_order_unproven",
                           "pre_post_process_undeclared",
                           "boundary_vectors_unpinned"]
    result["dispatch_allowed"] = False
    result["app_generation_allowed"] = False
    return result

def main():
    p = argparse.ArgumentParser()
    p.add_argument("--manifest", required=True)
    p.add_argument("--weights", required=True)
    p.add_argument("--dll")
    p.add_argument("--out")
    a = p.parse_args()
    text = json.dumps(discover(a.manifest, a.weights, a.dll), indent=2)
    if a.out: Path(a.out).write_text(text + "\n")
    print(text)
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
