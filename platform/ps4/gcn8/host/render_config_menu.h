#ifndef PNE_GCN8_RENDER_CONFIG_MENU_H
#define PNE_GCN8_RENDER_CONFIG_MENU_H

#include <cstddef>
#include <cstdint>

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
// (D-pad Right + Options, a plain press; neural_toggle.h).
//
// Fail-closed semantics:
// - 1x = no amplification (plain flip), also the default for
//   a title with no saved configuration.
// - 2x..10x cap scheduler scale (2->x2, 3-4->x4, 5-8->x8,
//   9-10->x16, the existing chained scales) and multiply the
//   calibrated per-unit cost (ceil(m^2/4)), so higher intensity
//   shrinks what fits before the flip deadline. It is a
//   ceiling, not a per-tile promise; budget/deadline still
//   downgrade/skip, uncalibrated cost still fails closed.
// - Menu open, toggle OFF, invalid config: plain flip.
// - Saving a changed setting requests a temporal-cache flush.

inline constexpr std::uint8_t kRenderMultiplierMin = 1;
inline constexpr std::uint8_t kRenderMultiplierMax = 10;
inline constexpr std::uint8_t kRenderMultiplierDefault = 1;
inline constexpr std::size_t kMaxTitleRenderConfigs = 64;

enum class RenderMode : std::uint8_t {
    performance,  // Desempenho: framerate first
    balanced,     // Equilibrado
    quality,      // Qualidade
};

enum class FpsTarget : std::uint8_t {
    fps30,
    fps60,
    unlocked,  // no pacing cap; flip deadline still applies
};

// Frame-time target for pacing/metrics; 0 when unlocked.
std::uint32_t fps_target_frame_time_us(FpsTarget target) noexcept;

bool render_multiplier_valid(std::uint8_t multiplier) noexcept;
SrScale render_multiplier_max_scale(std::uint8_t multiplier) noexcept;
// ceil(m^2/4); 0 for 1x/invalid (no neural work).
std::uint32_t render_multiplier_cost_factor(
    std::uint8_t multiplier) noexcept;

// One saved per-title configuration. title_key is opaque and
// caller-observed (0 = unknown, never stored). Percentages are
// 0..100 (tile budget 10..100 in the menu).
struct TitleRenderConfig {
    std::uint64_t title_key = 0;
    std::uint8_t multiplier = kRenderMultiplierDefault;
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
    bool fps_counter = false;
    // Precompute predicted next-frame tiles (prediction
    // contract); correction budget is always reserved.
    bool frame_prediction = true;
};

bool title_render_config_valid(const TitleRenderConfig& config) noexcept;

struct RenderConfigStore {
    TitleRenderConfig entries[kMaxTitleRenderConfigs];
    std::size_t count = 0;
};

// Saved config, or defaults (1x) when absent/unknown/corrupt.
TitleRenderConfig render_config_for_title(
    const RenderConfigStore* store, std::uint64_t title_key) noexcept;

// Insert/update. False (unchanged) on invalid config/store or
// full store with a new title. `changed` = saved values moved.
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

// Persistence as caller-owned versioned text (V2; V1
// multiplier-only text still parses with defaults for the
// rest). Serialize returns bytes needed incl. NUL; too-small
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
    reset_default,
    close,
    count
};

enum class RenderMenuAction : std::uint8_t {
    none, up, down, left, right, confirm, back
};

struct RenderMenuState {
    bool open = false;
    std::uint64_t title_key = 0;
    RenderMenuRow row = RenderMenuRow::multiplier;
    TitleRenderConfig pending;  // edits, unsaved until confirm
    TitleRenderConfig saved;
};

struct RenderMenuVerdict {
    bool open = false;
    bool saved = false;               // a save landed now
    bool flush_temporal_cache = false;
    bool plain_flip = false;          // true while menu open
    TitleRenderConfig pending;
    TitleRenderConfig saved_config;
};

bool render_menu_open(RenderMenuState* state,
                      const RenderConfigStore* store,
                      std::uint64_t title_key) noexcept;
// Up/down wrap between rows; left/right adjust the pending
// value on the row (multiplier 1..10 clamp, mode/FPS cycle,
// booleans toggle, strengths/budget step 10 clamp); confirm
// saves pending (any setting row), resets to defaults
// (reset row) or closes discarding edits (close row); back
// closes discarding edits. Closed menu: no-op. Failed save
// keeps the menu open with saved=false.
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
inline constexpr std::uint32_t kFpsOverlayDiameterPermille = 72;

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
};

// Feed one measured frame time. Hidden unless the title's
// fps_counter setting is on; when on, the badge stays pinned
// top-left even before/without valid timing (fps reads 0).
FpsOverlay fps_counter_update(FpsCounterState* state,
                              const TitleRenderConfig& config,
                              std::uint32_t frame_time_us) noexcept;

// --- Effective configuration for the frame path ---

struct EffectiveRenderConfig {
    FbAdapterConfig adapter;
    bool neural_allowed = false;
    bool plain_flip = true;  // skip planning, present input
    std::uint8_t multiplier = kRenderMultiplierDefault;
    SrScale max_scale = SrScale::fallback;
    std::uint32_t cost_factor = 0;
    std::uint8_t sharpness = 0;       // post-SR pass strength
    ImageEnhanceSettings image_enhance;
    bool prediction_enabled = false;
    bool fps_counter_visible = false;
    std::uint32_t target_frame_time_us = 0;
};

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
