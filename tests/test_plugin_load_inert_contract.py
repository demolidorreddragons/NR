#!/usr/bin/env python3
"""Contract: plugin_load captures registration, nothing else.

Device 2026-12-10: flip identity 90/90 but disp_num=0 --
lazy hooks missed sceVideoOutRegisterBuffers, so the
registration-only hook installs at load. Everything else
stays deferred: no submit/flip detour, no config IO, no
.sb prepare. Device 2026-12-10: no flicker with input
absent 20 s; input thread now created at load but dormant
(no UserService/Pad init, no polling) until registration.
Bubble display writes stay gated off in the bridge.
"""
import pathlib

root = pathlib.Path("platform/ps4/goldhen/plugin")
src = (root / "main.c").read_text()
bridge = (root / "nr_runtime_bridge.h").read_text()
load = src[src.index("plugin_load("):src.index("plugin_unload(")]
# Registration capture at load, exactly once.
assert load.count("install_display_probe_hook()") == 1
for forbidden in ("HOOK32(", "install_hooks_once(",
                  "load_saved_config()",
                  "pne_nr_runtime_prepare()"):
    assert forbidden not in load, f"plugin_load must not do {forbidden}"
# Input thread created at load, dormant until registration.
assert "input_thread, NULL" in load
assert "input_delay_thread" not in src
assert "input_wake reason=" in src
assert "display_registration_replay" in src
assert src.count('install_hooks_once("recording")') == 1
assert src.count('install_hooks_once("toggle-on")') == 1
# Registration hook: bookkeeping + log only, no buffer deref
# of display contents (addresses[i] null check is allowed).
hook = src[src.index("int32_t sceVideoOutRegisterBuffers_hook("
                     "int32_t handle, int32_t startIndex,\n"
                     " void *const *addresses"):]
hook = hook[:hook.index("static int open_pad(void)")]
assert "pne_display_registration_valid(" in hook
assert "pne_display_registration_format(" in hook
assert "disp_store(" in hook
# Bubble write defaults off; runtime authorization only via
# bubble gate evidence after toggle (no flip thread at load).
assert "#define PNE_NR_CPU_DISPLAY_WRITE_ENABLED 0" in bridge
assert "pne_bubble_gate_ready" in src
assert "ensure_flip_thread();" in src
assert "flip_event_thread, NULL" not in load
unload = src[src.index("plugin_unload("):]
assert "remove_hooks();" in unload
assert "scePthreadJoin(g_input_thread" in unload
# Load crash 3347cc0: BubbleBlitCache writes array is
# ~778 KiB; assigning a value-initialized temporary in
# pne_nr_runtime_reset put it on plugin_load's stack.
bridge_cpp = (root / "nr_runtime_bridge.cpp").read_text()
assert "= BubbleBlitCache{}" not in bridge_cpp
assert "plugin_load done" in load
# Freeze 0035cc2: 147 MB DLSZIKA hash at load competed with
# title entry loading. Export thread must wake deferred.
assert "export_verify wake reason=" in src
assert "fallback_45s" in src
assert "sceKernelUsleep(5000)" in src
assert "plugin_load step=runtime_reset_done" in load
print("plugin load registration contract PASS")
