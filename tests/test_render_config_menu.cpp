// Per-title render config menu: multiplier 1x..10x, mode,
// FPS target/pacing, dynamic resolution, temporal strength,
// tile budget, sharpness, FPS counter, frame prediction.
// Saved per game, wired to scheduler/framebuffer, fail-closed.
#include "framebuffer_adapter.h"
#include "neural_toggle.h"
#include "render_config_menu.h"

#include <cassert>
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
    // Multiplier mapping/cost, monotonic, 1x = no work.
    assert(render_multiplier_max_scale(1) == SrScale::fallback);
    assert(render_multiplier_max_scale(2) == SrScale::x2);
    assert(render_multiplier_max_scale(4) == SrScale::x4);
    assert(render_multiplier_max_scale(8) == SrScale::x8);
    assert(render_multiplier_max_scale(10) == SrScale::x16);
    assert(render_multiplier_max_scale(0) == SrScale::fallback);
    assert(render_multiplier_max_scale(11) == SrScale::fallback);
    assert(render_multiplier_cost_factor(1) == 0);
    assert(render_multiplier_cost_factor(2) == 1);
    assert(render_multiplier_cost_factor(10) == 25);
    for (std::uint8_t m = 2; m < 10; ++m) {
        assert(render_multiplier_cost_factor(m) <=
               render_multiplier_cost_factor(m + 1));
    }
    assert(fps_target_frame_time_us(FpsTarget::fps30) == 33333);
    assert(fps_target_frame_time_us(FpsTarget::fps60) == 16667);
    assert(fps_target_frame_time_us(FpsTarget::unlocked) == 0);

    // Per-title store: defaults, isolation, full features.
    RenderConfigStore store;
    assert(render_config_for_title(&store, 42).multiplier == 1);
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
    assert(render_config_for_title(&store, 7).multiplier == 1);

    // Persistence V2 roundtrip; V1 parses; corrupt clears.
    char text[4096];
    const std::size_t needed =
        render_config_store_serialize(&store, text, sizeof(text));
    assert(needed > 0 && needed <= sizeof(text));
    RenderConfigStore loaded;
    assert(render_config_store_deserialize(&loaded, text, needed - 1));
    assert(render_config_for_title(&loaded, 42).multiplier == 8);
    assert(render_config_for_title(&loaded, 42).fps_counter);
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
    assert(render_config_for_title(&loaded, 42).multiplier == 1);

    // Menu navigation/selection across every row.
    RenderConfigStore menu_store;
    RenderMenuState menu;
    assert(!render_menu_open(&menu, &menu_store, 0));
    assert(render_menu_open(&menu, &menu_store, 42));
    auto v = render_menu_update(&menu, &menu_store, RenderMenuAction::none);
    assert(v.open && v.plain_flip && v.pending.multiplier == 1);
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
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(v.pending.fps_counter);
    render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(!v.pending.frame_prediction);
    // Back discards unsaved edits; saved multiplier stays 9.
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::back);
    assert(!v.open && !v.plain_flip && v.pending.mode == RenderMode::performance);  // preset save kept it
    assert(render_config_for_title(&menu_store, 42).multiplier == 9);
    // Reset row saves defaults.
    assert(render_menu_open(&menu, &menu_store, 42));
    for (int i = 0; i < 15; ++i) {
        render_menu_update(&menu, &menu_store, RenderMenuAction::down);
    }
    assert(menu.row == RenderMenuRow::reset_default);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::confirm);
    assert(v.saved && v.flush_temporal_cache && v.saved_config.multiplier == 1);
    render_menu_update(&menu, &menu_store, RenderMenuAction::back);
    v = render_menu_update(&menu, &menu_store, RenderMenuAction::right);
    assert(!v.open);  // closed menu is a no-op

    // Effective config: 1x / toggle OFF / menu open = plain.
    const auto base = base_config();
    auto eff = resolve_render_config(base, title(42, 1), toggle_on(), false);
    assert(eff.plain_flip && !eff.neural_allowed);
    assert(eff.adapter.schedule.budget == 0);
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
    return 0;
}
