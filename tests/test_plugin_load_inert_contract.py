#!/usr/bin/env python3
"""Contract: plugin_load captures registration, nothing else.

Device 2026-12-10: flip identity 90/90 but disp_num=0 --
lazy hooks missed sceVideoOutRegisterBuffers, so the
registration-only hook installs at load. Everything else
stays deferred: no submit/flip detour, no config IO, no
.sb prepare, and the input thread is not even created for
20 s (flicker A/B; only a sleeping delay thread runs).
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
                  "pne_nr_runtime_prepare()",
                  "input_thread, NULL"):
    assert forbidden not in load, f"plugin_load must not do {forbidden}"
# Input thread creation deferred behind the delay thread.
assert "input_delay_thread, NULL" in load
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
# Bubble stays gated until registration + scanout proven.
assert "#define PNE_NR_CPU_DISPLAY_WRITE_ENABLED 0" in bridge
unload = src[src.index("plugin_unload("):]
assert "remove_hooks();" in unload
# Delay thread joined before the input-thread flag is read.
assert unload.index("scePthreadJoin(g_delay_thread") < \
    unload.index("scePthreadJoin(g_input_thread")
print("plugin load registration contract PASS")
