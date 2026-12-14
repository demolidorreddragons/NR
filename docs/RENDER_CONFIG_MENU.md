# NR configuration menu (per game)

Host contract: `platform/ps4/gcn8/host/render_config_menu.h`.
No PS4 UI/input/filesystem ABI is claimed; a future device
layer maps input to abstract menu actions, renders menu and
overlay state, supplies an opaque title key observed on the
console, and persists the serialized store where qualified.
The on/off shortcut remains D-pad Up + Cross (X) (plain
press, `neural_toggle.h`); the menu only sets intensity and
features. Menu open, toggle OFF, 1x or invalid config all
fail closed to a plain flip. Saving a change flushes the
temporal cache.

## Per-title settings (saved in the profile store)

- **Universal default profile**: a title with no saved
  configuration starts Equilibrado with a 4x multiplier
  ceiling + dynamic resolution, Frame Generator Auto,
  prediction on and the FPS+temperature bubble on, so
  rendering starts in a default mode that serves any game.
  Activation is still the toggle plus the external device
  gates; unknown/corrupt config resolves to plain flip.
- **Render multiplier 1x–10x = neural relevance scale**
  (Deniz spec): 1x already applies the neural pass with
  strong relevance — weight 1:1 against the base image at
  native scale; 2x doubles the relevance (2:1), and so on
  to 10x (10:1). Blend: `out=(base+m*neural)/(1+m)`
  (neural share 500‰ at 1x, 667‰ at 2x, 909‰ at 10x).
  It also caps scheduler scale (1→x1, 2→x2, 3–4→x4,
  5–8→x8, 9–10→x16) and multiplies calibrated per-unit
  cost by ceil(m²/4), entering the flip-deadline budget.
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
  0). The bubble also shows temperature next to the FPS when
  enabled and a valid caller-supplied sample exists ("--"
  when unknown, red at/above the per-title alert threshold,
  default 85 C; no sensor is assumed). Personalization:
  10 selectable styles -- deep lens (transparent glass,
  magnifying-lens look; the app default), inclined font,
  neon cyan, sunset, frosted glass, double ring, green
  dashed, purple/pink, light amber, strong frame -- and
  10 selectable sizes (50/65/80/90/100/115/130/150/175/
  200% of the default diameter; default 100% = 72 permille
  = 7.2% of screen height, smallest 3.6%, largest 14.4%).
  Style and size persist per title; the host raster draws
  each style/size into RGBA8 staging (the lens is staging
  alpha/highlight only, no frame readback assumed).
  Rasterizing/blitting it into the title frame is device
  work.
- **Frame prediction**: gates next-frame tile precompute
  (`adaptive_sr_prediction.h`); precompute gets at most half
  the effective budget scaled by confidence, reserving the
  rest for reconciliation/correction. Scene cut or zero
  confidence disables it.

- **Frame Generator** (`frame_generator.h`): Off / 2x / Auto.
  Estimates motion from frame metadata history only (no game
  motion vectors/depth -- unlike in-game FG inside the
  game) and decides whether one interpolated frame may be
  inserted midway (30 real -> 60 presented). Fail-closed on
  toggle OFF, menu open, invalid frame pair, geometry change,
  scene cut, low confidence, too-fast motion, unstable
  pacing, uncalibrated cost, deadline overflow or
  temperature at/above the alert threshold. Auto is stricter
  (higher confidence floor, pacing evidence, 30-frame
  warm-up streak). This contract decides and budgets; pixel
  synthesis is future device work behind the qualified
  framebuffer adapter.

- **Menu themes (Temas)**: the **THEMES** row opens a
  submenu listing the 10 menu-panel themes in Deniz's exact
  order -- 1 **Apple Glass** (light frosted, Apple blue),
  2 **PS5 Clean** (white, PS blue), 3 **Neon Jelly**
  (purple, pink neon), 4 **Carbon Pro** (the app default:
  dark carbon-weave panel, graphite selection, teal accent),
  5 **Aurora** (deep green), 6 **Minimal White** (white,
  black), 7 **Cyber HUD** (black, cyan), 8 **Sunset** (warm
  orange), 9 **Deep Lens** (deep blue glass) and
  10 **GoldHEN Dark** (black, gold). Up/down previews the
  theme live, confirm saves it, back discards the preview.
  The theme persists in the config profile (the menu app's
  universal profile, so it survives launches; the in-game
  menu follows the title's saved theme). Reset returns to
  Carbon Pro. A theme-only save does not flush the temporal
  cache.

Persistence is versioned text (V8; V1-V7 still parse, absent
fields taking the universal default -- deep lens before V5,
default bubble size before V6, Carbon Pro before V7; a V7
theme value migrates to the nearest theme above, so the old
Carbon Pro default stays Carbon Pro).
Corrupt data (including an out-of-range bubble style/size/
theme) clears the store and enables nothing by itself.
