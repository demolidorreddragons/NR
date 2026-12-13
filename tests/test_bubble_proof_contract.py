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
draw = flip.index("pne_nr_runtime_draw_bubble(")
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
assert "if (!ready || !pixels_proven_this_gen)" in flip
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
draw_fn = bridge[bridge.index("uint32_t pne_nr_runtime_draw_bubble("):]
draw_fn = draw_fn[:draw_fn.index("PneNrOverlayDiag")]
assert draw_fn.count("return finish(") >= 6
assert "return 0;" not in draw_fn
# t0 taken before the state lock (lock wait counted).
assert draw_fn.index("draw_t0") < draw_fn.index("StateLock lock;")

print("bubble proof contract PASS")
