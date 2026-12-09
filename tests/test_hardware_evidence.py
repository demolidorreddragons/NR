#!/usr/bin/env python3
import copy
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "tools"))
from validate_hardware_evidence import blockers  # noqa: E402

H = "a" * 64
GOOD = {
    "prx": {"build_sha256": H, "installed_get_sha256": H,
            "manifest_sha256": H, "list_size_bytes": 317216,
            "get_size_bytes": 317216},
    "firmware": {"version": "14.02", "source": "device"},
    "goldhen": {"version": "2.4b18.14", "source": "device",
                "payload_sha256": "b" * 64},
    "plugin_loader_enabled": True,
    "plugin_loaded_observed": True,
    "title_adapter": {"title_id": "CUSA00000",
                      "readback_fence_qualified": True,
                      "profile_qualified": True},
    "gnm_backend_present": True,
    "shaders": {"embedded_count": 20, "hashes_verified": True},
    "user_confirmed_activation": True,
}


def main():
    assert blockers(GOOD) == [], blockers(GOOD)
    # Known repo state: PRX identity conflict + size conflict.
    ev = copy.deepcopy(GOOD)
    ev["prx"]["installed_get_sha256"] = "c" * 64
    ev["prx"]["list_size_bytes"] = 224128
    assert "prx_identity_conflict" in blockers(ev)
    assert "prx_size_conflict" in blockers(ev)
    # User-reported firmware/GoldHEN never qualifies.
    ev = copy.deepcopy(GOOD)
    ev["firmware"]["source"] = "user_reported"
    ev["goldhen"]["source"] = "user_reported"
    assert "firmware_not_device_verified" in blockers(ev)
    assert "goldhen_not_device_verified" in blockers(ev)
    # Unqualified title profile blocks even with readback qualified.
    ev = copy.deepcopy(GOOD)
    ev["title_adapter"]["profile_qualified"] = False
    assert "title_profile_unqualified" in blockers(ev)
    # Empty evidence blocks everything, never allows.
    assert len(blockers({})) >= 8
    # Malformed evidence is rejected, never crashes or allows.
    assert blockers([]) == ["evidence_malformed_not_object"]
    assert blockers("x") == ["evidence_malformed_not_object"]
    assert blockers({"prx": "x"})
    ev = copy.deepcopy(GOOD)
    ev["prx"]["list_size_bytes"] = ev["prx"]["get_size_bytes"] = True
    assert "prx_size_conflict" in blockers(ev)
    ev = copy.deepcopy(GOOD)
    ev["prx"]["list_size_bytes"] = ev["prx"]["get_size_bytes"] = 0
    assert "prx_size_conflict" in blockers(ev)
    print("test_hardware_evidence: PASS")


if __name__ == "__main__":
    main()
