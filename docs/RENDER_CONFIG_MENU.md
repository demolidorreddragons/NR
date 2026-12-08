# NR configuration menu (per game)

Host contract: `platform/ps4/gcn8/host/render_config_menu.h`.
No PS4 UI/input/filesystem ABI is claimed; a future device
layer maps input to abstract menu actions, renders menu and
overlay state, supplies an opaque title key observed on the
console, and persists the serialized store where qualified.
The on/off shortcut remains D-pad Right + Options (plain
press, `neural_toggle.h`); the menu only sets intensity and
features. Menu open, toggle OFF, 1x or invalid config all
fail closed to a plain flip. Saving a change flushes the
temporal cache.

## Per-title settings (saved in the profile store)

- **Render multiplier 1x–10x** (default 1x = no amplification).
  Caps scheduler scale (2→x2, 3–4→x4, 5–8→x8, 9–10→x16) and
  multiplies calibrated per-unit cost by ceil(m²/4), so it
  enters the flip-deadline budget directly.
- **Mode Desempenho / Equilibrado / Qualidade**: Desempenho
  caps scale at x4, spends 60% of tile budget, doubles
  deadline reserve, min importance 0.15; Equilibrado neutral
  (0.05); Qualidade halves reserve, 0.02.
- **FPS target 30 / 60 / unlocked** with frame pacing: sets
  the frame-time target for metrics, the FPS counter and
  dynamic resolution. Unlocked removes the pacing cap; the
  flip deadline still applies.
- **Dynamic resolution**: a deadline miss, frame time over
  target, saturated budget or missing timing steps the
  effective multiplier down immediately (floor 1x); 60
  comfortable frames step it back up toward the saved value.
- **Temporal cache strength 0–100**: max cache age
  0–16 frames (0 disables reuse, 50 = 8).
- **Tile budget 10–100%**: share of the base scheduler budget.
- **Post-SR sharpness 0–100**: strength for the future pass,
  charged +0.5% per point in planning cost.
- **Image enhancement** (general quality enhancement —
  cleaner/vivid colours, contrast, detail — preserving the
  game's atmosphere; it does not remove the game's fog):
  light veil reduction, vibrance (saturation gain with
  skin/HUD protection factors), clarity (local contrast),
  deep blacks, colour temperature −100..+100. Preset
  **"Realce de imagem"**: veil 25, vibrance 35, clarity 40,
  deep blacks 25, temperature 0. Intensities add planning
  cost, so they compete for the same deadline budget.
- **FPS/frametime counter**: a small round badge ("bolinha")
  fixed in the top-left corner whenever enabled (margin 16‰,
  diameter 72‰ of frame height; smoothed FPS and frame time
  vs target; stays pinned even before valid timing, reading
  0). Rasterizing it is device work.
- **Frame prediction**: gates next-frame tile precompute
  (`adaptive_sr_prediction.h`); precompute gets at most half
  the effective budget scaled by confidence, reserving the
  rest for reconciliation/correction. Scene cut or zero
  confidence disables it.

Persistence is versioned text (V3; V1/V2 still parse with
defaults). Corrupt data clears to defaults and enables
nothing.
