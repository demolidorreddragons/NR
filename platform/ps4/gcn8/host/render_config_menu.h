#ifndef PNE_GCN8_RENDER_CONFIG_MENU_H
#define PNE_GCN8_RENDER_CONFIG_MENU_H

#include <cstddef>
#include <cstdint>

#include "frame_generator.h"
#include "framebuffer_adapter.h"
#include "neural_toggle.h"

namespace pne::gcn8 {

// Host-side contract for the in-app NR configuration menu
// requested by Deniz: per-game settings saved per title
// (docs/RENDER_CONFIG_MENU.md) -- render multiplier/intensity
// 1x..10x, Desempenho/Equilibrado/Qualidade mode, FPS target
// with frame pacing, adaptive dynamic resolution, temporal
// cache strength, tile budget, post-SR sharpness, FPS/frametime
// counter and next-frame prediction precompute. Every setting
// is wired to the scheduler/framebuffer/prediction contracts;
// none is decorative.
//
// This is deliberately NOT a PS4 UI/input/filesystem ABI: no
// pad codes, overlay drawing calls or paths cross this seam. A
// future device layer maps physical input to the abstract menu
// actions, renders menu/overlay state, supplies an opaque
// nonzero title key observed on the console, and persists the
// serialized store where the app is qualified to write. The
// neural on/off shortcut stays the separate toggle contract
// (D-pad Up + Cross (X), a plain press; neural_toggle.h).
//
// Fail-closed semantics:
// - Multiplier = neural relevance weight vs the base image
//   (Deniz spec): 1x already applies neural with strong
//   relevance (weight 1:1 vs base), 2x doubles that relevance
//   (2:1), ..., 10x is 10:1. Blend: out=(base+m*neural)/(1+m).
// - A title with no saved configuration starts from the
//   universal default profile (universal_default_render_
//   config): Equilibrado, 4x ceiling with dynamic resolution,
//   Frame Generator Auto, FPS+temperature bubble on. It only
//   takes effect through the toggle + external gates; menu
//   open / toggle OFF / uncalibrated cost stay plain flip.
// - Unknown title key, insane store or a corrupt saved entry
//   resolve to the plain fail-closed profile (1x, everything
//   off): corrupt config never enables anything.
// - 2x..10x cap scheduler scale (2->x2, 3-4->x4, 5-8->x8,
//   9-10->x16, the existing chained scales) and multiply the
//   calibrated per-unit cost (ceil(m^2/4)), so higher intensity
//   shrinks what fits before the flip deadline. It is a
//   ceiling, not a per-tile promise; budget/deadline still
//   downgrade/skip, uncalibrated cost still fails closed.
// - Menu open, toggle OFF, effects OFF, invalid config: plain
// flip (the FPS bubble keeps working with effects OFF).
// - Saving a changed setting requests a temporal-cache flush.

inline constexpr std::uint8_t kRenderMultiplierMin = 1;
inline constexpr std::uint8_t kRenderMultiplierMax = 10;
inline constexpr std::uint8_t kRenderMultiplierDefault = 1;
// Universal default ceiling for a title with no saved profile:
// a ceiling, not a promise -- dynamic resolution steps it down
// on the first bad frame and budget/deadline still apply.
inline constexpr std::uint8_t kUniversalDefaultMultiplier = 4;
inline constexpr std::uint8_t kTemperatureAlertMinC = 60;
inline constexpr std::uint8_t kTemperatureAlertMaxC = 100;
inline constexpr std::uint8_t kTemperatureAlertDefaultC = 85;
inline constexpr std::size_t kMaxTitleRenderConfigs = 64;
// Title key of the saved Default profile (the tray app's
// Default tab): every title without its own saved profile
// inherits it; absent, the universal default below applies.
inline constexpr std::uint64_t kUniversalTitleKey = 1;

// Per-game persistence is keyed by the game's title id
// ("CUSA12345": 4 letters + 5 digits), packed base-36 into
// the opaque title_key so the store format is unchanged and
// the id round-trips for display in the Per-game tab. Keys
// outside the packed range (legacy/opaque) do not decode.
bool title_key_from_title_id(const char* title_id,
                             std::uint64_t* key_out) noexcept;
bool title_id_from_title_key(std::uint64_t title_key,
                             char* out,
                             std::size_t capacity) noexcept;

enum class RenderMode : std::uint8_t {
    performance,  // Desempenho: framerate first
    balanced,     // Equilibrado
    quality,      // Qualidade
};

// Menu app themes ("Temas"): 10 selectable palettes for the
// configuration menu panel, in the exact order chosen by
// Deniz: 1 Apple Glass, 2 PS5 Clean, 3 Neon Jelly,
// 4 Carbon Pro, 5 Aurora, 6 Minimal White (the default),
// 7 Cyber HUD, 8 Sunset, 9 Deep Lens, 10 GoldHEN Dark.
// The THEMES row opens a submenu listing all ten in this
// order with live preview. Values are persisted (config
// V10; any pre-V10 saved theme migrates once to Minimal
// White, other settings preserved -- see
// render_config_menu.cpp); do not renumber.
enum class MenuTheme : std::uint8_t {
    apple_glass = 0,    // 1 Apple Glass (light frosted)
    ps5_clean = 1,      // 2 PS5 Clean (white/blue)
    neon_jelly = 2,     // 3 Neon Jelly (purple/pink neon)
    carbon_pro = 3,     // 4 Carbon Pro
    aurora = 4,         // 5 Aurora (deep green/teal)
    minimal_white = 5,  // 6 Minimal White (default)
    cyber_hud = 6,      // 7 Cyber HUD (black/cyan)
    sunset = 7,         // 8 Sunset (warm orange)
    deep_lens = 8,      // 9 Deep Lens (deep blue glass)
    goldhen_dark = 9,   // 10 GoldHEN Dark (black/gold)
    count = 10,
};

enum class FpsTarget : std::uint8_t {
    fps30,
    fps60,
    unlocked,  // no pacing cap; flip deadline still applies
};

// FPS+temperature bubble ("bolinha") personalization styles
// chosen by Deniz. deep_lens is the app default: transparent
// glass with a magnifying-lens look. inclined keeps that lens
// with a strongly slanted font. The remaining eight are free
// styles. Values are persisted; do not renumber.
enum class BubbleStyle : std::uint8_t {
    deep_lens = 0,     // default: transparent deep lens
    inclined = 1,      // deep lens, strongly inclined font
    neon_cyan = 2,
    sunset = 3,
    frosted_glass = 4,
    double_ring = 5,
    green_dashed = 6,
    purple_pink = 7,
    light_amber = 8,
    strong_frame = 9,
    // Simple solid badge (Deniz, 2026-12-12): opaque dark
    // circle, white rim/text, no lens/glass effect. The
    // device draw path forces this style at the default
    // size (the smallest size's numbers were illegible on
    // device); the sorted blit into queued pending buffers
    // is what stops tearing/deforming against scanout.
    simple = 10,
    count = 11,
};

// Bubble size: 10 selectable scales of the default diameter
// (72 permille = 7.2% of frame height). Index 4 = 100% =
// current/default size (7.2% of screen height); smallest
// 50% = 3.6%, largest 200% = 14.4% of screen height.
inline constexpr std::uint8_t kBubbleSizePercents[10] = {
    50, 65, 80, 90, 100, 115, 130, 150, 175, 200};
inline constexpr std::uint8_t kBubbleSizeCount = 10;
inline constexpr std::uint8_t kBubbleSizeDefaultIndex = 4;
inline constexpr std::uint32_t kBubbleDiameterDefaultPermille = 72;
// 0 for an invalid index.
std::uint8_t bubble_size_percent(std::uint8_t index) noexcept;
std::uint32_t bubble_diameter_permille(std::uint8_t index) noexcept;

// Frame-time target for pacing/metrics; 0 when unlocked.
std::uint32_t fps_target_frame_time_us(FpsTarget target) noexcept;

bool render_multiplier_valid(std::uint8_t multiplier) noexcept;
SrScale render_multiplier_max_scale(std::uint8_t multiplier) noexcept;
// ceil(m^2/4); 1 for 1x (neural work at native scale),
// 0 only for invalid.
std::uint32_t render_multiplier_cost_factor(
    std::uint8_t multiplier) noexcept;
// Neural relevance weight vs base image: exactly the
// multiplier (1x=1, 2x=2, ...); 0 for invalid.
std::uint32_t render_multiplier_relevance_weight(
    std::uint8_t multiplier) noexcept;
// Blend shares in permille: neural=m/(1+m), base=1/(1+m).
// 1x -> 500/500, 2x -> 667/333, 10x -> 909/91; 0 invalid.
std::uint32_t render_multiplier_neural_blend_permille(
    std::uint8_t multiplier) noexcept;
std::uint32_t render_multiplier_base_blend_permille(
    std::uint8_t multiplier) noexcept;
// out=(base+m*neural)/(1+m) per channel, clamped 0..255.
// Invalid multiplier returns base unchanged (fail-closed).
std::uint8_t render_multiplier_blend_channel(
    std::uint8_t base, std::uint8_t neural,
    std::uint8_t multiplier) noexcept;

// One saved per-title configuration. title_key is opaque and
// caller-observed (0 = unknown, never stored). Percentages are
// 0..100 (tile budget 10..100 in the menu).
// Field defaults ARE the universal default profile (see
// universal_default_render_config); the plain fail-closed
// profile is built explicitly where config cannot be trusted.
struct TitleRenderConfig {
    std::uint64_t title_key = 0;
    std::uint8_t multiplier = kUniversalDefaultMultiplier;
    RenderMode mode = RenderMode::balanced;
    FpsTarget fps_target = FpsTarget::fps60;
    // Lower the effective multiplier when deadline/pacing
    // tightens; recover slowly when headroom returns.
    bool dynamic_resolution = true;
    // Temporal cache strength: maps to max cache age
    // (0 = reuse disabled, 50 = 8 frames, 100 = 16 frames).
    std::uint8_t temporal_strength = 50;
    // Share of the base tile budget this title may spend.
    std::uint8_t tile_budget_percent = 100;
    // Post-SR sharpness strength; charged as extra per-unit
    // cost in planning (the pass itself is future device work).
    std::uint8_t sharpness = 50;
    // Image enhancement (post-SR pass, per title; 0 = off):
    // a general quality enhancement -- cleaner/vivid colours,
    // contrast and detail -- preserving the game's atmosphere.
    // veil_reduction only lifts the washed-out veil lightly;
    // it does NOT remove the game's fog/atmosphere.
    // Temperature is -100 (cool) .. +100 (warm).
    std::uint8_t veil_reduction = 0;
    std::uint8_t vibrance = 0;
    std::uint8_t clarity = 0;
    std::uint8_t deep_blacks = 0;
    std::int8_t color_temperature = 0;
    bool fps_counter = true;
    // Precompute predicted next-frame tiles (prediction
    // contract); correction budget is always reserved.
    bool frame_prediction = true;
    // Frame Generator (frame_generator.h): Off / 2x / Auto.
    // Universal default is Auto (generates only while every
    // safety gate is strong; otherwise plain flip).
    FrameGeneratorMode frame_generator = FrameGeneratorMode::automatic;
    // Show temperature next to FPS in the bubble when a valid
    // caller-supplied sample exists ("--" when unknown).
    bool temperature_display = true;
    // Alert/block threshold in whole degrees C (60..100):
    // bubble flags at/above it, Frame Generator blocks there.
    std::uint8_t temperature_alert_c = kTemperatureAlertDefaultC;
    // Bubble personalization; universal default is the deep
    // lens style Deniz chose.
    BubbleStyle bubble_style = BubbleStyle::deep_lens;
    std::uint8_t bubble_size_index = kBubbleSizeDefaultIndex;
    // Menu panel theme; universal default is Minimal White
    // (Deniz order 2026-12-13).
    // Persisted with the profile, so the menu app (universal
    // title key) keeps the chosen theme across launches and
    // the in-game menu follows the title's saved theme.
    MenuTheme menu_theme = MenuTheme::minimal_white;
    // Master effects switch (Deniz spec 2026-12-13): OFF
    // disables every effect pass (enhance/neural/FG) while
    // the menu and FPS bubble keep working.
    bool effects_enabled = true;
};

// Universal default profile for any game (Deniz: rendering
// starts in a default mode that serves every title; the app
// only exposes this configuration menu, activation is the
// toggle). Equilibrado, 4x ceiling + dynamic resolution,
// Frame Generator Auto, prediction on, FPS+temperature
// bubble on, no image enhancement. Still gated by toggle,
// menu openness, calibration and the external device gates.
TitleRenderConfig universal_default_render_config(
    std::uint64_t title_key) noexcept;

bool title_render_config_valid(const TitleRenderConfig& config) noexcept;

struct RenderConfigStore {
    TitleRenderConfig entries[kMaxTitleRenderConfigs];
    std::size_t count = 0;
};

// Saved config; when absent, the saved Default profile
// (kUniversalTitleKey) retargeted to this title, else the
// universal default; plain fail-closed profile (1x, all
// off) when unknown/corrupt (a corrupt Default entry also
// fails closed instead of silently enabling the universal).
TitleRenderConfig render_config_for_title(
    const RenderConfigStore* store, std::uint64_t title_key) noexcept;

// Insert/update. False (unchanged) on invalid config/store or
// full store with a new title. `changed` = the effective
// profile moved vs what was in effect before (saved entry,
// inherited Default, or universal default).
bool render_config_set(RenderConfigStore* store,
                       const TitleRenderConfig& config,
                       bool* changed = nullptr) noexcept;
// Multiplier-only update, preserving the title's other settings.
bool render_config_set(RenderConfigStore* store,
                       std::uint64_t title_key,
                       std::uint8_t multiplier,
                       bool* changed = nullptr) noexcept;
bool render_config_reset(RenderConfigStore* store,
                         std::uint64_t title_key,
                         bool* changed = nullptr) noexcept;

// Persistence as caller-owned versioned text (V10; V1-V9
// text still parses, absent fields taking the universal
// default, and any pre-V10 saved theme migrating once to
// Minimal White with every other setting preserved; a V10
// save keeps whatever theme was picked after migration).
// Serialize returns bytes needed incl. NUL; too-small
// buffer writes only an empty string. Deserialize clears to
// defaults and returns false on any malformed/duplicate/
// invalid content: corrupt config never enables anything.
std::size_t render_config_store_serialize(
    const RenderConfigStore* store, char* out,
    std::size_t capacity) noexcept;
bool render_config_store_deserialize(RenderConfigStore* store,
                                     const char* text,
                                     std::size_t length) noexcept;

// --- Menu model (abstract navigation/selection only) ---

enum class RenderMenuRow : std::uint8_t {
    effects,
    multiplier,
    mode,
    fps_target,
    dynamic_resolution,
    temporal_strength,
    tile_budget,
    sharpness,
    veil_reduction,
    vibrance,
    clarity,
    deep_blacks,
    color_temperature,
    image_enhance_preset,  // confirm applies + saves the preset
    fps_counter,
    frame_prediction,
    frame_generator,
    temperature_display,
    temperature_alert,
    bubble_style,
    bubble_size,
    themes,  // confirm opens the Themes submenu (10 themes)
    reset_default,
    close,
    count
};

enum class RenderMenuAction : std::uint8_t {
    none, up, down, left, right, confirm, back,
    // Tray-app tabs (L1/R1); appended so the in-game pad
    // mapping (1..6) never renumbers. Ignored in game.
    tab_prev, tab_next
};

// Tray-app tabs (Deniz): Default edits the profile every
// game inherits; Per-game lists/creates one customized
// profile per title id. The in-game menu stays single-
// profile (tabs_enabled=false) with identical behavior.
enum class RenderMenuTab : std::uint8_t {
    default_profile,
    per_game,
};

struct RenderMenuState {
    bool open = false;
    std::uint64_t title_key = 0;
    RenderMenuRow row = RenderMenuRow::multiplier;
    TitleRenderConfig pending;  // edits, unsaved until confirm
    TitleRenderConfig saved;
    // Themes submenu: while open, up/down (or left/right)
    // move theme_cursor and preview it in pending.menu_theme;
    // confirm saves the theme and returns to the main menu,
    // back returns restoring the saved theme.
    bool themes_open = false;
    // Matches the Minimal White default in pending/saved.
    std::uint8_t theme_cursor =
        static_cast<std::uint8_t>(MenuTheme::minimal_white);
    // Tray-app tabs (render_menu_open_tabs only). Per-game
    // tab first shows the saved per-title profiles plus a
    // "+ NEW GAME" entry (cursor == per_game_count) opening
    // the title-id editor; confirming a profile (or creating
    // one, seeded from the Default profile and persisted at
    // once) edits it with the same rows as Default. Back
    // from a per-game profile returns to the list, back
    // from the list/editor returns to the Default tab;
    // switching tabs discards unsaved pending edits.
    bool tabs_enabled = false;
    RenderMenuTab tab = RenderMenuTab::default_profile;
    bool per_game_list_open = false;
    std::uint64_t per_game_keys[kMaxTitleRenderConfigs] = {};
    std::uint8_t per_game_count = 0;
    std::uint8_t per_game_cursor = 0;
    bool title_editor_open = false;
    char title_editor[10] = "CUSA00000";
    std::uint8_t title_editor_cursor = 0;
};

struct RenderMenuVerdict {
    bool open = false;
    bool saved = false;               // a save landed now
    bool flush_temporal_cache = false;
    bool plain_flip = false;          // true while menu open
    TitleRenderConfig pending;
    TitleRenderConfig saved_config;
};

// Human-readable value of one menu row for the pending
// config ("4x", "Balanced", "Unlocked", "On", "50%", "+10",
// "85C", "Deep Lens", "100%", "Apply", "Default", "Exit"),
// mixed case like the reference card.
// The raster draws this next to the label: a bare percent bar
// cannot tell Desempenho from Equilibrado or Off from Auto.
// Invalid enum values read "Invalid", never a guessed name.
// Returns false (empty out) on a null/too-small buffer.
bool render_menu_row_value_text(const TitleRenderConfig& config,
                                RenderMenuRow row, char* out,
                                std::size_t capacity) noexcept;

bool render_menu_open(RenderMenuState* state,
                      const RenderConfigStore* store,
                      std::uint64_t title_key) noexcept;
// Tray app: opens on the Default tab with Per-game beside
// it (L1/R1), same panel as the in-game menu.
bool render_menu_open_tabs(RenderMenuState* state,
                           const RenderConfigStore* store) noexcept;
// Up/down wrap between rows; left/right adjust the pending
// value on the row (multiplier 1..10 clamp, mode/FPS cycle,
// booleans toggle, strengths/budget step 10 clamp); confirm
// saves pending (any setting row), opens the Themes submenu
// (themes row), resets (reset row: entry removed, title
// inherits the Default profile or the universal default)
// or closes discarding edits (close row);
// back closes discarding edits. In the Themes submenu,
// up/down/left/right preview themes, confirm saves the
// chosen theme (cosmetic: no temporal-cache flush for a
// theme-only change) and back discards the preview. Closed
// menu: no-op. Failed save keeps the menu (or submenu) open
// with saved=false.
RenderMenuVerdict render_menu_update(RenderMenuState* state,
                                     RenderConfigStore* store,
                                     RenderMenuAction action) noexcept;

// "Realce de imagem" preset: veil reduction 25 (light, keeps
// atmosphere), vibrance 35, clarity 40, deep blacks 25,
// temperature 0. General quality enhancement, not fog removal.
// Applied to the enhance fields only; other settings preserved.
void apply_image_enhance_preset(TitleRenderConfig* config) noexcept;

// Derived post-SR image-enhance parameters for the future
// device pass (no shader ABI claimed). Vibrance carries
// skin/HUD protection factors so saturation gains are damped
// on skin tones and HUD elements instead of clipping them.
struct ImageEnhanceSettings {
    bool enabled = false;
    std::uint8_t veil_reduction = 0;
    std::uint8_t vibrance = 0;
    std::uint8_t clarity = 0;
    std::uint8_t deep_blacks = 0;
    std::int8_t color_temperature = 0;
    float saturation_gain = 1.0f;    // 1 + 0.6 * vibrance/100
    float skin_protection = 0.0f;    // 0.7 when vibrance > 0
    float hud_protection = 0.0f;     // 0.8 when vibrance > 0
    std::int32_t temperature_shift_k = 0;  // temperature * 20 K
    // Extra planning cost, percent of per-unit cost.
    std::uint32_t cost_percent = 0;
};

ImageEnhanceSettings image_enhance_settings(
    const TitleRenderConfig& config) noexcept;

// --- Dynamic resolution (adaptive multiplier) ---

struct DynamicResolutionState {
    std::uint8_t current_multiplier = kRenderMultiplierDefault;
    std::uint32_t good_streak = 0;
};

struct DynamicResolutionVerdict {
    std::uint8_t effective_multiplier = kRenderMultiplierDefault;
    bool changed = false;
    bool flush_temporal_cache = false;
    bool within_pacing_target = false;
};

void dynamic_resolution_init(DynamicResolutionState* state,
                             const TitleRenderConfig& config) noexcept;
// One observed frame. Bad frame (deadline missed, frame time
// over the FPS target, budget saturated, or no timing
// evidence) steps the effective multiplier down at once
// (floor 1x); 60 consecutive comfortable frames step it back
// up toward the saved multiplier. Disabled dynamic resolution
// pins the effective multiplier to the saved one.
DynamicResolutionVerdict dynamic_resolution_update(
    DynamicResolutionState* state, const TitleRenderConfig& config,
    std::uint32_t frame_time_us, bool deadline_missed,
    bool budget_saturated) noexcept;

// --- FPS / frametime counter overlay model ---

struct FpsCounterState {
    std::uint32_t ema_frame_time_us = 0;
    std::uint64_t frames = 0;
};

// Fixed presentation: a small round badge ("bolinha") pinned
// to the top-left corner whenever the counter is enabled.
// Geometry is resolution-independent (permille of frame
// height); the device layer only rasterizes this model.
enum class FpsOverlayShape : std::uint8_t { circle };
enum class FpsOverlayAnchor : std::uint8_t { top_left };
inline constexpr std::uint32_t kFpsOverlayMarginPermille = 16;
inline constexpr std::uint32_t kFpsOverlayDiameterPermille =
    kBubbleDiameterDefaultPermille;

struct FpsOverlay {
    bool visible = false;
    FpsOverlayShape shape = FpsOverlayShape::circle;
    FpsOverlayAnchor anchor = FpsOverlayAnchor::top_left;
    std::uint32_t margin_permille = kFpsOverlayMarginPermille;
    std::uint32_t diameter_permille = kFpsOverlayDiameterPermille;
    std::uint32_t fps_x10 = 0;        // smoothed, tenths
    std::uint32_t frame_time_us = 0;  // smoothed (EMA)
    std::uint32_t target_frame_time_us = 0;
    bool within_target = false;
    // Temperature next to the FPS (Deniz): shown only when the
    // title enables it AND the caller supplies a valid sample;
    // otherwise temperature_known=false and the raster draws
    // "--" (never an invented value). Alert at/above the
    // title's temperature_alert_c threshold.
    bool temperature_display = false;
    bool temperature_known = false;
    std::int32_t temperature_c_x10 = 0;
    bool temperature_alert = false;
    BubbleStyle bubble_style = BubbleStyle::deep_lens;
};

// Feed one measured frame time. Hidden unless the title's
// fps_counter setting is on; when on, the badge stays pinned
// top-left even before/without valid timing (fps reads 0).
FpsOverlay fps_counter_update(FpsCounterState* state,
                              const TitleRenderConfig& config,
                              std::uint32_t frame_time_us) noexcept;
// Same, with an optional caller-supplied temperature sample
// (no sensor is assumed; absent/invalid reads as unknown).
FpsOverlay fps_counter_update(FpsCounterState* state,
                              const TitleRenderConfig& config,
                              std::uint32_t frame_time_us,
                              const TemperatureSample& temperature) noexcept;

// --- Effective configuration for the frame path ---

struct EffectiveRenderConfig {
    FbAdapterConfig adapter;
    bool neural_allowed = false;
    bool plain_flip = true;  // skip planning, present input
    std::uint8_t multiplier = kRenderMultiplierDefault;
    SrScale max_scale = SrScale::fallback;
    std::uint32_t cost_factor = 0;
    // Neural relevance vs base (Deniz scale): weight=m,
    // blend permille neural=m/(1+m). Zero when plain flip.
    std::uint32_t neural_relevance_weight = 0;
    std::uint32_t neural_blend_permille = 0;
    std::uint32_t base_blend_permille = 1000;
    std::uint8_t sharpness = 0;       // post-SR pass strength
    ImageEnhanceSettings image_enhance;
    bool prediction_enabled = false;
    bool fps_counter_visible = false;
    std::uint32_t target_frame_time_us = 0;
    // Frame Generator as gated by this resolution: Off
    // whenever plain_flip (toggle OFF / menu open /
    // invalid), else the title's saved mode.
    FrameGeneratorMode frame_generator = FrameGeneratorMode::off;
    bool temperature_display = false;
    BubbleStyle bubble_style = BubbleStyle::deep_lens;
    std::uint8_t bubble_size_index = kBubbleSizeDefaultIndex;
    std::uint32_t bubble_diameter_permille =
        kBubbleDiameterDefaultPermille;
    std::int32_t temperature_alert_c_x10 =
        kTemperatureAlertDefaultCx10;
};

// Frame Generator config for the frame path: mode and
// temperature limit from the effective/title config, cost
// supplied by calibration (0 = uncalibrated = never
// generates, per frame_generator.h).
FrameGeneratorConfig frame_generator_config_for(
    const EffectiveRenderConfig& effective,
    std::uint32_t cost_per_generated_frame_us) noexcept;

// Combine base config + saved title settings + toggle + menu
// openness (+ dynamic-resolution effective multiplier when
// supplied, else the saved multiplier). Mode presets:
// Desempenho caps scale at x4, spends 60% of tile budget,
// doubles deadline reserve, min_importance 0.15; Equilibrado
// is neutral (0.05); Qualidade halves reserve, 0.02. Tile
// budget percent and mode factor scale schedule.budget;
// temporal strength sets max cache age; sharpness adds
// per-unit cost; FPS target sets target_frame_time_us.
// Overflow/zero budget/invalid anything fails closed to plain.
EffectiveRenderConfig resolve_render_config(
    const FbAdapterConfig& base, const TitleRenderConfig& title,
    const NeuralToggleState& toggle, bool menu_open,
    std::uint8_t effective_multiplier) noexcept;
EffectiveRenderConfig resolve_render_config(
    const FbAdapterConfig& base, const TitleRenderConfig& title,
    const NeuralToggleState& toggle, bool menu_open) noexcept;

// --- Next-frame prediction precompute plan ---

struct PredictionPlan {
    bool enabled = false;
    // Scheduler config for precomputing predicted tiles:
    // at most half the effective budget (scaled by confidence),
    // so reconciliation/correction always keeps budget.
    SrScheduleConfig schedule;
};

// Gate + budget for predict_next_frame_tiles precompute.
// Disabled by setting, plain-flip effective config, scene cut
// or zero/invalid confidence: enabled=false, zero budget.
PredictionPlan resolve_prediction_plan(
    const EffectiveRenderConfig& effective,
    const TitleRenderConfig& title, float prediction_confidence,
    bool scene_cut) noexcept;

}  // namespace pne::gcn8

#endif
