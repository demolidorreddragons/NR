// Per-title render config menu: multiplier 1x..10x, mode,
// FPS target/pacing, dynamic resolution, temporal strength,
// tile budget, sharpness, FPS counter, frame prediction.
// Saved per game, wired to scheduler/framebuffer, fail-closed.
#include "framebuffer_adapter.h"
#include "neural_toggle.h"
#include "render_config_menu.h"

#include <cassert>
#include <string>
#include <cstring>

using namespace pne::gcn8;

namespace {

FbAdapterConfig base_config() {
    FbAdapterConfig config;
    config.schedule.budget = 100;
    config.schedule.max_scale = SrScale::x16;
    config.cost_per_budget_unit_us = 100;
    config.deadline_reserve_us = 1000;
    return config;
}

NeuralToggleState toggle_on() {
    NeuralToggleState state;
    state.enabled = true;
    return state;
}

TitleRenderConfig title(std::uint64_t key, std::uint8_t multiplier) {
    TitleRenderConfig config;
    config.title_key = key;
    config.multiplier = multiplier;
    return config;
}

}  // namespace

int main() {
    // Multiplier mapping/cost/relevance, monotonic; 1x is
    // neural at native scale with relevance weight 1.
    assert(render_multiplier_max_scale(1) == SrScale::x1);
    assert(render_multiplier_max_scale(2) == SrScale::x2);
    assert(render_multiplier_max_scale(4) == SrScale::x4);
    assert(render_multiplier_max_scale(8) == SrScale::x8);
    assert(render_multiplier_max_scale(10) == SrScale::x16);
    assert(render_multiplier_max_scale(0) == SrScale::fallback);
    assert(render_multiplier_max_scale(11) == SrScale::fallback);
    assert(render_multiplier_cost_factor(1) == 1);
    assert(render_multiplier_cost_factor(2) == 1);
    assert(render_multiplier_cost_factor(10) == 25);
    // Deniz relevance scale: 1x neural weight 1 vs base,
    // 2x doubles it, ..., 10x is 10:1.
    for (std::uint8_t m = 1; m <= 10; ++m) {
        assert(render_multiplier_relevance_weight(m) == m);
        assert(render_multiplier_neural_blend_permille(m) +
                   render_multiplier_base_blend_permille(m) ==
               1000);
    }
    assert(render_multiplier_neural_blend_permille(1) == 500);
    assert(render_multiplier_neural_blend_permille(2) == 667);
    assert(render_multiplier_neural_blend_permille(10) == 909);
    assert(render_multiplier_relevance_weight(0) == 0);
    assert(render_multiplier_blend_channel(0, 200, 1) == 100);
    assert(render_multiplier_blend_channel(0, 210, 2) == 140);
    assert(render_multiplier_blend_channel(0, 220, 10) == 200);
    assert(render_multiplier_blend_channel(77, 200, 0) == 77);
    for (std::uint8_t m = 2; m < 10; ++m) {
        assert(render_multiplier_cost_factor(m) <=
               render_multiplier_cost_factor(m + 1));
    }
    assert(fps_target_frame_time_us(FpsTarget::fps30) == 33333);
    assert(fps_target_frame_time_us(FpsTarget::fps60) == 16667);
    assert(fps_target_frame_time_us(FpsTarget::unlocked) == 0);

    // Per-title store: universal default, isolation, features.
    RenderConfigStore store;
    const auto universal = render_config_for_title(&store, 42);
    assert(universal.multiplier == kUniversalDefaultMultiplier);
    assert(universal.mode == RenderMode::balanced);
    assert(universal.dynamic_resolution);
    assert(universal.frame_generator ==
           FrameGeneratorMode::automatic);
    assert(universal.fps_counter && universal.temperature_display);
    assert(universal.temperature_alert_c ==
           kTemperatureAlertDefaultC);
    assert(universal.bubble_style == BubbleStyle::deep_lens);
    assert(universal.menu_theme == MenuTheme::minimal_white);
    assert(universal.bubble_size_index ==
           kBubbleSizeDefaultIndex);
    assert(bubble_size_percent(0) == 50 &&
           bubble_size_percent(kBubbleSizeDefaultIndex) == 100 &&
           bubble_size_percent(9) == 200 &&
           bubble_size_percent(10) == 0);
    assert(bubble_diameter_permille(0) == 36 &&
           bubble_diameter_permille(kBubbleSizeDefaultIndex) ==
               72 &&
           bubble_diameter_permille(9) == 144 &&
           bubble_diameter_permille(10) == 0);
    assert(render_config_for_title(nullptr, 42).bubble_style ==
           BubbleStyle::deep_lens);  // plain fail-closed
    // Unknown title key: plain fail-closed profile.
    assert(render_config_for_title(&store, 0).multiplier == 1);
    assert(render_config_for_title(nullptr, 42).multiplier == 1);
    assert(render_config_for_title(nullptr, 42).frame_generator ==
           FrameGeneratorMode::off);
    TitleRenderConfig gow = title(42, 6);
    gow.mode = RenderMode::performance;
    gow.fps_target = FpsTarget::fps30;
    gow.temporal_strength = 80;
    gow.tile_budget_percent = 70;
    gow.sharpness = 90;
    gow.fps_counter = true;
    bool changed = false;
    assert(render_config_set(&store, gow, &changed) && changed);
    assert(render_config_set(&store, title(7, 3)));
    assert(render_config_for_title(&store, 42).mode ==
           RenderMode::performance);
    assert(render_config_for_title(&store, 7).multiplier == 3);
    assert(render_config_for_title(&store, 7).fps_target ==
           FpsTarget::fps60);
    // Multiplier-only update preserves other settings.
    assert(render_config_set(&store, 42, 8, &changed) && changed);
    assert(render_config_for_title(&store, 42).sharpness == 90);
    assert(!render_config_set(&store, 0, 5));
    assert(!render_config_set(&store, 42, 11));
    TitleRenderConfig bad = title(9, 5);
    bad.tile_budget_percent = 5;
    assert(!render_config_set(&store, bad));
    assert(render_config_reset(&store, 7, &changed) && changed);
    assert(render_config_for_title(&store, 7).multiplier ==
           kUniversalDefaultMultiplier);  // reset -> universal

    // Persistence V2 roundtrip; V1 parses; corrupt clears.
    char text[4096];
    const std::size_t needed =
        render_config_store_serialize(&store, text, sizeof(text));
    assert(needed > 0 && needed <= sizeof(text));
    RenderConfigStore loaded;
    assert(render_config_store_deserialize(&loaded, text, needed - 1));
    assert(render_config_for_title(&loaded, 42).multiplier == 8);
    assert(render_config_for_title(&loaded, 42).fps_counter);
    // Regression (device log: saved bytes=73, then corrupt
    // with the same fnv): serialize returns bytes incl. NUL,
    // the in-game save wrote all of them, and the parser
    // rejected the trailing NUL. The file form is needed-1;
    // one trailing NUL now loads (recovering those files),
    // a second NUL or an embedded one stays corrupt.
    assert(text[needed - 1] == '\0');
    assert(render_config_store_deserialize(&loaded, text, needed));
    assert(render_config_for_title(&loaded, 42).multiplier == 8);
    text[needed] = '\0';
    assert(!render_config_store_deserialize(&loaded, text,
                                            needed + 1));
    assert(loaded.count == 0);
    assert(render_config_store_serialize(&store, text, 4) == needed);
    const char v1[] = "PNE_RENDER_CONFIG_V1\n42 5\n";
    assert(render_config_store_deserialize(&loaded, v1, sizeof(v1) - 1));
    assert(render_config_for_title(&loaded, 42).multiplier == 5);
    assert(render_config_for_title(&loaded, 42).mode ==
           RenderMode::balanced);
    const char corrupt[] = "PNE_RENDER_CONFIG_V2\n42 99 0 0 0 0 0 0 0 0\n";
    assert(!render_config_store_deserialize(&loaded, corrupt,
                                            sizeof(corrupt) - 1));
    assert(loaded.count == 0);
    // Absent after corrupt clear: universal default again
    // (toggle/gates still required to enable anything).
    assert(render_config_for_title(&loaded, 42).multiplier ==
           kUniversalDefaultMultiplier);

    // Menu navigation/selection across every row.
    RenderConfigStore menu_store;
    RenderMenuState menu;
    assert(!render_menu_open(&menu, &menu_store, 0));
    assert(render_menu_open(&menu, &menu_store, 42));
    auto v = render_menu_update(&menu, &menu_store, RenderMenuAction::none);
    assert(v.open && v.plain_flip &&
           v.pending.multiplier == kUniversalDefaultMultiplier);
    // Master effects switch is the first row, default ON.
    assert(menu.row == RenderMenuRow::effects);
    assert(v.pending.effects_enabled);
    v = render_menu_update(&menu, &menu_store,
                           RenderMenuAction::right);
    assert(!v.pending.effects_enabled);
    v = render_menu_update(&menu, &menu_store,
                           RenderMenuAction::left);
    assert(v.pending.effects_enabled);
    render_menu_update(&menu, &menu_store,
                       RenderMenuAction::down);
    assert(menu.row == RenderMenuRow::multiplier);
    for (int i = 0; i < 12; ++i) {
        v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    }
    assert(v.pending.multiplier == 10);  // clamped
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::left);
    assert(v.pending.multiplier == 9);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::confirm);
    assert(v.saved && v.flush_temporal_cache && v.saved_config.multiplier == 9);
    // Mode row cycles Desempenho/Equilibrado/Qualidade.
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.mode == RenderMode::quality);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::left);
    assert(v.pending.mode == RenderMode::balanced);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::left);
    assert(v.pending.mode == RenderMode::performance);
    // FPS target row.
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.fps_target == FpsTarget::unlocked);
    // Boolean + percent rows.
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(!v.pending.dynamic_resolution);
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.temporal_strength == 60);
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::left);
    assert(v.pending.tile_budget_percent == 90);
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.sharpness == 60);
    // Image enhancement rows + preset.
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.veil_reduction == 10);
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.vibrance == 10);
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.clarity == 10);
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.deep_blacks == 10);
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::left);
    assert(v.pending.color_temperature == -10);
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    assert(menu.row == RenderMenuRow::image_enhance_preset);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::confirm);
    assert(v.saved && v.saved_config.veil_reduction == 25);
    assert(v.saved_config.vibrance == 35 && v.saved_config.clarity == 40);
    assert(v.saved_config.deep_blacks == 25);
    assert(v.saved_config.color_temperature == 0);
    assert(render_config_for_title(&menu_store, 42).veil_reduction == 25);
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    // Universal default has the counter on; row toggles it.
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(!v.pending.fps_counter);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.fps_counter);
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(!v.pending.frame_prediction);
    // Frame Generator row cycles Auto -> Off -> 2x -> Auto.
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    assert(menu.row == RenderMenuRow::frame_generator);
    assert(v.pending.frame_generator ==
           FrameGeneratorMode::automatic);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.frame_generator == FrameGeneratorMode::off);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.frame_generator == FrameGeneratorMode::x2);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.frame_generator ==
           FrameGeneratorMode::automatic);
    // Temperature display + alert rows.
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(!v.pending.temperature_display);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.temperature_display);
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    assert(menu.row == RenderMenuRow::temperature_alert);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.temperature_alert_c == 90);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::left);
    assert(v.pending.temperature_alert_c == 85);
    // Bubble style row cycles all 11 styles and wraps.
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    assert(menu.row == RenderMenuRow::bubble_style);
    assert(v.pending.bubble_style == BubbleStyle::deep_lens);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.bubble_style == BubbleStyle::inclined);
    for (int i = 0; i < 10; ++i) {
        v = render_menu_update(&menu, &menu_store,
                               RenderMenuAction::right);
    }
    assert(v.pending.bubble_style == BubbleStyle::deep_lens);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::left);
    assert(v.pending.bubble_style == BubbleStyle::simple);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.bubble_style == BubbleStyle::deep_lens);
    // Bubble size row cycles all 10 sizes and wraps.
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    assert(menu.row == RenderMenuRow::bubble_size);
    assert(v.pending.bubble_size_index ==
           kBubbleSizeDefaultIndex);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.bubble_size_index == 5);
    for (int i = 0; i < 9; ++i) {
        v = render_menu_update(&menu, &menu_store,
                               RenderMenuAction::right);
    }
    assert(v.pending.bubble_size_index ==
           kBubbleSizeDefaultIndex);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::left);
    assert(v.pending.bubble_size_index == 3);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.bubble_size_index ==
           kBubbleSizeDefaultIndex);
    // Back discards unsaved edits; saved multiplier stays 9.
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::back);
    assert(!v.open && !v.plain_flip && v.pending.mode == RenderMode::performance);  // preset save kept it
    assert(render_config_for_title(&menu_store, 42).multiplier == 9);
    // Reset row saves defaults.
    assert(render_menu_open(&menu, &menu_store, 42));
    for (int i = 0;
         i < static_cast<int>(RenderMenuRow::reset_default); ++i) {
        render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    }
    assert(menu.row == RenderMenuRow::reset_default);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::confirm);
    assert(v.saved && v.flush_temporal_cache &&
           v.saved_config.multiplier == kUniversalDefaultMultiplier);
    assert(v.saved_config.bubble_style ==
           BubbleStyle::deep_lens);
    assert(v.saved_config.bubble_size_index ==
           kBubbleSizeDefaultIndex);
    assert(v.saved_config.menu_theme == MenuTheme::minimal_white);
    // Reset removes the entry instead of persisting a copy of
    // the universal default.
    assert(menu_store.count == 0);
    render_menu_update(&menu, &menu_store, RenderMenuAction::back);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(!v.open);  // closed menu is a no-op

    // Effective config: 1x already applies neural (relevance
    // 1:1 at native scale); toggle OFF / menu open = plain.
    const auto base = base_config();
    auto eff = resolve_render_config(base, title(42, 1), toggle_on(), false);
    assert(!eff.plain_flip && eff.neural_allowed);
    assert(eff.max_scale == SrScale::x1);
    assert(eff.neural_relevance_weight == 1);
    assert(eff.neural_blend_permille == 500);
    assert(eff.base_blend_permille == 500);
    eff = resolve_render_config(base, title(42, 2), toggle_on(), false);
    assert(eff.neural_relevance_weight == 2);
    assert(eff.neural_blend_permille == 667);
    NeuralToggleState off;
    eff = resolve_render_config(base, title(42, 10), off, false);
    assert(eff.plain_flip);
    eff = resolve_render_config(base, title(42, 10), toggle_on(), true);
    assert(eff.plain_flip);

    // Mode/budget/temporal/sharpness/FPS wiring.
    TitleRenderConfig perf = title(42, 10);
    perf.mode = RenderMode::performance;
    perf.tile_budget_percent = 50;
    perf.temporal_strength = 100;
    perf.sharpness = 100;
    perf.fps_target = FpsTarget::fps30;
    eff = resolve_render_config(base, perf, toggle_on(), false);
    assert(eff.neural_allowed && !eff.plain_flip);
    assert(eff.max_scale == SrScale::x4);          // Desempenho cap
    assert(eff.adapter.schedule.budget == 30);     // 100*50%*60%
    assert(eff.adapter.schedule.min_importance == 0.15f);
    assert(eff.adapter.deadline_reserve_us == 2000);
    assert(eff.adapter.max_cache_age_frames == 16);
    assert(eff.adapter.target_frame_time_us == 33333);
    assert(eff.sharpness == 100);
    // cost: 100 * 25 (10x) * 1.5 (sharpness) = 3750
    assert(eff.adapter.cost_per_budget_unit_us == 3750);
    TitleRenderConfig qual = title(42, 4);
    qual.mode = RenderMode::quality;
    qual.temporal_strength = 0;
    qual.sharpness = 0;
    eff = resolve_render_config(base, qual, toggle_on(), false);
    assert(eff.adapter.schedule.budget == 100);
    assert(eff.adapter.schedule.min_importance == 0.02f);
    assert(eff.adapter.deadline_reserve_us == 500);
    assert(eff.adapter.max_cache_age_frames == 0);  // reuse off

    // Deadline integration: higher multiplier fits less budget.
    SrTileInput tiles[2];
    for (auto& t : tiles) {
        t.visibility = 1.0f;
        t.detail = 1.0f;
    }
    const std::uint64_t hashes[2] = {11, 22};
    auto plan = [&](std::uint8_t multiplier) {
        TitleRenderConfig cfg = title(42, multiplier);
        cfg.sharpness = 0;
        const auto e = resolve_render_config(base, cfg, toggle_on(), false);
        FbFrameInput input;
        input.desc.width = 128;
        input.desc.height = 64;
        input.desc.tile_width = 64;
        input.desc.tile_height = 64;
        input.desc.bytes_per_pixel = 4;
        input.desc.stride_bytes = 512;
        input.desc.checkerboard_phase = 0;
        input.desc.frame_index = 1;
        input.tiles = tiles;
        input.content_hashes = hashes;
        input.tile_count = 2;
        input.prediction_confidence = 1.0f;
        input.scores_are_actual = true;
        input.now_us = 1000;
        input.flip_deadline_us = 21000;
        FbTemporalCacheEntry cache[2];
        FbFrameDesc cache_desc;
        FbTilePlan output[2];
        return plan_framebuffer_frame(input, e.adapter, cache, &cache_desc,
                                      output, 2);
    };
    const auto low = plan(2);
    const auto high = plan(10);
    assert(low.stats.budget_allowed == 100);
    assert(high.stats.budget_allowed < low.stats.budget_allowed);
    assert(high.stats.deadline_met);

    // Dynamic resolution: down fast on pacing miss, up slowly.
    TitleRenderConfig dyn = title(42, 6);
    dyn.fps_target = FpsTarget::fps60;
    DynamicResolutionState dyn_state;
    dynamic_resolution_init(&dyn_state, dyn);
    auto dv = dynamic_resolution_update(&dyn_state, dyn, 20000, false, false);
    assert(dv.effective_multiplier == 5 && dv.changed);
    assert(dv.flush_temporal_cache && !dv.within_pacing_target);
    dv = dynamic_resolution_update(&dyn_state, dyn, 10000, true, false);
    assert(dv.effective_multiplier == 4);
    for (int i = 0; i < 59; ++i) {
        dv = dynamic_resolution_update(&dyn_state, dyn, 10000, false, false);
    }
    assert(dv.effective_multiplier == 4);  // not yet
    dv = dynamic_resolution_update(&dyn_state, dyn, 10000, false, false);
    assert(dv.effective_multiplier == 5 && dv.changed);
    dyn.dynamic_resolution = false;
    dv = dynamic_resolution_update(&dyn_state, dyn, 30000, true, true);
    assert(dv.effective_multiplier == 6);  // pinned to saved
    // Effective multiplier above saved never resolves neural.
    eff = resolve_render_config(base, title(42, 4), toggle_on(), false, 9);
    assert(eff.plain_flip);

    // FPS counter overlay model.
    TitleRenderConfig counter = title(42, 4);
    counter.fps_counter = true;
    FpsCounterState counter_state;
    auto overlay = fps_counter_update(&counter_state, counter, 16667);
    assert(overlay.visible && overlay.fps_x10 == 599);
    assert(overlay.within_target);
    // Fixed presentation: small round badge, top-left corner.
    assert(overlay.shape == FpsOverlayShape::circle);
    assert(overlay.anchor == FpsOverlayAnchor::top_left);
    assert(overlay.margin_permille == kFpsOverlayMarginPermille);
    assert(overlay.diameter_permille == kFpsOverlayDiameterPermille);
    overlay = fps_counter_update(&counter_state, counter, 33333);
    assert(overlay.visible && overlay.frame_time_us > 16667);
    assert(overlay.anchor == FpsOverlayAnchor::top_left);
    counter.fps_counter = false;
    overlay = fps_counter_update(&counter_state, counter, 16667);
    assert(!overlay.visible);
    counter.fps_counter = true;
    // Enabled badge stays pinned even without valid timing.
    overlay = fps_counter_update(&counter_state, counter, 0);
    assert(overlay.visible && overlay.fps_x10 == 0);
    assert(overlay.shape == FpsOverlayShape::circle);
    assert(overlay.anchor == FpsOverlayAnchor::top_left);

    // Frame prediction precompute plan gates + budget reserve.
    TitleRenderConfig pred = title(42, 4);
    pred.sharpness = 0;
    eff = resolve_render_config(base, pred, toggle_on(), false);
    auto pp = resolve_prediction_plan(eff, pred, 1.0f, false);
    assert(pp.enabled && pp.schedule.budget == 50);  // half reserved
    assert(pp.schedule.max_scale == SrScale::x4);
    pp = resolve_prediction_plan(eff, pred, 0.5f, false);
    assert(pp.enabled && pp.schedule.budget == 25);
    assert(!resolve_prediction_plan(eff, pred, 0.0f, false).enabled);
    assert(!resolve_prediction_plan(eff, pred, 1.0f, true).enabled);
    pred.frame_prediction = false;
    eff = resolve_render_config(base, pred, toggle_on(), false);
    assert(!eff.prediction_enabled);
    assert(!resolve_prediction_plan(eff, pred, 1.0f, false).enabled);
    // Image enhancement derived parameters + planning cost.
    TitleRenderConfig clean = title(42, 4);
    clean.sharpness = 0;
    apply_image_enhance_preset(&clean);
    const auto enhance = image_enhance_settings(clean);
    assert(enhance.enabled && enhance.cost_percent == 12);
    assert(enhance.saturation_gain > 1.20f && enhance.saturation_gain < 1.22f);
    assert(enhance.skin_protection == 0.7f && enhance.hud_protection == 0.8f);
    assert(enhance.temperature_shift_k == 0);
    eff = resolve_render_config(base, clean, toggle_on(), false);
    assert(eff.image_enhance.enabled && eff.image_enhance.veil_reduction == 25);
    // cost: 100 * 4 (4x) * 1.12 (enhance) = 448
    assert(eff.adapter.cost_per_budget_unit_us == 448);
    TitleRenderConfig no_clean = title(42, 4);
    no_clean.sharpness = 0;
    assert(!image_enhance_settings(no_clean).enabled);
    eff = resolve_render_config(base, no_clean, toggle_on(), false);
    assert(eff.adapter.cost_per_budget_unit_us == 400);

    // V6 persistence: frame generator + temperature + bubble
    // style/size roundtrip; older text parses with defaults.
    {
        RenderConfigStore fg_store;
        TitleRenderConfig fg = title(42, 4);
        fg.frame_generator = FrameGeneratorMode::x2;
        fg.temperature_display = false;
        fg.temperature_alert_c = 75;
        fg.bubble_style = BubbleStyle::purple_pink;
        fg.bubble_size_index = 9;
        fg.menu_theme = MenuTheme::neon_jelly;
        assert(render_config_set(&fg_store, fg));
        char fg_text[4096];
        const std::size_t fg_needed = render_config_store_serialize(
            &fg_store, fg_text, sizeof(fg_text));
        RenderConfigStore fg_loaded;
        assert(render_config_store_deserialize(
            &fg_loaded, fg_text, fg_needed - 1));
        const auto fg_back = render_config_for_title(&fg_loaded, 42);
        assert(fg_back.frame_generator == FrameGeneratorMode::x2);
        assert(!fg_back.temperature_display);
        assert(fg_back.temperature_alert_c == 75);
        assert(fg_back.bubble_style ==
               BubbleStyle::purple_pink);
        assert(fg_back.bubble_size_index == 9);
        assert(fg_back.menu_theme == MenuTheme::neon_jelly);
        // Serialized form is V10 (same 22 fields as V9;
        // V10 marks the one-time Minimal White theme
        // migration as done).
        assert(std::string(fg_text).rfind(
                   "PNE_RENDER_CONFIG_V10\n", 0) == 0);
        // V8 (no effects field) loads with effects ON; V9
        // persists OFF.
        const char v8[] =
            "PNE_RENDER_CONFIG_V8\n"
            "42 4 1 1 1 50 100 50 0 0 0 0 100 1 1 2 1 85 0 4 3\n";
        assert(render_config_store_deserialize(
            &fg_loaded, v8, sizeof(v8) - 1));
        assert(render_config_for_title(&fg_loaded, 42)
                   .effects_enabled);
        const char v9_off[] =
            "PNE_RENDER_CONFIG_V9\n"
            "42 4 1 1 1 50 100 50 0 0 0 0 100 1 1 2 1 85 0 4 3 0\n";
        assert(render_config_store_deserialize(
            &fg_loaded, v9_off, sizeof(v9_off) - 1));
        assert(!render_config_for_title(&fg_loaded, 42)
                    .effects_enabled);
        // V9 Carbon Pro (3) migrates once to Minimal White,
        // other settings (effects OFF above) preserved.
        assert(render_config_for_title(&fg_loaded, 42)
                   .menu_theme == MenuTheme::minimal_white);
        // V10 keeps a theme Deniz picks after migration.
        const char v10_carbon[] =
            "PNE_RENDER_CONFIG_V10\n"
            "42 4 1 1 1 50 100 50 0 0 0 0 100 1 1 2 1 85 0 4 3 1\n";
        assert(render_config_store_deserialize(
            &fg_loaded, v10_carbon, sizeof(v10_carbon) - 1));
        assert(render_config_for_title(&fg_loaded, 42)
                   .menu_theme == MenuTheme::carbon_pro);
        const char v3[] =
            "PNE_RENDER_CONFIG_V3\n"
            "42 4 1 1 1 50 100 50 0 0 0 0 100 1 1\n";
        assert(render_config_store_deserialize(
            &fg_loaded, v3, sizeof(v3) - 1));
        const auto v3_back = render_config_for_title(&fg_loaded, 42);
        assert(v3_back.frame_generator ==
               FrameGeneratorMode::automatic);
        assert(v3_back.temperature_alert_c ==
               kTemperatureAlertDefaultC);
        assert(v3_back.bubble_style == BubbleStyle::deep_lens);
        assert(v3_back.bubble_size_index ==
               kBubbleSizeDefaultIndex);
        const char v5[] =
            "PNE_RENDER_CONFIG_V5\n"
            "42 4 1 1 1 50 100 50 0 0 0 0 100 1 1 2 1 85 2\n";
        assert(render_config_store_deserialize(
            &fg_loaded, v5, sizeof(v5) - 1));
        const auto v5_back = render_config_for_title(&fg_loaded, 42);
        assert(v5_back.bubble_style == BubbleStyle::neon_cyan);
        assert(v5_back.bubble_size_index ==
               kBubbleSizeDefaultIndex);
        const char v6[] =
            "PNE_RENDER_CONFIG_V6\n"
            "42 4 1 1 1 50 100 50 0 0 0 0 100 1 1 2 1 85 0 4\n";
        assert(render_config_store_deserialize(
            &fg_loaded, v6, sizeof(v6) - 1));
        // Pre-theme config opens in the Minimal White default.
        assert(render_config_for_title(&fg_loaded, 42).menu_theme ==
               MenuTheme::minimal_white);
        const char bad_theme[] =
            "PNE_RENDER_CONFIG_V7\n"
            "42 4 1 1 1 50 100 50 0 0 0 0 100 1 1 2 1 85 0 4 10\n";
        assert(!render_config_store_deserialize(
            &fg_loaded, bad_theme, sizeof(bad_theme) - 1));
        assert(fg_loaded.count == 0);
        const char bad_theme_v8[] =
            "PNE_RENDER_CONFIG_V8\n"
            "42 4 1 1 1 50 100 50 0 0 0 0 100 1 1 2 1 85 0 4 10\n";
        assert(!render_config_store_deserialize(
            &fg_loaded, bad_theme_v8, sizeof(bad_theme_v8) - 1));
        assert(fg_loaded.count == 0);
        // V7 theme values (old order) all migrate once to
        // Minimal White under the V10 rule, whatever they
        // were: Carbon Pro (0), Sunset (3), Frost (8).
        const char v7_carbon[] =
            "PNE_RENDER_CONFIG_V7\n"
            "42 4 1 1 1 50 100 50 0 0 0 0 100 1 1 2 1 85 0 4 0\n";
        assert(render_config_store_deserialize(
            &fg_loaded, v7_carbon, sizeof(v7_carbon) - 1));
        assert(render_config_for_title(&fg_loaded, 42).menu_theme ==
               MenuTheme::minimal_white);
        const char v7_sunset[] =
            "PNE_RENDER_CONFIG_V7\n"
            "42 4 1 1 1 50 100 50 0 0 0 0 100 1 1 2 1 85 0 4 3\n";
        assert(render_config_store_deserialize(
            &fg_loaded, v7_sunset, sizeof(v7_sunset) - 1));
        assert(render_config_for_title(&fg_loaded, 42).menu_theme ==
               MenuTheme::minimal_white);
        const char v7_frost[] =
            "PNE_RENDER_CONFIG_V7\n"
            "42 4 1 1 1 50 100 50 0 0 0 0 100 1 1 2 1 85 0 4 8\n";
        assert(render_config_store_deserialize(
            &fg_loaded, v7_frost, sizeof(v7_frost) - 1));
        assert(render_config_for_title(&fg_loaded, 42).menu_theme ==
               MenuTheme::minimal_white);
        const char bad_style[] =
            "PNE_RENDER_CONFIG_V6\n"
            "42 4 1 1 1 50 100 50 0 0 0 0 100 1 1 2 1 85 11 4\n";
        assert(!render_config_store_deserialize(
            &fg_loaded, bad_style, sizeof(bad_style) - 1));
        assert(fg_loaded.count == 0);
        const char bad_size[] =
            "PNE_RENDER_CONFIG_V6\n"
            "42 4 1 1 1 50 100 50 0 0 0 0 100 1 1 2 1 85 0 10\n";
        assert(!render_config_store_deserialize(
            &fg_loaded, bad_size, sizeof(bad_size) - 1));
        assert(fg_loaded.count == 0);
        const char bad_fg[] =
            "PNE_RENDER_CONFIG_V4\n"
            "42 4 1 1 1 50 100 50 0 0 0 0 100 1 1 9 1 85\n";
        assert(!render_config_store_deserialize(
            &fg_loaded, bad_fg, sizeof(bad_fg) - 1));
    }
    // Effective config gates Frame Generator with plain flip.
    {
        TitleRenderConfig fg = title(42, 4);
        fg.frame_generator = FrameGeneratorMode::automatic;
        eff = resolve_render_config(base, fg, toggle_on(), false);
        assert(eff.frame_generator ==
               FrameGeneratorMode::automatic);
        assert(eff.temperature_alert_c_x10 == 850);
        auto fg_cfg = frame_generator_config_for(eff, 4000);
        assert(fg_cfg.mode == FrameGeneratorMode::automatic);
        assert(fg_cfg.temperature_limit_c_x10 == 850);
        assert(fg_cfg.cost_per_generated_frame_us == 4000);
        eff = resolve_render_config(base, fg, off, false);
        assert(eff.plain_flip &&
               eff.frame_generator == FrameGeneratorMode::off);
        assert(frame_generator_config_for(eff, 4000).mode ==
               FrameGeneratorMode::off);
    }
    // Bubble temperature: known/alert/unknown/disabled.
    {
        TitleRenderConfig tc = title(42, 4);
        tc.fps_counter = true;
        tc.temperature_display = true;
        tc.temperature_alert_c = 85;
        tc.bubble_style = BubbleStyle::neon_cyan;
        tc.bubble_size_index = 9;
        FpsCounterState ts;
        auto to = fps_counter_update(&ts, tc, 16667,
                                     TemperatureSample{true, 720});
        assert(to.bubble_style == BubbleStyle::neon_cyan);
        assert(to.diameter_permille == 144);
        assert(to.visible && to.temperature_display &&
               to.temperature_known &&
               to.temperature_c_x10 == 720 && !to.temperature_alert);
        to = fps_counter_update(&ts, tc, 16667,
                                TemperatureSample{true, 860});
        assert(to.temperature_known && to.temperature_alert);
        to = fps_counter_update(&ts, tc, 16667, TemperatureSample{});
        assert(to.visible && !to.temperature_known &&
               !to.temperature_alert);
        to = fps_counter_update(&ts, tc, 16667,
                                TemperatureSample{true, 9999});
        assert(!to.temperature_known);  // invalid never shown
        tc.temperature_display = false;
        to = fps_counter_update(&ts, tc, 16667,
                                TemperatureSample{true, 720});
        assert(!to.temperature_display && !to.temperature_known);
    }
    // Menu row values are readable text, not just a bar:
    // mode/FG/FPS names, percents, signed temperature.
    {
        TitleRenderConfig vc = universal_default_render_config(42);
        char buf[24];
        auto value = [&](RenderMenuRow row) {
            assert(render_menu_row_value_text(vc, row, buf,
                                              sizeof(buf)));
            return std::string(buf);
        };
        assert(value(RenderMenuRow::multiplier) == "4x");
        assert(value(RenderMenuRow::mode) == "Balanced");
        vc.mode = RenderMode::performance;
        assert(value(RenderMenuRow::mode) == "Perf");
        vc.mode = RenderMode::quality;
        assert(value(RenderMenuRow::mode) == "Quality");
        assert(value(RenderMenuRow::fps_target) == "60");
        vc.fps_target = FpsTarget::unlocked;
        assert(value(RenderMenuRow::fps_target) == "Unlocked");
        assert(value(RenderMenuRow::dynamic_resolution) == "On");
        vc.dynamic_resolution = false;
        assert(value(RenderMenuRow::dynamic_resolution) == "Off");
        assert(value(RenderMenuRow::temporal_strength) == "50%");
        assert(value(RenderMenuRow::tile_budget) == "100%");
        vc.color_temperature = -30;
        assert(value(RenderMenuRow::color_temperature) == "-30");
        vc.color_temperature = 20;
        assert(value(RenderMenuRow::color_temperature) == "+20");
        assert(value(RenderMenuRow::image_enhance_preset) ==
               "Apply");
        assert(value(RenderMenuRow::frame_generator) == "Auto");
        vc.frame_generator = FrameGeneratorMode::x2;
        assert(value(RenderMenuRow::frame_generator) == "2x");
        vc.frame_generator = FrameGeneratorMode::off;
        assert(value(RenderMenuRow::frame_generator) == "Off");
        assert(value(RenderMenuRow::temperature_alert) == "85C");
        assert(value(RenderMenuRow::bubble_style) == "Deep Lens");
        vc.bubble_style = BubbleStyle::simple;
        assert(value(RenderMenuRow::bubble_style) == "Simple");
        assert(value(RenderMenuRow::bubble_size) == "100%");
        vc.bubble_size_index = 9;
        assert(value(RenderMenuRow::bubble_size) == "200%");
        // Deniz's exact 10 themes, in order, mixed case;
        // Minimal White (6th) is the default.
        {
            static const char* const kExactThemes[] = {
                "Apple Glass", "PS5 Clean", "Neon Jelly",
                "Carbon Pro", "Aurora", "Minimal White",
                "Cyber HUD", "Sunset", "Deep Lens",
                "GoldHEN Dark"};
            for (int i = 0; i < 10; ++i) {
                vc.menu_theme = static_cast<MenuTheme>(i);
                assert(value(RenderMenuRow::themes) ==
                       kExactThemes[i]);
            }
            assert(static_cast<int>(MenuTheme::carbon_pro) == 3);
            assert(universal_default_render_config(1).menu_theme ==
                   MenuTheme::minimal_white);
        }
        vc.menu_theme = MenuTheme::carbon_pro;
        assert(value(RenderMenuRow::themes) == "Carbon Pro");
        assert(value(RenderMenuRow::reset_default) == "Default");
        assert(value(RenderMenuRow::close) == "Exit");
        // Invalid values never get a guessed name.
        vc.mode = static_cast<RenderMode>(9);
        assert(value(RenderMenuRow::mode) == "Invalid");
        vc.bubble_size_index = 42;
        assert(value(RenderMenuRow::bubble_size) == "Invalid");
        vc.menu_theme = static_cast<MenuTheme>(10);
        assert(value(RenderMenuRow::themes) == "Invalid");
        vc.menu_theme = MenuTheme::carbon_pro;
        char tiny[3];
        vc.mode = RenderMode::balanced;
        assert(!render_menu_row_value_text(
            vc, RenderMenuRow::mode, tiny, sizeof(tiny)));
        assert(!render_menu_row_value_text(
            vc, RenderMenuRow::multiplier, nullptr, 24));
    }
    // Themes submenu: Minimal White default, live preview,
    // back discards, confirm saves (persisted, no cache
    // flush for a theme-only change), cursor wraps.
    {
        RenderConfigStore theme_store;
        RenderMenuState tm;
        assert(render_menu_open(&tm, &theme_store, 7));
        assert(tm.pending.menu_theme == MenuTheme::minimal_white);
        assert(!tm.themes_open);
        for (int i = 0;
             i < static_cast<int>(RenderMenuRow::themes); ++i) {
            render_menu_update(&tm, &theme_store,
                               RenderMenuAction::down);
        }
        assert(tm.row == RenderMenuRow::themes);
        // Left/right on the row do not change the theme.
        v = render_menu_update(&tm, &theme_store,
                               RenderMenuAction::right);
        assert(v.pending.menu_theme == MenuTheme::minimal_white);
        v = render_menu_update(&tm, &theme_store,
                               RenderMenuAction::confirm);
        assert(tm.themes_open && v.open && !v.saved);
        // Down from Minimal White (6th) previews Cyber HUD (7th).
        assert(tm.theme_cursor == 5);
        v = render_menu_update(&tm, &theme_store,
                               RenderMenuAction::down);
        assert(v.pending.menu_theme == MenuTheme::cyber_hud);
        assert(!v.saved);  // preview only
        v = render_menu_update(&tm, &theme_store,
                               RenderMenuAction::back);
        assert(!tm.themes_open && v.open);
        assert(v.pending.menu_theme == MenuTheme::minimal_white);
        // Reopen, walk up past the first theme (wrap) to
        // the last theme, GoldHEN Dark, and confirm saves.
        render_menu_update(&tm, &theme_store,
                           RenderMenuAction::confirm);
        for (int i = 0; i < 6; ++i) {
            v = render_menu_update(&tm, &theme_store,
                                   RenderMenuAction::up);
        }
        assert(v.pending.menu_theme == MenuTheme::goldhen_dark);
        v = render_menu_update(&tm, &theme_store,
                               RenderMenuAction::confirm);
        assert(v.saved && !v.flush_temporal_cache && v.open);
        assert(!tm.themes_open);
        assert(render_config_for_title(&theme_store, 7)
                   .menu_theme == MenuTheme::goldhen_dark);
        // Persisted: serialize/deserialize keeps the theme.
        char theme_text[4096];
        const std::size_t theme_needed =
            render_config_store_serialize(&theme_store, theme_text,
                                          sizeof(theme_text));
        RenderConfigStore theme_loaded;
        assert(render_config_store_deserialize(
            &theme_loaded, theme_text, theme_needed - 1));
        assert(render_config_for_title(&theme_loaded, 7)
                   .menu_theme == MenuTheme::goldhen_dark);
        // Reopening starts from the saved theme/cursor.
        assert(render_menu_open(&tm, &theme_loaded, 7));
        assert(tm.pending.menu_theme == MenuTheme::goldhen_dark);
        assert(tm.theme_cursor == 9);
        // Invalid theme in pending fails closed.
        tm.pending.menu_theme = static_cast<MenuTheme>(10);
        v = render_menu_update(&tm, &theme_store,
                               RenderMenuAction::down);
        assert(!v.open && v.plain_flip);
    }

    // Title id codec: round-trips, rejects bad shapes, and
    // never collides with unknown (0) or Default (1).
    {
        std::uint64_t key = 0;
        assert(title_key_from_title_id("CUSA12345", &key));
        assert(key > kUniversalTitleKey);
        char id[10];
        assert(title_id_from_title_key(key, id, sizeof(id)));
        assert(std::strcmp(id, "CUSA12345") == 0);
        assert(title_key_from_title_id("PNEU00001", &key));
        assert(title_id_from_title_key(key, id, sizeof(id)));
        assert(std::strcmp(id, "PNEU00001") == 0);
        assert(!title_key_from_title_id("CUSA1234", &key));
        assert(!title_key_from_title_id("CUSA123456", &key));
        assert(!title_key_from_title_id("cusa12345", &key));
        assert(!title_key_from_title_id("CUS112345", &key));
        assert(!title_key_from_title_id("CUSA1234A", &key));
        assert(!title_key_from_title_id(nullptr, &key));
        assert(!title_id_from_title_key(0, id, sizeof(id)));
        assert(!title_id_from_title_key(kUniversalTitleKey, id,
                                        sizeof(id)));
        assert(!title_id_from_title_key(42, id, sizeof(id)));
    }

    // Tray-app tabs: Default profile is inherited by games
    // without their own; Per-game creates/edits a profile
    // persisted per title id, isolated from Default.
    {
        RenderConfigStore tab_store;
        RenderMenuState tabs;
        assert(render_menu_open_tabs(&tabs, &tab_store));
        assert(tabs.tabs_enabled && tabs.open);
        assert(tabs.tab == RenderMenuTab::default_profile);
        assert(tabs.title_key == kUniversalTitleKey);
        assert(tabs.per_game_count == 0);
        // Customize Default: multiplier 4x -> 6x, save.
        auto tv = render_menu_update(&tabs, &tab_store,
                                     RenderMenuAction::down);
        assert(tabs.row == RenderMenuRow::multiplier);
        render_menu_update(&tabs, &tab_store,
                           RenderMenuAction::right);
        render_menu_update(&tabs, &tab_store,
                           RenderMenuAction::right);
        tv = render_menu_update(&tabs, &tab_store,
                                RenderMenuAction::confirm);
        assert(tv.saved && tv.open);
        assert(render_config_for_title(&tab_store,
                                       kUniversalTitleKey)
                   .multiplier == 6);
        // A game with no profile inherits Default (6x), not
        // the factory universal (4x).
        std::uint64_t game_key = 0;
        assert(title_key_from_title_id("CUSA12345", &game_key));
        const auto inherited =
            render_config_for_title(&tab_store, game_key);
        assert(inherited.multiplier == 6);
        assert(inherited.title_key == game_key);
        // R1 to Per-game: empty list, cursor on + NEW GAME.
        tv = render_menu_update(&tabs, &tab_store,
                                RenderMenuAction::tab_next);
        assert(tabs.tab == RenderMenuTab::per_game);
        assert(tabs.per_game_list_open);
        assert(tabs.per_game_count == 0);
        assert(tabs.per_game_cursor == 0);
        // Open the editor, type CUSA12345 over CUSA00000.
        render_menu_update(&tabs, &tab_store,
                           RenderMenuAction::confirm);
        assert(tabs.title_editor_open);
        assert(std::strcmp(tabs.title_editor, "CUSA00000") == 0);
        const char* digits = "12345";
        for (int i = 0; i < 4; ++i)
            render_menu_update(&tabs, &tab_store,
                               RenderMenuAction::right);
        for (int i = 0; i < 5; ++i) {
            for (int d = 0; d < digits[i] - '0'; ++d)
                render_menu_update(&tabs, &tab_store,
                                   RenderMenuAction::up);
            render_menu_update(&tabs, &tab_store,
                               RenderMenuAction::right);
        }
        assert(std::strcmp(tabs.title_editor, "CUSA12345") == 0);
        tv = render_menu_update(&tabs, &tab_store,
                                RenderMenuAction::confirm);
        // Created + persisted at once, seeded from Default.
        assert(tv.saved && tv.open);
        assert(!tabs.title_editor_open &&
               !tabs.per_game_list_open);
        assert(tabs.title_key == game_key);
        assert(tabs.pending.multiplier == 6);
        assert(tabs.per_game_count == 1);
        // Customize only this game: 6x -> 2x, save.
        render_menu_update(&tabs, &tab_store,
                           RenderMenuAction::down);
        for (int i = 0; i < 4; ++i)
            render_menu_update(&tabs, &tab_store,
                               RenderMenuAction::left);
        tv = render_menu_update(&tabs, &tab_store,
                                RenderMenuAction::confirm);
        assert(tv.saved);
        assert(render_config_for_title(&tab_store, game_key)
                   .multiplier == 2);
        assert(render_config_for_title(&tab_store,
                                       kUniversalTitleKey)
                   .multiplier == 6);
        // Back returns to the list (app stays open), back
        // again to the Default tab; L1/R1 also switch.
        tv = render_menu_update(&tabs, &tab_store,
                                RenderMenuAction::back);
        assert(tv.open && tabs.per_game_list_open);
        assert(tabs.per_game_count == 1);
        tv = render_menu_update(&tabs, &tab_store,
                                RenderMenuAction::back);
        assert(tv.open &&
               tabs.tab == RenderMenuTab::default_profile);
        assert(tabs.pending.multiplier == 6);
        render_menu_update(&tabs, &tab_store,
                           RenderMenuAction::tab_next);
        assert(tabs.per_game_list_open);
        // Reopen the saved game from the list.
        render_menu_update(&tabs, &tab_store,
                           RenderMenuAction::confirm);
        assert(tabs.title_key == game_key);
        assert(tabs.pending.multiplier == 2);
        render_menu_update(&tabs, &tab_store,
                           RenderMenuAction::tab_prev);
        assert(tabs.tab == RenderMenuTab::default_profile);
        // Persistence: both profiles survive serialize/load,
        // keyed by title id.
        char tab_text[8192];
        const std::size_t tab_needed =
            render_config_store_serialize(&tab_store, tab_text,
                                          sizeof(tab_text));
        assert(tab_needed > 0);
        RenderConfigStore tab_loaded;
        assert(render_config_store_deserialize(
            &tab_loaded, tab_text, tab_needed - 1));
        assert(tab_loaded.count == 2);
        assert(render_config_for_title(&tab_loaded, game_key)
                   .multiplier == 2);
        assert(render_config_for_title(&tab_loaded,
                                       kUniversalTitleKey)
                   .multiplier == 6);
        // Resetting the game drops only its profile; it then
        // inherits Default again.
        assert(render_menu_open_tabs(&tabs, &tab_loaded));
        render_menu_update(&tabs, &tab_loaded,
                           RenderMenuAction::tab_next);
        render_menu_update(&tabs, &tab_loaded,
                           RenderMenuAction::confirm);
        while (tabs.row != RenderMenuRow::reset_default)
            render_menu_update(&tabs, &tab_loaded,
                               RenderMenuAction::down);
        tv = render_menu_update(&tabs, &tab_loaded,
                                RenderMenuAction::confirm);
        assert(tv.saved);
        assert(tabs.pending.multiplier == 6);
        assert(tab_loaded.count == 1);
        // In-game menu (no tabs): tab actions are no-ops and
        // back still closes.
        RenderMenuState game_menu;
        assert(render_menu_open(&game_menu, &tab_loaded,
                                game_key));
        assert(!game_menu.tabs_enabled);
        tv = render_menu_update(&game_menu, &tab_loaded,
                                RenderMenuAction::tab_next);
        assert(tv.open && !game_menu.per_game_list_open);
        tv = render_menu_update(&game_menu, &tab_loaded,
                                RenderMenuAction::back);
        assert(!tv.open);
    }
    // Audit frente 6 (config/persistence): effects OFF and
    // corrupt profiles resolve plain, duplicate stores fail
    // closed, changed/flush follows the inherited profile,
    // pre-V10 migration preserves every other setting, and
    // a full 64-entry per-game store cannot create a 65th.
    {
        // Effects OFF: plain flip, no neural/FG/enhance/
        // prediction, but the FPS bubble stays visible.
        TitleRenderConfig off_cfg = universal_default_render_config(42);
        off_cfg.effects_enabled = false;
        off_cfg.vibrance = 50;
        eff = resolve_render_config(base, off_cfg, toggle_on(), false);
        assert(eff.plain_flip && !eff.neural_allowed);
        assert(eff.frame_generator == FrameGeneratorMode::off);
        assert(!eff.image_enhance.enabled);
        assert(!image_enhance_settings(off_cfg).enabled);
        assert(eff.fps_counter_visible);
        assert(!resolve_prediction_plan(eff, off_cfg, 1.0f, false)
                    .enabled);

        // Corrupt saved entry: plain profile (effects OFF)
        // that cannot resolve to neural work.
        RenderConfigStore corrupt_store;
        corrupt_store.count = 1;
        corrupt_store.entries[0] =
            universal_default_render_config(42);
        corrupt_store.entries[0].multiplier = 99;
        const auto plain = render_config_for_title(&corrupt_store, 42);
        assert(plain.multiplier == 1 && !plain.effects_enabled);
        assert(plain.frame_generator == FrameGeneratorMode::off);
        eff = resolve_render_config(base, plain, toggle_on(), false);
        assert(eff.plain_flip && !eff.neural_allowed);

        // Duplicate title keys: insane store, fail closed
        // everywhere (serialize must not emit text that
        // deserialize would reject, reset must not
        // resurrect a shadowed entry).
        RenderConfigStore dup_store;
        dup_store.count = 2;
        dup_store.entries[0] = universal_default_render_config(42);
        dup_store.entries[1] = universal_default_render_config(42);
        char dup_text[4096];
        assert(render_config_store_serialize(
                   &dup_store, dup_text, sizeof(dup_text)) == 0);
        assert(render_config_for_title(&dup_store, 42).multiplier ==
               1);
        assert(!render_config_set(&dup_store, title(42, 5)));
        assert(!render_config_reset(&dup_store, 42));

        // changed/flush is vs the inherited Default, not
        // the universal alone.
        RenderConfigStore inherit_store;
        TitleRenderConfig default6 =
            universal_default_render_config(kUniversalTitleKey);
        default6.multiplier = 6;
        assert(render_config_set(&inherit_store, default6));
        bool inherit_changed = false;
        // Seeded from Default: effective profile unmoved.
        TitleRenderConfig seeded =
            render_config_for_title(&inherit_store, 4242);
        assert(render_config_set(&inherit_store, seeded,
                                 &inherit_changed));
        assert(!inherit_changed);
        // Resetting it also unmoves nothing (back to 6x).
        assert(render_config_reset(&inherit_store, 4242,
                                   &inherit_changed));
        assert(!inherit_changed);
        // A new 4x profile over the inherited 6x is a
        // change, and resetting it back to 6x is too.
        assert(render_config_set(
            &inherit_store, universal_default_render_config(4242),
            &inherit_changed));
        assert(inherit_changed);
        assert(render_config_reset(&inherit_store, 4242,
                                   &inherit_changed));
        assert(inherit_changed);
        assert(render_config_for_title(&inherit_store, 4242)
                   .multiplier == 6);

        // V9 -> V10 migration: theme to Minimal White once,
        // every other setting preserved; the V10 save then
        // keeps a theme picked afterwards.
        const char v9_full[] =
            "PNE_RENDER_CONFIG_V9\n"
            "42 7 2 0 0 10 20 30 11 22 33 44 130 0 0 1 0 75 7 9 3 0\n";
        RenderConfigStore mig_store;
        assert(render_config_store_deserialize(
            &mig_store, v9_full, sizeof(v9_full) - 1));
        const auto mig = render_config_for_title(&mig_store, 42);
        assert(mig.menu_theme == MenuTheme::minimal_white);
        assert(mig.multiplier == 7 && mig.mode == RenderMode::quality);
        assert(mig.fps_target == FpsTarget::fps30);
        assert(!mig.dynamic_resolution && mig.temporal_strength == 10);
        assert(mig.tile_budget_percent == 20 && mig.sharpness == 30);
        assert(mig.veil_reduction == 11 && mig.vibrance == 22);
        assert(mig.clarity == 33 && mig.deep_blacks == 44);
        assert(mig.color_temperature == 30);
        assert(!mig.fps_counter && !mig.frame_prediction);
        assert(mig.frame_generator == FrameGeneratorMode::x2);
        assert(!mig.temperature_display &&
               mig.temperature_alert_c == 75);
        assert(mig.bubble_style == BubbleStyle::purple_pink);
        assert(mig.bubble_size_index == 9 && !mig.effects_enabled);
        char mig_text[4096];
        std::size_t mig_needed = render_config_store_serialize(
            &mig_store, mig_text, sizeof(mig_text));
        assert(mig_needed > 0);
        RenderConfigStore mig_loaded;
        assert(render_config_store_deserialize(
            &mig_loaded, mig_text, mig_needed - 1));
        assert(render_config_for_title(&mig_loaded, 42).menu_theme ==
               MenuTheme::minimal_white);
        TitleRenderConfig repicked =
            render_config_for_title(&mig_loaded, 42);
        repicked.menu_theme = MenuTheme::carbon_pro;
        assert(render_config_set(&mig_loaded, repicked));
        mig_needed = render_config_store_serialize(
            &mig_loaded, mig_text, sizeof(mig_text));
        assert(render_config_store_deserialize(
            &mig_store, mig_text, mig_needed - 1));
        assert(render_config_for_title(&mig_store, 42).menu_theme ==
               MenuTheme::carbon_pro);
        // V1/V2 also land on Minimal White, settings kept.
        const char v2_full[] =
            "PNE_RENDER_CONFIG_V2\n42 7 2 0 0 10 20 30 0 0\n";
        assert(render_config_store_deserialize(
            &mig_store, v2_full, sizeof(v2_full) - 1));
        const auto v2_back = render_config_for_title(&mig_store, 42);
        assert(v2_back.menu_theme == MenuTheme::minimal_white);
        assert(v2_back.multiplier == 7 &&
               v2_back.mode == RenderMode::quality &&
               !v2_back.fps_counter);
        // 65 entries and a duplicate entry both fail closed.
        std::string big = "PNE_RENDER_CONFIG_V10\n";
        for (int i = 0; i < 65; ++i) {
            char line[128];
            std::snprintf(
                line, sizeof(line),
                "%d 4 1 1 1 50 100 50 0 0 0 0 100 1 1 2 1 85 0 4 5 1\n",
                1000 + i);
            big += line;
        }
        assert(!render_config_store_deserialize(
            &mig_store, big.data(), big.size()));
        assert(mig_store.count == 0);
        const char dup_text_in[] =
            "PNE_RENDER_CONFIG_V10\n"
            "42 4 1 1 1 50 100 50 0 0 0 0 100 1 1 2 1 85 0 4 5 1\n"
            "42 5 1 1 1 50 100 50 0 0 0 0 100 1 1 2 1 85 0 4 5 1\n";
        assert(!render_config_store_deserialize(
            &mig_store, dup_text_in, sizeof(dup_text_in) - 1));
        assert(mig_store.count == 0);

        // Full store: 64 per-game profiles list, + NEW GAME
        // is reachable, creating a 65th fails in the editor
        // without saving or evicting anything.
        RenderConfigStore full_store;
        for (int i = 0; i < 64; ++i) {
            assert(render_config_set(
                &full_store,
                universal_default_render_config(
                    static_cast<std::uint64_t>(1000 + i))));
        }
        assert(!render_config_set(
            &full_store, universal_default_render_config(9999)));
        RenderMenuState full_menu;
        assert(render_menu_open_tabs(&full_menu, &full_store));
        render_menu_update(&full_menu, &full_store,
                           RenderMenuAction::tab_next);
        assert(full_menu.per_game_count == 64);
        for (int i = 0; i < 64; ++i) {
            render_menu_update(&full_menu, &full_store,
                               RenderMenuAction::down);
        }
        assert(full_menu.per_game_cursor == 64);
        render_menu_update(&full_menu, &full_store,
                           RenderMenuAction::confirm);
        assert(full_menu.title_editor_open);
        const auto full_v = render_menu_update(
            &full_menu, &full_store, RenderMenuAction::confirm);
        assert(!full_v.saved && full_menu.title_editor_open);
        assert(full_store.count == 64);

        // Invalid numeric row values read "Invalid", and
        // the title-id codec clears its outputs on failure.
        TitleRenderConfig bad_values =
            universal_default_render_config(42);
        char value_buf[24];
        bad_values.multiplier = 11;
        assert(render_menu_row_value_text(
            bad_values, RenderMenuRow::multiplier, value_buf,
            sizeof(value_buf)));
        assert(std::string(value_buf) == "Invalid");
        bad_values.multiplier = 4;
        bad_values.sharpness = 200;
        assert(render_menu_row_value_text(
            bad_values, RenderMenuRow::sharpness, value_buf,
            sizeof(value_buf)));
        assert(std::string(value_buf) == "Invalid");
        bad_values.sharpness = 50;
        bad_values.temperature_alert_c = 30;
        assert(render_menu_row_value_text(
            bad_values, RenderMenuRow::temperature_alert,
            value_buf, sizeof(value_buf)));
        assert(std::string(value_buf) == "Invalid");
        std::uint64_t codec_key = 12345;
        assert(!title_key_from_title_id("bad", &codec_key));
        assert(codec_key == 0);
        char codec_id[10] = "CUSA12345";
        assert(!title_id_from_title_key(42, codec_id,
                                        sizeof(codec_id)));
        assert(codec_id[0] == '\0');

        // Inconsistent menu state (themes over the per-game
        // list, editor without tabs, bogus list keys) fails
        // closed instead of acting on a phantom profile.
        RenderConfigStore state_store;
        RenderMenuState state_menu;
        assert(render_menu_open_tabs(&state_menu, &state_store));
        render_menu_update(&state_menu, &state_store,
                           RenderMenuAction::tab_next);
        state_menu.themes_open = true;
        auto state_v = render_menu_update(
            &state_menu, &state_store, RenderMenuAction::confirm);
        assert(!state_v.open && state_v.plain_flip);
        assert(render_menu_open(&state_menu, &state_store, 42));
        state_menu.title_editor_open = true;
        state_v = render_menu_update(&state_menu, &state_store,
                                     RenderMenuAction::confirm);
        assert(!state_v.open && state_v.plain_flip);
        assert(render_menu_open_tabs(&state_menu, &state_store));
        render_menu_update(&state_menu, &state_store,
                           RenderMenuAction::tab_next);
        state_menu.per_game_count = 1;
        state_menu.per_game_keys[0] = kUniversalTitleKey;
        state_v = render_menu_update(&state_menu, &state_store,
                                     RenderMenuAction::confirm);
        assert(!state_v.open && state_v.plain_flip);
    }
    return 0;
}
