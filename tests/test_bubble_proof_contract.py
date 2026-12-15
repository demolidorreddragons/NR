#!/usr/bin/env python3
"""Contract: simple-bubble proof lines reachable in normal path.

Audit 2026-12-12: overlay_diag was only called from
record_flip_for_overlay, which the normal display-write-gated
submit hook never reaches (passthrough branch), so the flip
thread never logged it; bubble_drawn was one-shot for the
life of the load; the pixels probe and one-time klog lines
ran ahead of the bubble draw inside the scanout window; the
staging clear touched the full 512-wide strip instead of the
bubble box. These are source-order contracts for main.c /
the bridge, which have no host executable; the behavioral
half (draw_us on every return, partial write = failure) is
in tests/test_nr_runtime_bridge.cpp.
"""
import pathlib

root = pathlib.Path("platform/ps4/goldhen/plugin")
src = (root / "main.c").read_text()
bridge = (root / "nr_runtime_bridge.cpp").read_text()

flip = src[src.index("static void *flip_event_thread"):]
flip = flip[:flip.index("static void ensure_flip_thread")]

# overlay_diag from the flip thread, both branches, after draw.
assert flip.count("log_overlay_diag(st_result") == 2
draw = flip.index("pne_nr_runtime_draw_overlay(")
assert flip.index("log_overlay_diag(st_result", draw) > draw

# bubble_drawn re-logs per generation / throttled, with
# delay+cost, and resets on toggle-off/gate-loss/registration.
assert "bubble_drawn_logged_generation" in flip
assert "bubble_drawn_since_log" in flip
assert "draw_delay_us=%u draw_us=%u/%u" in flip
# bubble_drawn proves the readable size reached the screen:
# diameter+frame height in the line, sourced from the
# bridge diag geometry, not recomputed in main.c.
assert "diameter_px=%u frame_height_px=%u" in flip
assert "d.bubble_diameter_px" in flip
assert "diag_bubble_diameter_px = d;" in bridge
assert "out.bubble_diameter_px" in bridge
assert flip.count("bubble_drawn_logged_generation = 0;") >= 3
assert "bubble_drawn_logged = 1" not in src

# Draw before heavy work: pixels probe defers until after the
# draw once proven this generation; before the draw only
# while unproven (pristine checksum) or gate not ready.
assert "pixels_proven_this_gen" in flip
assert "(!ready || !pixels_proven_this_gen)" in flip
assert "!menu_open_flip" in flip  # menu open defers pixels
assert flip.index("run_pixels_probe(", draw) > draw
# Export re-log and gate-ready line after the draw on ready
# flips (still logged on !ready flips).
assert flip.index("log_export_status_once();", draw) > draw
assert "bubble_gate ready" in flip[draw:]

# Bridge: clear only the bubble box, expected-count partial
# detection, draw_us stamped via finish() on every return.
assert "kBubbleStagingWidth * extent" not in bridge
assert "g_bubble_expected_written" in bridge
assert "PNE_NR_REASON_DRAW_PARTIAL" in bridge
draw_fn = bridge[bridge.index("uint32_t draw_overlay_impl("):]
draw_fn = draw_fn[:draw_fn.index("uint32_t pne_nr_runtime_draw_overlay(")]
# 0.25: bubble first/decoupled, prebuild off flip thread,
# split timing in diag, menu refused whole on budget.
assert "pne_nr_runtime_overlay_prebuild(" in bridge
assert "bubble_us" in bridge and "menu_blocker" in bridge
assert "temperature_sensor=unqualified" in src
assert "skipped_stale" in src and "queue_depth" in src

# 0.26 crash contracts: opt-in default off, no SubmitDone
# call from the hook, cache trylock skip, join before
# remove_hooks, RELRO-only pad GOT.
assert "g_gpu_display_opt_in = ATOMIC_VAR_INIT(0)" in src
assert "gpu_display_read_opt_in" in src
assert src.count("sceGnmSubmitDone()") == 0
assert "pre_submit" in src
# 0.28: blocking cache lock, no budget/latch/cache_busy
# refusal can zero drawing (device 0.27 written=0 forever).
assert "CacheLock cache_lock(true)" not in draw_fn  # prebuild yields, draw blocks
assert '"cache_busy"' not in bridge
assert "menu_cpu_disabled = true" not in bridge
assert "layout_plan_locked" in bridge
assert "session_epoch" in bridge
unload = src[src.index("plugin_unload(s32"):]
assert unload.index("scePthreadJoin(g_input_thread") < \
    unload.index("remove_hooks();")
assert "pne_got_segment_patchable" in src
assert "pad_got_rollback(attempted" in src
assert "restored != g_pad_got_count" in src

# 0.27 draw contracts: stale age never gates targets,
# inline build on cache miss, first-session whole menu.
assert "ready && !event_stale" not in src
assert "const int32_t target_count = ready" in src
assert "fail-visible fallback" in bridge
budget = (root / "overlay_budget.h").read_text()
assert "menu_uncalibrated_first_session" not in budget
assert "menu_pending_below_2" not in budget
for gone in ("menu_cpu_disabled_session", "bubble_budget_exceeded",
             "menu_budget_exceeded", "menu_deadline_missed",
             "bubble_deadline_missed", "bubble_pending_zero",
             "menu_pending_zero"):
    assert gone not in budget, gone

print("bubble proof contract PASS")
