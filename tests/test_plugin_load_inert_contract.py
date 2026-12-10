#!/usr/bin/env python3
"""Contract: plugin_load installs no detour hooks while gated.

Device 2026-12-09: image flickered in the menu even with the
passthrough hook, so load must stay inert; hooks install only
on the recording chord or the Up+X ON edge.
"""
import pathlib
import re
import sys

src = pathlib.Path("platform/ps4/goldhen/plugin/main.c").read_text()
load = src[src.index("plugin_load("):src.index("plugin_unload(")]
for forbidden in ("HOOK32(", "install_display_probe_hook()",
                  "install_hooks_once(", "load_saved_config()",
                  "pne_nr_runtime_prepare()"):
    assert forbidden not in load, f"plugin_load must not call {forbidden}"
assert src.count('install_hooks_once("recording")') == 1
assert src.count('install_hooks_once("toggle-on")') == 1
assert "remove_hooks();" in src[src.index("plugin_unload("):]
print("plugin load inert contract PASS")
