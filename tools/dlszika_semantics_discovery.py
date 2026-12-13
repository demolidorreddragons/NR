#!/usr/bin/env python3
"""Read-only DLSZIKA semantics discovery (no boundary vectors).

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
    result = {"schema": "dlszika-semantics-discovery-v1",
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
        # Framing gaps: does the gap carry the next tensor name?
        gaps = name_in_gap = 0
        for prev, cur in zip(tensors, tensors[1:]):
            start, end = prev["offset"] + prev["size"], cur["offset"]
            if 0 <= start < end <= len(mm):
                gaps += 1
                if cur["name"].encode() in mm[start:end]: name_in_gap += 1
        result["framing"] = {"first_offset": tensors[0]["offset"] if tensors else None,
                             "gaps": gaps, "next_name_in_gap": name_in_gap,
                             "extent_minus_file":
                                 max(t["offset"]+t["size"] for t in tensors) - len(mm)}
        # Payload-shift probe over known structural segments.
        scores = {s: {"pad_zero":0,"pad":0,"f16_ok":0,"f16":0,
                      "e4m3_nan":0,"e4m3":0,"f32_ok":0,"f32":0,"records":0} for s in range(41)}
        for t in tensors:
            segs = segments(t["name"])
            if not segs or t["name"] not in ref: continue
            if t["size"] != ref[t["name"]] + 40: continue
            for shift in range(41):
                base = t["offset"] + shift
                if base + ref[t["name"]] > len(mm): continue
                sc = scores[shift]; sc["records"] += 1
                for kind, off, size in segs:
                    chunk = mm[base+off:base+off+size]
                    if kind == "pad":
                        sc["pad"] += size; sc["pad_zero"] += chunk.count(0)
                    elif kind == "f16":
                        ok, total = f16_finite(mm, base+off, size)
                        sc["f16_ok"] += ok; sc["f16"] += total
                    elif kind == "f32":
                        for i in range(base+off, base+off+size-3, 4):
                            sc["f32"] += 1
                            v = struct.unpack_from("<f", mm, i)[0]
                            if math.isfinite(v) and abs(v) < 1e4: sc["f32_ok"] += 1
                    elif kind == "e4m3":
                        sc["e4m3"] += size
                        sc["e4m3_nan"] += chunk.count(0x7f) + chunk.count(0xff)
        ranked = sorted(scores.items(),
                        key=lambda kv: (-(kv[1]["pad_zero"]/kv[1]["pad"] if kv[1]["pad"] else 0),
                                        kv[1]["e4m3_nan"]/max(1, kv[1]["e4m3"])))
        result["shift_probe"] = [{"shift": s, **v} for s, v in ranked[:5]]
        best_shift, best = ranked[0]
        exact = best["pad"] > 0 and best["pad_zero"] == best["pad"]
        second = ranked[1][1]
        unique = exact and second["pad_zero"] < second["pad"]
        result["payload_shift"] = best_shift if unique else None
        result["payload_shift_verdict"] = (
            "derived_exact_zero_pads" if unique else "unproven")
        result["shift_margin"] = {
            "best_pad_zero_ratio": best["pad_zero"]/best["pad"] if best["pad"] else 0,
            "second_shift": ranked[1][0],
            "second_pad_zero_ratio": second["pad_zero"]/second["pad"] if second["pad"] else 0,
            "best_f16_finite_ratio": best["f16_ok"]/best["f16"] if best["f16"] else 0,
            "best_f32_sane_ratio": best["f32_ok"]/best["f32"] if best["f32"] else 0,
            "best_e4m3_nan_ratio": best["e4m3_nan"]/best["e4m3"] if best["e4m3"] else 0}
        # Segment order is only corroborated, never proven, by these
        # statistics: a permuted internal order can share them.
        result["internal_order_verdict"] = (
            "corroborated_by_segment_statistics_not_proven" if unique
            else "unproven")
        if not unique:
            result["blockers"].append("record_framing_payload_unproven")
        mm.close()
    if dll_path:
        data = Path(dll_path).read_bytes()
        low = data.lower()
        result["dll"] = {"bytes": len(data),
                         "sha256": hashlib.sha256(data).hexdigest(),
                         "keyword_counts": {k.decode(): low.count(k) +
                                            low.count(b"\x00".join(
                                                bytes([c]) for c in k))
                                            for k in KEYWORDS}}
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
