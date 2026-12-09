// Frame Generator contract: Off/2x/Auto decision gates,
// fail-closed on every missing/unsafe signal, motion estimated
// from frame metadata only (no game motion vectors).
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>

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

FrameImageView image_view(const std::uint8_t* pixels,
                          std::uint32_t width, std::uint32_t height,
                          std::uint32_t stride_bytes) {
    FrameImageView view;
    view.pixels = pixels;
    view.width = width;
    view.height = height;
    view.stride_bytes = stride_bytes;
    view.format = FramePixelFormat::rgba8;
    return view;
}

FrameImageMutableView mutable_image_view(
    std::uint8_t* pixels, std::uint32_t width, std::uint32_t height,
    std::uint32_t stride_bytes) {
    FrameImageMutableView view;
    view.pixels = pixels;
    view.width = width;
    view.height = height;
    view.stride_bytes = stride_bytes;
    view.format = FramePixelFormat::rgba8;
    return view;
}

// 500/500 blend, 4px tiles, zero offset unless a test sets one.
FrameSynthesisRequest synth_request(const FrameImageView& previous,
                                    const FrameImageView& current,
                                    const FrameImageMutableView& out) {
    FrameSynthesisRequest request;
    request.previous = previous;
    request.current = current;
    request.output = out;
    request.tile_width_pixels = 4;
    request.tile_height_pixels = 4;
    request.previous_weight_permille = 500;
    request.current_weight_permille = 500;
    return request;
}

bool all_bytes(const std::uint8_t* pixels, std::size_t count,
               std::uint8_t value) {
    for (std::size_t i = 0; i < count; ++i) {
        if (pixels[i] != value) return false;
    }
    return true;
}

float float_from_bits(std::uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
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
    // Synthesis, zero offset: exact weighted blend of every
    // channel (alpha included), rounded to nearest.
    {
        const std::uint8_t previous[8] = {0, 100, 200, 255,
                                          10, 20, 30, 40};
        const std::uint8_t current[8] = {255, 100, 0, 0,
                                         30, 40, 50, 60};
        std::uint8_t out[8];
        std::memset(out, 0xAB, sizeof(out));
        auto request = synth_request(image_view(previous, 2, 1, 8),
                                     image_view(current, 2, 1, 8),
                                     mutable_image_view(out, 2, 1, 8));
        assert(frame_generator_synthesize(request) ==
               FrameSynthesisResult::ok);
        const std::uint8_t expected[8] = {128, 100, 100, 128,
                                          20, 30, 40, 50};
        assert(std::memcmp(out, expected, sizeof(out)) == 0);
        // Asymmetric weights: 250 previous / 750 current.
        request.previous_weight_permille = 250;
        request.current_weight_permille = 750;
        assert(frame_generator_synthesize(request) ==
               FrameSynthesisResult::ok);
        assert(out[0] == 191);  // 0.25*0 + 0.75*255 = 191.25
        assert(out[2] == 50);   // 0.25*200 + 0.75*0
    }
    // Synthesis, half-step translation: camera moved right, so
    // content shifted left 2px previous->current; with a 1px
    // half-step (0.25 tiles * 4px) the midway frame is the
    // pattern shifted left 1px, and both warped samples agree.
    {
        std::uint8_t previous[32];
        std::uint8_t current[32];
        for (std::uint32_t x = 0; x < 8; ++x) {
            for (int c = 0; c < 4; ++c) {
                previous[x * 4 + c] =
                    static_cast<std::uint8_t>(x * 30);
                const std::uint32_t shifted = x + 2 < 8 ? x + 2 : 7;
                current[x * 4 + c] =
                    static_cast<std::uint8_t>(shifted * 30);
            }
        }
        std::uint8_t out[32];
        const std::uint8_t* previous_ro = previous;
        const std::uint8_t* current_ro = current;
        auto request = synth_request(image_view(previous_ro, 8, 1, 32),
                                     image_view(current_ro, 8, 1, 32),
                                     mutable_image_view(out, 8, 1, 32));
        request.offset_x_tiles = 0.25f;
        assert(frame_generator_synthesize(request) ==
               FrameSynthesisResult::ok);
        // Interior only: at x=0 the current-frame sample falls
        // outside the frame and edge replication takes over.
        for (std::uint32_t x = 1; x < 6; ++x) {
            assert(out[x * 4] ==
                   static_cast<std::uint8_t>((x + 1) * 30));
        }
        // Zero offset over identical frames reproduces them.
        request.current = image_view(previous_ro, 8, 1, 32);
        request.offset_x_tiles = 0.0f;
        assert(frame_generator_synthesize(request) ==
               FrameSynthesisResult::ok);
        assert(std::memcmp(out, previous, sizeof(out)) == 0);
    }
    // Synthesis, subpixel offset + vertical axis + stride
    // padding: 0.5px vertical half-step averages adjacent rows;
    // padding bytes are neither read as pixels nor written.
    {
        // 1x3, stride 8 (4 padding bytes per row).
        const std::uint8_t previous[24] = {0, 0, 0, 255, 9, 9, 9, 9,
                                           100, 100, 100, 255, 9, 9,
                                           9, 9, 200, 200, 200, 255,
                                           9, 9, 9, 9};
        std::uint8_t out[24];
        std::memset(out, 0xAB, sizeof(out));
        auto request = synth_request(image_view(previous, 1, 3, 8),
                                     image_view(previous, 1, 3, 8),
                                     mutable_image_view(out, 1, 3, 8));
        request.offset_y_tiles = 0.125f;  // 0.125 * 4px = 0.5px
        assert(frame_generator_synthesize(request) ==
               FrameSynthesisResult::ok);
        // Row 1: previous sampled at 1.5 -> 150, current at
        // 0.5 -> 50; 500/500 blend -> 100 (the unshifted row).
        assert(out[8] == 100 && out[11] == 255);
        assert(out[4] == 0xAB && out[12] == 0xAB);  // padding kept
    }
    // Synthesis fail-closed: every invalid input is rejected
    // and the output buffer is left byte-for-byte untouched.
    {
        const std::uint8_t previous[16] = {};
        const std::uint8_t current[16] = {};
        std::uint8_t out[16];
        const auto base = [&]() {
            std::memset(out, 0xAB, sizeof(out));
            return synth_request(image_view(previous, 2, 2, 8),
                                 image_view(current, 2, 2, 8),
                                 mutable_image_view(out, 2, 2, 8));
        };
        const auto expect_rejected =
            [&](const FrameSynthesisRequest& request,
                FrameSynthesisResult result) {
                assert(frame_generator_synthesize(request) == result);
                assert(all_bytes(out, sizeof(out), 0xAB));
            };
        auto request = base();
        request.previous.pixels = nullptr;
        expect_rejected(request,
                        FrameSynthesisResult::invalid_argument);
        request = base();
        request.output.pixels = nullptr;
        expect_rejected(request,
                        FrameSynthesisResult::invalid_argument);
        request = base();
        request.previous.width = 0;
        expect_rejected(request,
                        FrameSynthesisResult::invalid_argument);
        request = base();
        request.current.stride_bytes = 7;  // < 2px * 4
        expect_rejected(request,
                        FrameSynthesisResult::invalid_argument);
        request = base();
        request.previous.format = FramePixelFormat::unknown;
        expect_rejected(request, FrameSynthesisResult::invalid_format);
        request = base();
        request.output.format =
            static_cast<FramePixelFormat>(7);
        expect_rejected(request, FrameSynthesisResult::invalid_format);
        request = base();
        request.current.width = 4;
        request.current.stride_bytes = 16;
        expect_rejected(request,
                        FrameSynthesisResult::geometry_mismatch);
        request = base();
        request.output.height = 1;
        expect_rejected(request,
                        FrameSynthesisResult::geometry_mismatch);
        request = base();
        request.previous_weight_permille = 500;
        request.current_weight_permille = 499;  // sum != 1000
        expect_rejected(request, FrameSynthesisResult::invalid_weights);
        request = base();
        request.previous_weight_permille = 1001;
        request.current_weight_permille = 0;
        expect_rejected(request, FrameSynthesisResult::invalid_weights);
        request = base();
        request.offset_x_tiles = float_from_bits(0x7fc00000u);  // NaN
        expect_rejected(request, FrameSynthesisResult::invalid_offset);
        request = base();
        request.offset_y_tiles = float_from_bits(0x7f800000u);  // inf
        expect_rejected(request, FrameSynthesisResult::invalid_offset);
        request = base();
        request.offset_x_tiles = 1.5f;  // beyond half-step cap
        expect_rejected(request, FrameSynthesisResult::invalid_offset);
        request = base();
        request.offset_x_tiles = 0.25f;
        request.tile_width_pixels = 0;  // unscaled offset
        expect_rejected(request, FrameSynthesisResult::invalid_offset);
        request = base();
        request.offset_x_tiles = 0.5f;  // 0.5 * 4px = width (2px)
        expect_rejected(request, FrameSynthesisResult::invalid_offset);
        request = base();
        request.output.pixels =
            const_cast<std::uint8_t*>(previous);  // aliases input
        expect_rejected(request,
                        FrameSynthesisResult::output_aliases_input);
        assert(frame_synthesis_result_string(
                   FrameSynthesisResult::ok)[0] == 'o');
    }
    // Synthesis from a decision: a blocked decision never
    // synthesizes; a generating decision supplies the decided
    // half-step offset (0.25 tiles) and 500/500 weights.
    {
        const std::uint8_t previous[32] = {};
        std::uint8_t current[32];
        std::memset(current, 200, sizeof(current));
        std::uint8_t out[32];
        std::memset(out, 0xAB, sizeof(out));
        FrameGeneratorState state;
        const auto blocked_decision = frame_generator_evaluate(
            &state, config(FrameGeneratorMode::off), good_input());
        assert(frame_generator_synthesize(
                   blocked_decision, image_view(previous, 8, 1, 32),
                   image_view(static_cast<const std::uint8_t*>(current), 8, 1, 32),
                   mutable_image_view(out, 8, 1, 32), 4, 4) ==
               FrameSynthesisResult::decision_blocked);
        assert(all_bytes(out, sizeof(out), 0xAB));
        const auto decision = frame_generator_evaluate(
            &state, config(FrameGeneratorMode::x2), good_input());
        assert(decision.generate && decision.offset_x_tiles == 0.25f);
        assert(frame_generator_synthesize(
                   decision, image_view(previous, 8, 1, 32),
                   image_view(static_cast<const std::uint8_t*>(current), 8, 1, 32),
                   mutable_image_view(out, 8, 1, 32), 4, 4) ==
               FrameSynthesisResult::ok);
        assert(out[0] == 100);  // interior: 500/500 of 0 and 200
        // Same decision, unknown tile size: fail closed.
        std::memset(out, 0xAB, sizeof(out));
        assert(frame_generator_synthesize(
                   decision, image_view(previous, 8, 1, 32),
                   image_view(static_cast<const std::uint8_t*>(current), 8, 1, 32),
                   mutable_image_view(out, 8, 1, 32), 0, 4) ==
               FrameSynthesisResult::invalid_offset);
        assert(all_bytes(out, sizeof(out), 0xAB));
    }
    return 0;
}
