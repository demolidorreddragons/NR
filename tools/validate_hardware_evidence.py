#!/usr/bin/env python3
"""Fail-closed validator for NR hardware-qualification evidence.

Reads a JSON manifest of *observed* evidence and prints a verdict.
It never contacts the console. Anything missing, user-reported-only,
or inconsistent keeps the verdict at observe_only.
"""
import json
import re
import sys

SHA256 = re.compile(r"^[0-9a-f]{64}$")
EXPECTED_FIRMWARE = "14.02"
EXPECTED_GOLDHEN = "2.4b18.14"
EXPECTED_SHADER_COUNT = 20


def _is_sha256(value):
    return isinstance(value, str) and SHA256.match(value) is not None


def _section(ev, key):
    value = ev.get(key, {})
    return value if isinstance(value, dict) else {}


def blockers(ev):
    if not isinstance(ev, dict):
        return ["evidence_malformed_not_object"]
    b = []
    prx = _section(ev, "prx")
    hashes = [prx.get(k) for k in
              ("build_sha256", "installed_get_sha256", "manifest_sha256")]
    if not all(_is_sha256(h) for h in hashes):
        b.append("prx_hash_missing_or_malformed")
    elif len(set(hashes)) != 1:
        b.append("prx_identity_conflict")
    if prx.get("list_size_bytes") != prx.get("get_size_bytes") or \
            type(prx.get("get_size_bytes")) is not int or \
            prx.get("get_size_bytes", 0) <= 0:
        b.append("prx_size_conflict")
    fw = _section(ev, "firmware")
    if fw.get("version") != EXPECTED_FIRMWARE or fw.get("source") != "device":
        b.append("firmware_not_device_verified")
    gh = _section(ev, "goldhen")
    if gh.get("version") != EXPECTED_GOLDHEN or gh.get("source") != "device" or \
            not _is_sha256(gh.get("payload_sha256")):
        b.append("goldhen_not_device_verified")
    if ev.get("plugin_loader_enabled") is not True:
        b.append("plugin_loader_unconfirmed")
    if ev.get("plugin_loaded_observed") is not True:
        b.append("plugin_load_unobserved")
    ad = _section(ev, "title_adapter")
    if not isinstance(ad.get("title_id"), str) or not ad["title_id"].strip() or ad.get("readback_fence_qualified") is not True:
        b.append("title_adapter_unqualified")
    # First title (God of War Ragnarok) profile must be qualified
    # from device observation; see title_adapter_profile.h.
    if ad.get("profile_qualified") is not True:
        b.append("title_profile_unqualified")
    if ev.get("gnm_backend_present") is not True:
        b.append("gnm_backend_absent")
    sh = _section(ev, "shaders")
    if sh.get("embedded_count") != EXPECTED_SHADER_COUNT or \
            sh.get("hashes_verified") is not True:
        b.append("shaders_unverified")
    if ev.get("user_confirmed_activation") is not True:
        b.append("activation_unconfirmed")
    return b


def main(argv):
    if len(argv) != 2:
        print("usage: validate_hardware_evidence.py <evidence.json>")
        return 2
    try:
        with open(argv[1], encoding="utf-8") as fh:
            ev = json.load(fh)
    except (OSError, UnicodeDecodeError, json.JSONDecodeError):
        print(json.dumps({"verdict": "observe_only",
                          "blockers": ["evidence_unreadable_or_malformed"]},
                         indent=2))
        return 2
    found = blockers(ev)
    verdict = "neural_allowed" if not found else "observe_only"
    print(json.dumps({"verdict": verdict, "blockers": found}, indent=2))
    return 0 if not found else 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
