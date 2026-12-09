// Frame Generator contract: Off/2x/Auto decision gates,
// fail-closed on every missing/unsafe signal, motion estimated
// from frame metadata only (no game motion vectors).
#include <cassert>
#include <cstdint>

#include "frame_generator.h"

using namespace pne::gcn8;

namespace {

// Consistent slow camera drift: velocity 0.5 tiles/frame,
// zero acceleration -> confidence 1.0 with 3+ samples.
SrFlipSample samples[4] = {
    {1000000, 0.0f, 0.0f},
    {1033333, 0.5f, 0.0f},
    {1066666, 1.0f, 0.0f},
    {1099999, 1.5f, 0.0f},
};

FrameGeneratorConfig config(FrameGeneratorMode mode) {
    FrameGeneratorConfig c;
    c.mode = mode;
    c.temperature_limit_c_x10 = 850;
    c.cost_per_generated_frame_us = 4000;  // calibrated
    return c;
}

// 30 FPS real frames, valid pair, stable pacing, toggle ON.
FrameGeneratorInput good_input() {
    FrameGeneratorInput in;
    in.toggle_enabled = true;
    in.menu_open = false;
    in.pair.previous_valid = true;
    in.pair.current_valid = true;
    in.pair.previous_timestamp_us = 1066666;
    in.pair.current_timestamp_us = 1099999;  // 33333 us
    in.pair.previous_width = in.pair.current_width = 1920;
    in.pair.previous_height = in.pair.current_height = 1080;
    in.motion_samples = samples;
    in.motion_sample_count = 4;
    in.pacing.sample_count = 120;
    in.pacing.frame_time_p50_us = 33333;
    in.pacing.frame_time_p95_us = 34000;
    in.pacing.frame_time_max_us = 36000;
    in.temperature = TemperatureSample{true, 720};  // 72.0 C
    in.time_until_deadline_us = 12000;
    return in;
}

void expect_blocked(FrameGeneratorBlocker blocker,
                    const FrameGeneratorConfig& cfg,
                    const FrameGeneratorInput& in) {
    FrameGeneratorState state;
    const auto d = frame_generator_evaluate(&state, cfg, in);
    assert(!d.generate && d.plain_flip);
    assert(d.blocker == blocker);
    assert(state.generated == 0 && state.blocked == 1);
    assert(state.eligible_streak == 0);
}

}  // namespace

int main() {
    // Explicit 2x: 30 real -> 60 presented, half-step offset.
    {
        FrameGeneratorState state;
        const auto d = frame_generator_evaluate(
            &state, config(FrameGeneratorMode::x2), good_input());
        assert(d.generate && !d.plain_flip);
        assert(d.blocker == FrameGeneratorBlocker::none);
        assert(d.confidence > 0.99f);
        assert(d.velocity_x_tiles == 0.5f);
        assert(d.offset_x_tiles == 0.25f);
        assert(d.previous_weight_permille == 500);
        assert(d.current_weight_permille == 500);
        assert(d.frame_interval_us == 33333);
        assert(d.presentation_interval_us == 16666);
        assert(d.presented_fps_x10 == 600);
        assert(d.cost_us == 4000);
        assert(d.temperature_known);
        assert(state.generated == 1 && state.evaluated == 1);
    }
    // Auto: warms up for 30 eligible frames, then generates;
    // a blocker resets the streak.
    {
        FrameGeneratorState state;
        FrameGeneratorDecision d;
        for (std::uint32_t i = 0;
             i < kFrameGenAutoWarmupFrames - 1; ++i) {
            d = frame_generator_evaluate(
                &state, config(FrameGeneratorMode::automatic),
                good_input());
            assert(!d.generate && d.plain_flip);
            assert(d.blocker ==
                   FrameGeneratorBlocker::auto_warming_up);
        }
        d = frame_generator_evaluate(
            &state, config(FrameGeneratorMode::automatic),
            good_input());
        assert(d.generate);
        auto bad = good_input();
        bad.pair.scene_cut = true;
        d = frame_generator_evaluate(
            &state, config(FrameGeneratorMode::automatic), bad);
        assert(!d.generate && state.eligible_streak == 0);
        d = frame_generator_evaluate(
            &state, config(FrameGeneratorMode::automatic),
            good_input());
        assert(!d.generate);  // warming up again
    }
    // Mode/toggle/menu gates.
    expect_blocked(FrameGeneratorBlocker::mode_off,
                   config(FrameGeneratorMode::off), good_input());
    {
        auto in = good_input();
        in.toggle_enabled = false;
        expect_blocked(FrameGeneratorBlocker::toggle_off,
                       config(FrameGeneratorMode::x2), in);
        in = good_input();
        in.menu_open = true;
        expect_blocked(FrameGeneratorBlocker::menu_open,
                       config(FrameGeneratorMode::x2), in);
    }
    // No valid pair / geometry change / scene cut.
    {
        auto in = good_input();
        in.pair.previous_valid = false;
        expect_blocked(FrameGeneratorBlocker::no_frame_pair,
                       config(FrameGeneratorMode::x2), in);
        in = good_input();
        in.pair.current_timestamp_us = in.pair.previous_timestamp_us;
        expect_blocked(FrameGeneratorBlocker::no_frame_pair,
                       config(FrameGeneratorMode::x2), in);
        in = good_input();
        in.pair.current_width = 1280;  // dynamic-res step
        expect_blocked(FrameGeneratorBlocker::geometry_mismatch,
                       config(FrameGeneratorMode::x2), in);
        in = good_input();
        in.pair.scene_cut = true;
        expect_blocked(FrameGeneratorBlocker::scene_cut,
                       config(FrameGeneratorMode::x2), in);
    }
    // Low confidence: no history, and violent acceleration.
    {
        auto in = good_input();
        in.motion_samples = nullptr;
        in.motion_sample_count = 0;
        expect_blocked(FrameGeneratorBlocker::low_confidence,
                       config(FrameGeneratorMode::x2), in);
        SrFlipSample wild[3] = {{0, 0.0f, 0.0f},
                                {33333, 0.1f, 0.0f},
                                {66666, 1.5f, 0.0f}};
        in = good_input();
        in.motion_samples = wild;
        in.motion_sample_count = 3;
        expect_blocked(FrameGeneratorBlocker::low_confidence,
                       config(FrameGeneratorMode::x2), in);
        // Velocity-only history (confidence 0.6) passes 2x
        // floor but not the stricter Auto floor.
        in = good_input();
        in.motion_sample_count = 2;
        FrameGeneratorState state;
        assert(frame_generator_evaluate(
                   &state, config(FrameGeneratorMode::x2), in)
                   .generate);
        expect_blocked(FrameGeneratorBlocker::low_confidence,
                       config(FrameGeneratorMode::automatic), in);
    }
    // Motion too fast to interpolate credibly.
    {
        SrFlipSample fast[3] = {{0, 0.0f, 0.0f},
                                {33333, 3.0f, 0.0f},
                                {66666, 6.0f, 0.0f}};
        auto in = good_input();
        in.motion_samples = fast;
        in.motion_sample_count = 3;
        expect_blocked(FrameGeneratorBlocker::motion_too_fast,
                       config(FrameGeneratorMode::x2), in);
    }
    // Pacing: unstable evidence blocks both; missing evidence
    // blocks Auto only.
    {
        auto in = good_input();
        in.pacing.frame_time_p95_us = 60000;  // > 1.5x interval
        expect_blocked(FrameGeneratorBlocker::pacing_unstable,
                       config(FrameGeneratorMode::x2), in);
        in = good_input();
        in.pacing = FlipPacing{};
        expect_blocked(FrameGeneratorBlocker::pacing_unstable,
                       config(FrameGeneratorMode::automatic), in);
        FrameGeneratorState state;
        assert(frame_generator_evaluate(
                   &state, config(FrameGeneratorMode::x2), in)
                   .generate);
    }
    // Temperature: over limit and invalid block; absent is
    // unknown-but-allowed and reported as such.
    {
        auto in = good_input();
        in.temperature = TemperatureSample{true, 850};  // at limit
        expect_blocked(FrameGeneratorBlocker::temperature_limit,
                       config(FrameGeneratorMode::x2), in);
        in.temperature = TemperatureSample{true, 2000};  // implausible
        expect_blocked(FrameGeneratorBlocker::temperature_invalid,
                       config(FrameGeneratorMode::x2), in);
        in.temperature = TemperatureSample{};
        FrameGeneratorState state;
        const auto d = frame_generator_evaluate(
            &state, config(FrameGeneratorMode::x2), in);
        assert(d.generate && !d.temperature_known);
        assert(temperature_sample_valid(TemperatureSample{true, 720}));
        assert(!temperature_sample_valid(TemperatureSample{}));
        assert(!temperature_sample_valid(
            TemperatureSample{true, kTemperatureMaxCx10 + 1}));
    }
    // Deadline/budget: uncalibrated, over remaining time, and
    // over the half-interval all block.
    {
        auto cfg = config(FrameGeneratorMode::x2);
        cfg.cost_per_generated_frame_us = 0;
        expect_blocked(FrameGeneratorBlocker::deadline_exceeded, cfg,
                       good_input());
        auto in = good_input();
        in.time_until_deadline_us = 3999;
        expect_blocked(FrameGeneratorBlocker::deadline_exceeded,
                       config(FrameGeneratorMode::x2), in);
        cfg = config(FrameGeneratorMode::x2);
        cfg.cost_per_generated_frame_us = 17000;  // > 33333/2
        in = good_input();
        in.time_until_deadline_us = 30000;
        expect_blocked(FrameGeneratorBlocker::deadline_exceeded, cfg,
                       in);
    }
    // Invalid config / null state fail closed.
    {
        auto cfg = config(FrameGeneratorMode::x2);
        cfg.temperature_limit_c_x10 = kTemperatureMaxCx10 + 1;
        expect_blocked(FrameGeneratorBlocker::invalid_config, cfg,
                       good_input());
        const auto d = frame_generator_evaluate(
            nullptr, config(FrameGeneratorMode::x2), good_input());
        assert(!d.generate && d.plain_flip);
    }
    return 0;
}
