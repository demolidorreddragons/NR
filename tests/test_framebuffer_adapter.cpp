// Framebuffer adapter + temporal reconstruction contract:
// fail-closed plain flip, cache invalidation, deadline budget.
#include "framebuffer_adapter.h"

#include <cassert>
#include <cmath>

using namespace pne::gcn8;

namespace {

FbFrameDesc desc() {
    FbFrameDesc d;
    d.width = 1920;
    d.height = 1080;
    d.tile_width = 480;
    d.tile_height = 540;  // 4x2 = 8 tiles
    d.bytes_per_pixel = 4;
    d.stride_bytes = 1920ull * 4;
    d.checkerboard_phase = 0;
    d.frame_index = 10;
    d.timestamp_us = 100000;
    return d;
}

FbAdapterConfig config() {
    FbAdapterConfig c;
    c.schedule.budget = 1000;
    c.schedule.max_scale = SrScale::x4;
    c.schedule.min_importance = 0.05f;
    c.cost_per_budget_unit_us = 100;
    c.deadline_reserve_us = 500;
    c.max_cache_age_frames = 8;
    return c;
}

void fill_tiles(SrTileInput* tiles, std::uint64_t* hashes, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        tiles[i].visibility = 1.0f;
        tiles[i].detail = 1.0f;
        tiles[i].motion = 0.0f;
        tiles[i].cache_valid = false;
        hashes[i] = 1000 + i;
    }
}

FbFrameInput input(const FbFrameDesc& d, const SrTileInput* tiles,
                   const std::uint64_t* hashes) {
    FbFrameInput in;
    in.desc = d;
    in.tiles = tiles;
    in.content_hashes = hashes;
    in.tile_count = 8;
    in.prediction_confidence = 0.9f;
    in.scores_are_actual = true;
    in.now_us = 100000;
    in.flip_deadline_us = 116667;
    return in;
}

}  // namespace

int main() {
    SrTileInput tiles[8];
    std::uint64_t hashes[8];
    fill_tiles(tiles, hashes, 8);
    FbTemporalCacheEntry cache[8] = {};
    FbFrameDesc cache_desc;
    FbTilePlan out[8];

    // Grid math incl. partial edge tiles; bad geometry rejected.
    std::uint32_t gw = 0, gh = 0;
    assert(fb_tile_grid(desc(), &gw, &gh) && gw == 4 && gh == 2);
    FbFrameDesc bad = desc();
    bad.stride_bytes = 100;
    assert(!fb_tile_grid(bad, &gw, &gh));
    bad = desc();
    bad.checkerboard_phase = 7;
    assert(!fb_tile_grid(bad, &gw, &gh));

    // First frame: all neural at x4, cache recorded.
    auto v = plan_framebuffer_frame(input(desc(), tiles, hashes), config(),
                                    cache, &cache_desc, out, 8);
    assert(v.kind == FbFrameKind::composite && v.error == FbAdapterError::none);
    assert(v.stats.neural_tiles == 8 && v.stats.cache_tiles == 0);
    assert(v.stats.deadline_met && v.stats.budget_spent == 32);
    assert(cache[0].valid && cache[0].scale == SrScale::x4);

    // Same content next frame: free temporal reuse, zero budget.
    FbFrameDesc d2 = desc();
    d2.frame_index = 11;
    v = plan_framebuffer_frame(input(d2, tiles, hashes), config(), cache,
                               &cache_desc, out, 8);
    assert(v.stats.cache_tiles == 8 && v.stats.budget_spent == 0);
    assert(out[0].action == FbTileAction::from_cache);

    // Changed hash / wrong checkerboard phase: no reuse credit.
    hashes[0] = 9999;
    v = plan_framebuffer_frame(input(d2, tiles, hashes), config(), cache,
                               &cache_desc, out, 8);
    assert(v.stats.cache_tiles == 7 && v.stats.neural_tiles == 1);
    hashes[0] = 1000;
    FbFrameDesc dphase = d2;
    dphase.checkerboard_phase = 1;
    v = plan_framebuffer_frame(input(dphase, tiles, hashes), config(), cache,
                               &cache_desc, out, 8);
    assert(v.stats.cache_tiles == 0);

    // Scene cut flushes; predicted-only scores fail closed plain,
    // actual scores may enhance with an empty cache.
    FbFrameInput cut = input(d2, tiles, hashes);
    cut.scene_cut = true;
    cut.scores_are_actual = false;
    cut.prediction_confidence = 0.0f;
    v = plan_framebuffer_frame(cut, config(), cache, &cache_desc, out, 8);
    assert(v.kind == FbFrameKind::plain_flip);
    assert(v.stats.cache_invalidated == 8);
    assert(out[0].action == FbTileAction::plain);
    cut.scores_are_actual = true;
    v = plan_framebuffer_frame(cut, config(), cache, &cache_desc, out, 8);
    assert(v.kind == FbFrameKind::composite && v.stats.cache_tiles == 0);
    assert(v.stats.neural_tiles == 8);

    // Resolution change flushes the temporal cache.
    FbFrameDesc dres = desc();
    dres.width = 1280;
    dres.height = 720;
    dres.tile_width = 320;
    dres.tile_height = 360;
    dres.stride_bytes = 1280ull * 4;
    dres.frame_index = 12;
    v = plan_framebuffer_frame(input(dres, tiles, hashes), config(), cache,
                               &cache_desc, out, 8);
    assert(v.stats.cache_invalidated == 8 && v.stats.cache_tiles == 0);

    // Deadline shrinks budget: 900us usable / 100us = 9 units:
    // two x4 tiles (8) plus one downgraded x2 (1), rest plain.
    fb_temporal_cache_flush(cache, 8);
    cache_desc = desc();
    FbFrameInput tight = input(desc(), tiles, hashes);
    tight.flip_deadline_us = tight.now_us + 1400;  // 900 usable
    v = plan_framebuffer_frame(tight, config(), cache, &cache_desc, out, 8);
    assert(v.kind == FbFrameKind::composite);
    assert(v.stats.budget_allowed == 9 && v.stats.budget_spent <= 9);
    assert(v.stats.deadline_met);
    assert(v.stats.neural_tiles == 3 && v.stats.plain_tiles == 5);
    assert(v.stats.budget_spent == 9);

    // Past deadline / uncalibrated cost / NaN score: plain flip.
    FbFrameInput late = input(desc(), tiles, hashes);
    late.flip_deadline_us = late.now_us;
    v = plan_framebuffer_frame(late, config(), cache, &cache_desc, out, 8);
    assert(v.kind == FbFrameKind::plain_flip);
    assert(v.error == FbAdapterError::bad_deadline);
    FbAdapterConfig uncal = config();
    uncal.cost_per_budget_unit_us = 0;
    v = plan_framebuffer_frame(input(desc(), tiles, hashes), uncal, cache,
                               &cache_desc, out, 8);
    assert(v.kind == FbFrameKind::plain_flip);
    tiles[3].detail = NAN;
    v = plan_framebuffer_frame(input(desc(), tiles, hashes), config(), cache,
                               &cache_desc, out, 8);
    assert(v.kind == FbFrameKind::plain_flip);
    assert(v.error == FbAdapterError::bad_scores);
    tiles[3].detail = 1.0f;

    // Stale cache age earns no reuse.
    fb_temporal_cache_flush(cache, 8);
    cache_desc = desc();
    v = plan_framebuffer_frame(input(desc(), tiles, hashes), config(), cache,
                               &cache_desc, out, 8);
    assert(v.stats.neural_tiles == 8);
    FbFrameDesc dold = desc();
    dold.frame_index = 10 + 99;
    v = plan_framebuffer_frame(input(dold, tiles, hashes), config(), cache,
                               &cache_desc, out, 8);
    assert(v.stats.cache_tiles == 0);

    // Metrics: rates, p95 bucket, stability recommendation.
    FbMetrics m;
    FbFrameVerdict ok;
    ok.kind = FbFrameKind::composite;
    ok.stats.neural_tiles = 4;
    ok.stats.cache_tiles = 4;
    for (int i = 0; i < 20; ++i) {
        fb_metrics_record(&m, ok, 16000, 0, 0, 0.1f);
    }
    auto s = fb_metrics_summarize(m, 16667);
    assert(s.plain_flip_rate == 0.0 && s.cache_hit_rate == 0.5);
    assert(s.frame_time_p95_bucket_ceiling_us == 16667);
    assert(!s.recommend_plain_flip);
    assert(std::abs(s.mean_prediction_error - 0.1) < 1e-6);
    FbFrameVerdict plain;
    plain.kind = FbFrameKind::plain_flip;
    plain.stats.plain_tiles = 8;
    fb_metrics_record(&m, plain, 40000, 200000, 116667, -1.0f);
    s = fb_metrics_summarize(m, 16667);
    assert(m.deadline_misses == 1 && s.recommend_plain_flip);
    assert(m.max_consecutive_plain_flips == 1);

    return 0;
}
