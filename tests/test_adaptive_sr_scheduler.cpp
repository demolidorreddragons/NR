// Host tests for the adaptive SR tile scheduler contract.
#include <cassert>
#include <cstdint>
#include <cstdio>

#include "adaptive_sr_scheduler.h"

using namespace pne::gcn8;

static SrTileInput tile(float vis, float motion, float detail,
                        bool cache = false) {
    SrTileInput t;
    t.visibility = vis;
    t.motion = motion;
    t.detail = detail;
    t.cache_valid = cache;
    return t;
}

int main() {
    // Importance ordering: visible+detailed+still beats invisible.
    assert(sr_tile_importance(tile(1, 0, 1)) >
           sr_tile_importance(tile(0, 0, 1)));
    assert(sr_tile_importance(tile(1, 0, 1)) >
           sr_tile_importance(tile(1, 1, 1)));
    assert(sr_tile_importance(tile(2, -1, 5)) <= 1.0f);  // clamped

    // Chained scale costs include the second pass on enlarged area.
    assert(sr_scale_cost(SrScale::x8) == 8);
    assert(sr_scale_cost(SrScale::x16) == 20);

    // The frame-headroom budget is respected; downgrade scale
    // before skipping tiles so coverage degrades smoothly.
    {
        SrTileInput tiles[3] = {tile(1, 0, 1), tile(1, 0, 0.5f),
                                tile(1, 0, 0.1f)};
        SrTileDecision out[3];
        std::uint32_t spent = 0;
        SrScheduleConfig cfg;
        cfg.budget = 5;  // one x4 (4) + one x2 (1), third falls back
        cfg.max_scale = SrScale::x4;
        assert(schedule_adaptive_sr_tiles(tiles, 3, cfg, out, &spent) ==
               SrScheduleError::none);
        assert(spent == 5);
        assert(out[0].scale == SrScale::x4);
        assert(out[1].scale == SrScale::x2);
        assert(out[2].scale == SrScale::fallback);
    }

    // Cache reuse is free and does not consume budget.
    {
        SrTileInput tiles[2] = {tile(1, 0, 1, true), tile(1, 0, 1)};
        SrTileDecision out[2];
        std::uint32_t spent = 0;
        SrScheduleConfig cfg;
        cfg.budget = 4;
        cfg.max_scale = SrScale::x4;
        assert(schedule_adaptive_sr_tiles(tiles, 2, cfg, out, &spent) ==
               SrScheduleError::none);
        assert(out[0].from_cache);
        assert(out[1].scale == SrScale::x4);
        assert(spent == 4);
    }

    // Zero budget: everything falls back, nothing spent, no stall.
    {
        SrTileInput tiles[1] = {tile(1, 0, 1)};
        SrTileDecision out[1];
        std::uint32_t spent = 99;
        SrScheduleConfig cfg;
        cfg.budget = 0;
        assert(schedule_adaptive_sr_tiles(tiles, 1, cfg, out, &spent) ==
               SrScheduleError::none);
        assert(out[0].scale == SrScale::fallback);
        assert(spent == 0);
    }

    // max_scale caps chaining even with budget to spare.
    {
        SrTileInput tiles[1] = {tile(1, 0, 1)};
        SrTileDecision out[1];
        SrScheduleConfig cfg;
        cfg.budget = 1000;
        cfg.max_scale = SrScale::x2;
        assert(schedule_adaptive_sr_tiles(tiles, 1, cfg, out, nullptr) ==
               SrScheduleError::none);
        assert(out[0].scale == SrScale::x2);
    }

    // Invisible tiles are skipped regardless of budget.
    {
        SrTileInput tiles[1] = {tile(0, 0, 1)};
        SrTileDecision out[1];
        SrScheduleConfig cfg;
        cfg.budget = 1000;
        cfg.max_scale = SrScale::x16;
        assert(schedule_adaptive_sr_tiles(tiles, 1, cfg, out, nullptr) ==
               SrScheduleError::none);
        assert(out[0].scale == SrScale::fallback);
    }

    // Error paths fail closed.
    {
        SrTileDecision out[1];
        SrScheduleConfig cfg;
        assert(schedule_adaptive_sr_tiles(nullptr, 1, cfg, out, nullptr) ==
               SrScheduleError::null_tiles);
        SrTileInput tiles[1] = {tile(1, 0, 1)};
        assert(schedule_adaptive_sr_tiles(tiles, 1, cfg, nullptr, nullptr) ==
               SrScheduleError::null_output);
    }

    // No artificial low-resource ceiling: when the measured frame
    // headroom affords it, every important tile gets the maximum
    // chained scale (full-quality form, sized by the PS4 Pro and
    // the title's frame budget, not by a fixed CPU/RAM cap).
    {
        SrTileInput tiles[4] = {tile(1, 0, 1), tile(1, 0, 0.8f),
                                tile(1, 0, 0.6f), tile(1, 0, 0.4f)};
        SrTileDecision out[4];
        std::uint32_t spent = 0;
        SrScheduleConfig cfg;
        cfg.budget = 4 * sr_scale_cost(SrScale::x16);
        cfg.max_scale = SrScale::x16;
        assert(schedule_adaptive_sr_tiles(tiles, 4, cfg, out, &spent) ==
               SrScheduleError::none);
        for (const SrTileDecision& d : out) {
            assert(d.scale == SrScale::x16);
            assert(!d.from_cache);
        }
        assert(spent == cfg.budget);
    }

    std::printf("adaptive_sr_scheduler: all tests passed\n");
    return 0;
}
