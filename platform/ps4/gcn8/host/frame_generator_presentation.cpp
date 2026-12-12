#include "frame_generator_presentation.h"

namespace pne::gcn8 {
namespace {

constexpr std::int32_t kFmtA2R10G10B10 =
    static_cast<std::int32_t>(0x88000000u);

bool surface_equal(const DisplaySurface& a,
                   const DisplaySurface& b) noexcept {
    return a.pixel_format == b.pixel_format &&
           a.tiling_mode == b.tiling_mode && a.width == b.width &&
           a.height == b.height && a.pitch == b.pitch;
}

bool index_in_range(std::int32_t index,
                    std::uint32_t count) noexcept {
    return index >= 0 &&
           static_cast<std::uint32_t>(index) < count;
}

// Byte-range overlap without assuming either buffer is valid
// beyond its declared extent; sizes are caller-declared.
bool ranges_overlap(const void* a, std::uint64_t a_bytes,
                    const void* b, std::uint64_t b_bytes) noexcept {
    const std::uint64_t a0 =
        static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(a));
    const std::uint64_t b0 =
        static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(b));
    return a0 < b0 + b_bytes && b0 < a0 + a_bytes;
}

bool a2r10_view_valid(const A2R10ImageView& v) noexcept {
    return v.pixels && v.width && v.height &&
           v.pitch_pixels >= v.width;
}
bool a2r10_view_valid(const A2R10ImageMutableView& v) noexcept {
    return v.pixels && v.width && v.height &&
           v.pitch_pixels >= v.width;
}
std::uint64_t a2r10_bytes(std::uint32_t pitch,
                          std::uint32_t height) noexcept {
    return static_cast<std::uint64_t>(pitch) * height * 4u;
}

std::uint32_t blend10(std::uint32_t prev, std::uint32_t curr,
                      std::uint32_t prev_w,
                      std::uint32_t curr_w) noexcept {
    return (prev * prev_w + curr * curr_w + 500u) / 1000u;
}

std::uint32_t clamp_coord(std::int64_t v,
                          std::uint32_t extent) noexcept {
    if (v < 0) return 0;
    if (v >= static_cast<std::int64_t>(extent)) return extent - 1;
    return static_cast<std::uint32_t>(v);
}

}  // namespace

FrameGenPresentationVerdict frame_generator_presentation_evaluate(
    const FrameGenPresentationInput& in) noexcept {
    const bool substitute =
        in.mode ==
        FrameGenPresentationMode::substitute_next_flip;
    // Midpoint has no executor and never authorizes. Substitute
    // mode's executor is the plugin hook substitution; its
    // blocker is cleared only by the executed proof below.
    std::uint32_t blockers =
        substitute ? 0u
                   : frame_gen_presentation_blocker_bit(
                         FrameGenPresentationBlocker::
                             presentation_executor_unimplemented);
    const auto add = [&blockers](FrameGenPresentationBlocker b) {
        blockers |= frame_gen_presentation_blocker_bit(b);
    };

    const FrameGenDisplayIdentityEvidence& id = in.identity;
    const std::uint64_t generation = id.registration_generation;

    // Display surface: qualified and specifically A2R10G10B10
    // (the evidenced real format; A8R8G8B8 is qualified for the
    // overlay but is not this contract's synthesis format).
    const bool surface_ok =
        display_surface_qualified(id.surface) &&
        id.surface.pixel_format == kFmtA2R10G10B10;
    if (!surface_ok)
        add(FrameGenPresentationBlocker::display_surface_unqualified);

    if (!id.scanout_identity_proven || !id.layout_proven ||
        generation == 0 || id.registered_buffer_count == 0 ||
        id.registered_buffer_count > 0x7fffffffu ||
        !index_in_range(id.display_buffer_index,
                        id.registered_buffer_count))
        add(FrameGenPresentationBlocker::display_identity_unproven);

    // Coherent two-frame capture.
    const FrameGenCapturedFrameEvidence& prev = in.capture.previous;
    const FrameGenCapturedFrameEvidence& curr = in.capture.current;
    bool capture_ok =
        prev.capture_complete && prev.coherent &&
        curr.capture_complete && curr.coherent && generation != 0 &&
        prev.registration_generation == generation &&
        curr.registration_generation == generation &&
        surface_equal(prev.surface, id.surface) &&
        surface_equal(curr.surface, id.surface) &&
        index_in_range(prev.buffer_index, id.registered_buffer_count) &&
        index_in_range(curr.buffer_index, id.registered_buffer_count) &&
        prev.buffer_index != curr.buffer_index &&
        curr.sequence == prev.sequence + 1 && prev.sequence != 0 &&
        curr.timestamp_us > prev.timestamp_us;
    if (capture_ok) {
        const std::uint64_t interval =
            curr.timestamp_us - prev.timestamp_us;
        // The capture pair must be the pair the FG decision was
        // made for: a decision from another interval (stale or
        // mismatched evidence) cannot combine into a pass.
        capture_ok = interval >= kFrameGenMinIntervalUs &&
                     interval <= kFrameGenMaxIntervalUs &&
                     interval == in.decision.frame_interval_us;
    }
    if (!capture_ok)
        add(FrameGenPresentationBlocker::
                coherent_two_frame_capture_missing);

    // Owned generated surface, distinct from display + capture.
    const FrameGenGeneratedSurfaceEvidence& gen =
        in.generated_surface;
    // The generated surface must be outside the game's
    // registered range entirely: merely differing from the
    // display/capture indices would still allow the third
    // registered buffer, which the game owns and will flip to.
    if (!gen.owned || generation == 0 ||
        gen.registration_generation != generation ||
        !surface_equal(gen.surface, id.surface) ||
        id.registered_buffer_count == 0 ||
        id.registered_buffer_count > 0x7fffffffu ||
        gen.buffer_index <
            static_cast<std::int32_t>(id.registered_buffer_count) ||
        gen.buffer_index == id.display_buffer_index ||
        gen.buffer_index == prev.buffer_index ||
        gen.buffer_index == curr.buffer_index)
        add(FrameGenPresentationBlocker::generated_surface_missing);

    // Own flip + pacing arithmetic, per mode. Midpoint:
    // generated halfway, current delayed half an interval.
    // Substitute: generated takes the current slot (one full
    // frame interval after previous), current follows half an
    // interval later. Both require the decision's presentation
    // interval to be half the frame interval (1 us rounding).
    const FrameGenOwnFlipEvidence& flip = in.own_flip;
    const FrameGenSubstituteEvidence& sub = in.substitute;
    const bool half_interval =
        in.decision.presentation_interval_us != 0 &&
        (in.decision.frame_interval_us ==
             2u * in.decision.presentation_interval_us ||
         in.decision.frame_interval_us ==
             2u * in.decision.presentation_interval_us + 1u);
    if (substitute) {
        if (!sub.opt_in)
            add(FrameGenPresentationBlocker::
                    substitute_opt_in_missing);
        const bool sub_ok =
            sub.executed_proven && sub.real_flip_after_proven &&
            generation != 0 &&
            sub.proof_generation == generation &&
            index_in_range(sub.substituted_real_index,
                           id.registered_buffer_count) &&
            sub.substituted_real_index != gen.buffer_index;
        if (!sub_ok)
            add(FrameGenPresentationBlocker::substitute_unproven);
    } else if (!flip.flip_proven || generation == 0 ||
               flip.proof_generation != generation) {
        add(FrameGenPresentationBlocker::own_flip_unproven);
    }

    bool pacing_ok =
        (substitute ? sub.pacing_proven : flip.pacing_proven) &&
        generation != 0 &&
        (substitute ? sub.proof_generation
                    : flip.proof_generation) == generation &&
        half_interval &&
        flip.previous_present_us < flip.generated_present_us &&
        flip.generated_present_us < flip.current_present_us &&
        flip.generated_present_us > flip.now_us;
    if (pacing_ok) {
        const std::uint64_t first =
            flip.generated_present_us - flip.previous_present_us;
        const std::uint64_t second =
            flip.current_present_us - flip.generated_present_us;
        pacing_ok =
            second == in.decision.presentation_interval_us &&
            (substitute
                 ? first == in.decision.frame_interval_us
                 : first ==
                       in.decision.presentation_interval_us);
    }
    if (!pacing_ok)
        add(FrameGenPresentationBlocker::own_pacing_unproven);

    // Fallback must remain decidable before the generated
    // frame would be presented, and not already be past. In
    // substitute mode the fallback is not arming (the game
    // flip passes through untouched) plus the proven real
    // flip queued behind the generated one.
    const FrameGenFallbackEvidence& fb = in.fallback;
    if (!fb.plain_flip_fallback_proven || generation == 0 ||
        fb.proof_generation != generation ||
        fb.fallback_decision_by_us < flip.now_us ||
        fb.fallback_decision_by_us > flip.generated_present_us ||
        (substitute && !sub.real_flip_after_proven))
        add(FrameGenPresentationBlocker::fallback_unproven);

    if (!in.decision.generate || in.decision.plain_flip ||
        in.decision.previous_weight_permille +
                in.decision.current_weight_permille !=
            1000u)
        add(FrameGenPresentationBlocker::fg_decision_blocked);

    FrameGenPresentationVerdict verdict;
    verdict.blockers = blockers;
    verdict.evidence_complete =
        substitute
            ? blockers == 0
            : blockers ==
                  frame_gen_presentation_blocker_bit(
                      FrameGenPresentationBlocker::
                          presentation_executor_unimplemented);
    // Fail-closed: presentation is authorized only by
    // substitute mode with zero blockers (complete consistent
    // evidence + opt-in + executed substitution proof). Every
    // other input, midpoint included, plain-flips real frames.
    verdict.may_present_generated = substitute && blockers == 0;
    verdict.fallback_plain_flip = !verdict.may_present_generated;
    verdict.action =
        verdict.may_present_generated
            ? FrameGenPresentationAction::
                  present_generated_substitute_next_flip
            : FrameGenPresentationAction::fallback_plain_flip;
    verdict.primary_blocker = FrameGenPresentationBlocker::none;
    for (std::uint32_t bit = 0; bit < 32; ++bit) {
        if (blockers & (1u << bit)) {
            verdict.primary_blocker =
                static_cast<FrameGenPresentationBlocker>(1u << bit);
            break;
        }
    }
    return verdict;
}

const char* frame_gen_presentation_blocker_string(
    FrameGenPresentationBlocker blocker) noexcept {
    switch (blocker) {
        case FrameGenPresentationBlocker::none:
            return "none";
        case FrameGenPresentationBlocker::display_identity_unproven:
            return "display_identity_unproven";
        case FrameGenPresentationBlocker::display_surface_unqualified:
            return "display_surface_unqualified";
        case FrameGenPresentationBlocker::
            coherent_two_frame_capture_missing:
            return "coherent_two_frame_capture_missing";
        case FrameGenPresentationBlocker::generated_surface_missing:
            return "generated_surface_missing";
        case FrameGenPresentationBlocker::own_flip_unproven:
            return "own_flip_unproven";
        case FrameGenPresentationBlocker::own_pacing_unproven:
            return "own_pacing_unproven";
        case FrameGenPresentationBlocker::fallback_unproven:
            return "fallback_unproven";
        case FrameGenPresentationBlocker::fg_decision_blocked:
            return "fg_decision_blocked";
        case FrameGenPresentationBlocker::
            presentation_executor_unimplemented:
            return "presentation_executor_unimplemented";
        case FrameGenPresentationBlocker::
            substitute_opt_in_missing:
            return "substitute_opt_in_missing";
        case FrameGenPresentationBlocker::substitute_unproven:
            return "substitute_unproven";
    }
    return "unknown";
}

FrameGenFlipIdentityVerdict frame_gen_flip_identity_evaluate(
    const FrameGenFlipStatusSample* samples, std::size_t count,
    std::uint32_t expected_buffer_count) noexcept {
    FrameGenFlipIdentityVerdict verdict;
    verdict.samples = static_cast<std::uint32_t>(count);
    if (!samples || count < 30 || expected_buffer_count < 2 ||
        count > 0xffffffffull ||
        expected_buffer_count > 0x7fffffffu)
        return verdict;
    const std::int32_t buffers =
        static_cast<std::int32_t>(expected_buffer_count);
    for (std::size_t i = 0; i < count; ++i) {
        const FrameGenFlipStatusSample& s = samples[i];
        bool valid = s.status_result == 0 &&
                     s.submitted_index >= 0 &&
                     s.submitted_index < buffers &&
                     s.current_buffer >= 0 &&
                     s.current_buffer < buffers &&
                     s.num_flip_pending >= 0 &&
                     s.num_flip_pending <= buffers &&
                     s.flip_mode == samples[0].flip_mode;
        if (valid && i > 0) {
            const FrameGenFlipStatusSample& prev = samples[i - 1];
            valid = s.flip_arg == prev.flip_arg + 1 &&
                    s.submitted_index ==
                        (prev.submitted_index + 1) % buffers;
        }
        if (!valid) {
            ++verdict.invalid_samples;
            continue;
        }
        if (s.current_buffer == s.submitted_index) {
            ++verdict.matches;
        } else if ((i > 0 &&
                    s.current_buffer ==
                        samples[i - 1].submitted_index) ||
                   s.current_buffer ==
                       (s.submitted_index + 1) % buffers) {
            ++verdict.skew_mismatches;
        } else {
            ++verdict.invalid_samples;
        }
    }
    verdict.correlated =
        verdict.invalid_samples == 0 &&
        verdict.matches + verdict.skew_mismatches == count &&
        verdict.skew_mismatches * 10 <= count;
    return verdict;
}

FrameGenPresentationPlan frame_generator_presentation_plan(
    const FrameGenPresentationInput& input,
    const FrameGenFlipStatusSample* samples, std::size_t count,
    std::uint32_t expected_buffer_count) noexcept {
    FrameGenPresentationPlan plan;
    plan.verdict = frame_generator_presentation_evaluate(input);
    plan.identity = frame_gen_flip_identity_evaluate(
        samples, count, expected_buffer_count);
    // Correlation alone clears no blocker (see header): the
    // verdict, fallback action and may_present_generated=false
    // are exactly the gate's, identity or not.
    return plan;
}

// ---- A2R10G10B10 reference -------------------------------------

bool a2r10_pack(const A2R10Pixel& pixel,
                std::uint32_t* out_packed) noexcept {
    if (!out_packed || pixel.alpha2 > 3 || pixel.r10 > 1023 ||
        pixel.g10 > 1023 || pixel.b10 > 1023)
        return false;
    *out_packed = static_cast<std::uint32_t>(pixel.alpha2) << 30 |
                  static_cast<std::uint32_t>(pixel.r10) << 20 |
                  static_cast<std::uint32_t>(pixel.g10) << 10 |
                  static_cast<std::uint32_t>(pixel.b10);
    return true;
}

A2R10Pixel a2r10_unpack(std::uint32_t packed) noexcept {
    A2R10Pixel pixel;
    pixel.alpha2 = static_cast<std::uint8_t>(packed >> 30);
    pixel.r10 = static_cast<std::uint16_t>((packed >> 20) & 0x3ffu);
    pixel.g10 = static_cast<std::uint16_t>((packed >> 10) & 0x3ffu);
    pixel.b10 = static_cast<std::uint16_t>(packed & 0x3ffu);
    return pixel;
}

namespace {
std::uint32_t expand8to10(std::uint8_t v) noexcept {
    // Matches display_pack_pixel's A2R10G10B10 expansion.
    return (static_cast<std::uint32_t>(v) << 2) | (v >> 6);
}
std::uint8_t shrink10to8(std::uint32_t v) noexcept {
    return static_cast<std::uint8_t>((v * 255u + 511u) / 1023u);
}
}  // namespace

std::uint32_t a2r10_from_rgba8(std::uint8_t r, std::uint8_t g,
                               std::uint8_t b,
                               std::uint8_t a) noexcept {
    const std::uint32_t alpha2 = (a * 3u + 127u) / 255u;
    return alpha2 << 30 | expand8to10(r) << 20 |
           expand8to10(g) << 10 | expand8to10(b);
}

void a2r10_to_rgba8(std::uint32_t packed, std::uint8_t* r,
                    std::uint8_t* g, std::uint8_t* b,
                    std::uint8_t* a) noexcept {
    if (!r || !g || !b || !a) return;
    const A2R10Pixel pixel = a2r10_unpack(packed);
    *r = shrink10to8(pixel.r10);
    *g = shrink10to8(pixel.g10);
    *b = shrink10to8(pixel.b10);
    *a = static_cast<std::uint8_t>(pixel.alpha2 * 85u);
}

A2R10Result a2r10_convert_from_rgba8(
    const FrameImageView& rgba8,
    const A2R10ImageMutableView& output) noexcept {
    if (!rgba8.pixels || !rgba8.width || !rgba8.height ||
        rgba8.stride_bytes < rgba8.width * 4u ||
        !a2r10_view_valid(output))
        return A2R10Result::invalid_argument;
    if (rgba8.format != FramePixelFormat::rgba8)
        return A2R10Result::invalid_format;
    if (rgba8.width != output.width || rgba8.height != output.height)
        return A2R10Result::geometry_mismatch;
    if (ranges_overlap(rgba8.pixels,
                       static_cast<std::uint64_t>(rgba8.stride_bytes) *
                           rgba8.height,
                       output.pixels,
                       a2r10_bytes(output.pitch_pixels, output.height)))
        return A2R10Result::output_aliases_input;
    for (std::uint32_t y = 0; y < rgba8.height; ++y) {
        const std::uint8_t* src =
            rgba8.pixels +
            static_cast<std::size_t>(y) * rgba8.stride_bytes;
        std::uint32_t* dst = output.pixels +
                             static_cast<std::size_t>(y) *
                                 output.pitch_pixels;
        for (std::uint32_t x = 0; x < rgba8.width; ++x)
            dst[x] = a2r10_from_rgba8(src[x * 4], src[x * 4 + 1],
                                      src[x * 4 + 2], src[x * 4 + 3]);
    }
    return A2R10Result::ok;
}

A2R10Result a2r10_convert_to_rgba8(
    const A2R10ImageView& input,
    const FrameImageMutableView& rgba8_output) noexcept {
    if (!a2r10_view_valid(input) || !rgba8_output.pixels ||
        !rgba8_output.width || !rgba8_output.height ||
        rgba8_output.stride_bytes < rgba8_output.width * 4u)
        return A2R10Result::invalid_argument;
    if (rgba8_output.format != FramePixelFormat::rgba8)
        return A2R10Result::invalid_format;
    if (input.width != rgba8_output.width ||
        input.height != rgba8_output.height)
        return A2R10Result::geometry_mismatch;
    if (ranges_overlap(input.pixels,
                       a2r10_bytes(input.pitch_pixels, input.height),
                       rgba8_output.pixels,
                       static_cast<std::uint64_t>(
                           rgba8_output.stride_bytes) *
                           rgba8_output.height))
        return A2R10Result::output_aliases_input;
    for (std::uint32_t y = 0; y < input.height; ++y) {
        const std::uint32_t* src =
            input.pixels +
            static_cast<std::size_t>(y) * input.pitch_pixels;
        std::uint8_t* dst =
            rgba8_output.pixels +
            static_cast<std::size_t>(y) * rgba8_output.stride_bytes;
        for (std::uint32_t x = 0; x < input.width; ++x)
            a2r10_to_rgba8(src[x], &dst[x * 4], &dst[x * 4 + 1],
                           &dst[x * 4 + 2], &dst[x * 4 + 3]);
    }
    return A2R10Result::ok;
}

A2R10Result a2r10_synthesize(const A2R10ImageView& previous,
                             const A2R10ImageView& current,
                             const A2R10ImageMutableView& output,
                             std::int32_t offset_x_pixels,
                             std::int32_t offset_y_pixels,
                             std::uint32_t previous_weight_permille,
                             std::uint32_t current_weight_permille) noexcept {
    if (!a2r10_view_valid(previous) || !a2r10_view_valid(current) ||
        !a2r10_view_valid(output))
        return A2R10Result::invalid_argument;
    if (previous.width != current.width ||
        previous.height != current.height ||
        previous.width != output.width ||
        previous.height != output.height)
        return A2R10Result::geometry_mismatch;
    if (previous_weight_permille > 1000u ||
        current_weight_permille > 1000u ||
        previous_weight_permille + current_weight_permille != 1000u)
        return A2R10Result::invalid_weights;
    const std::int64_t ox = offset_x_pixels;
    const std::int64_t oy = offset_y_pixels;
    if (ox > static_cast<std::int64_t>(previous.width) ||
        ox < -static_cast<std::int64_t>(previous.width) ||
        oy > static_cast<std::int64_t>(previous.height) ||
        oy < -static_cast<std::int64_t>(previous.height))
        return A2R10Result::invalid_offset;
    const std::uint64_t out_bytes =
        a2r10_bytes(output.pitch_pixels, output.height);
    if (ranges_overlap(previous.pixels,
                       a2r10_bytes(previous.pitch_pixels,
                                   previous.height),
                       output.pixels, out_bytes) ||
        ranges_overlap(current.pixels,
                       a2r10_bytes(current.pitch_pixels,
                                   current.height),
                       output.pixels, out_bytes))
        return A2R10Result::output_aliases_input;
    // Two distinct frames are required: previous and current
    // sharing (any overlapping part of) one buffer is a single
    // frame, not a bracketing pair, and blending it with
    // itself would fabricate a generated frame from one
    // frame's pixels. Invalid pair, output untouched.
    if (ranges_overlap(previous.pixels,
                       a2r10_bytes(previous.pitch_pixels,
                                   previous.height),
                       current.pixels,
                       a2r10_bytes(current.pitch_pixels,
                                   current.height)))
        return A2R10Result::invalid_argument;

    for (std::uint32_t y = 0; y < output.height; ++y) {
        const std::uint32_t prev_y = clamp_coord(
            static_cast<std::int64_t>(y) + oy, previous.height);
        const std::uint32_t curr_y = clamp_coord(
            static_cast<std::int64_t>(y) - oy, current.height);
        const std::uint32_t* prev_row =
            previous.pixels +
            static_cast<std::size_t>(prev_y) * previous.pitch_pixels;
        const std::uint32_t* curr_row =
            current.pixels +
            static_cast<std::size_t>(curr_y) * current.pitch_pixels;
        std::uint32_t* dst = output.pixels +
                             static_cast<std::size_t>(y) *
                                 output.pitch_pixels;
        for (std::uint32_t x = 0; x < output.width; ++x) {
            const std::uint32_t prev_x = clamp_coord(
                static_cast<std::int64_t>(x) + ox, previous.width);
            const std::uint32_t curr_x = clamp_coord(
                static_cast<std::int64_t>(x) - ox, current.width);
            const A2R10Pixel p = a2r10_unpack(prev_row[prev_x]);
            const A2R10Pixel c = a2r10_unpack(curr_row[curr_x]);
            A2R10Pixel out;
            out.alpha2 = static_cast<std::uint8_t>(blend10(
                p.alpha2, c.alpha2, previous_weight_permille,
                current_weight_permille));
            out.r10 = static_cast<std::uint16_t>(blend10(
                p.r10, c.r10, previous_weight_permille,
                current_weight_permille));
            out.g10 = static_cast<std::uint16_t>(blend10(
                p.g10, c.g10, previous_weight_permille,
                current_weight_permille));
            out.b10 = static_cast<std::uint16_t>(blend10(
                p.b10, c.b10, previous_weight_permille,
                current_weight_permille));
            std::uint32_t packed = 0;
            // Channels are blends of in-range values: cannot fail.
            a2r10_pack(out, &packed);
            dst[x] = packed;
        }
    }
    return A2R10Result::ok;
}

const char* a2r10_result_string(A2R10Result result) noexcept {
    switch (result) {
        case A2R10Result::ok:
            return "ok";
        case A2R10Result::invalid_argument:
            return "invalid_argument";
        case A2R10Result::invalid_format:
            return "invalid_format";
        case A2R10Result::geometry_mismatch:
            return "geometry_mismatch";
        case A2R10Result::invalid_weights:
            return "invalid_weights";
        case A2R10Result::invalid_offset:
            return "invalid_offset";
        case A2R10Result::output_aliases_input:
            return "output_aliases_input";
    }
    return "unknown";
}

// ---- A2R10 block-motion synthesis (v15) ----------------------
//
// 10-bit mirror of the RGBA block matcher in
// frame_generator.cpp: half-pixel sampling (bounds-checked
// for matching, edge-clamped for rendering), symmetric SAD
// with a deviation penalty, ring search around the predictor.

namespace {

std::int32_t a2r10_int_abs(std::int32_t v) noexcept {
    return v < 0 ? -v : v;
}

// Sample one 10-bit channel set at half-pixel coordinates
// (x2 = 2*x, y2 = 2*y). False outside the frame: matching
// never treats replicated border pixels as correspondence.
bool a2r10_sample_half(const A2R10ImageView& image, std::int32_t x2,
                       std::int32_t y2,
                       std::uint32_t out10[4]) noexcept {
    if (x2 < 0 || y2 < 0 ||
        x2 > static_cast<std::int32_t>(image.width - 1) * 2 ||
        y2 > static_cast<std::int32_t>(image.height - 1) * 2)
        return false;
    const std::uint32_t x0 = static_cast<std::uint32_t>(x2) >> 1;
    const std::uint32_t y0 = static_cast<std::uint32_t>(y2) >> 1;
    const bool fx = (x2 & 1) != 0;
    const bool fy = (y2 & 1) != 0;
    const std::uint32_t* px =
        image.pixels +
        static_cast<std::size_t>(y0) * image.pitch_pixels + x0;
    const auto chan = [](std::uint32_t packed, int c) {
        const A2R10Pixel p = a2r10_unpack(packed);
        return c == 0 ? static_cast<std::uint32_t>(p.alpha2)
                      : c == 1 ? static_cast<std::uint32_t>(p.r10)
                      : c == 2 ? static_cast<std::uint32_t>(p.g10)
                               : static_cast<std::uint32_t>(p.b10);
    };
    if (!fx && !fy) {
        for (int c = 0; c < 4; ++c) out10[c] = chan(px[0], c);
    } else if (fx && !fy) {
        for (int c = 0; c < 4; ++c)
            out10[c] = (chan(px[0], c) + chan(px[1], c) + 1u) >> 1;
    } else if (!fx && fy) {
        const std::uint32_t* below = px + image.pitch_pixels;
        for (int c = 0; c < 4; ++c)
            out10[c] = (chan(px[0], c) + chan(below[0], c) + 1u) >> 1;
    } else {
        const std::uint32_t* below = px + image.pitch_pixels;
        for (int c = 0; c < 4; ++c)
            out10[c] = (chan(px[0], c) + chan(px[1], c) +
                        chan(below[0], c) + chan(below[1], c) + 2u) >>
                       2;
    }
    return true;
}

// Edge-clamped variant for rendering a matched block.
void a2r10_sample_half_clamped(const A2R10ImageView& image,
                               std::int32_t x2, std::int32_t y2,
                               std::uint32_t out10[4]) noexcept {
    const std::int32_t max_x2 =
        static_cast<std::int32_t>(image.width - 1) * 2;
    const std::int32_t max_y2 =
        static_cast<std::int32_t>(image.height - 1) * 2;
    if (x2 < 0) x2 = 0;
    if (x2 > max_x2) x2 = max_x2;
    if (y2 < 0) y2 = 0;
    if (y2 > max_y2) y2 = max_y2;
    // In-bounds half coordinates always sample successfully.
    (void)a2r10_sample_half(image, x2, y2, out10);
}

struct A2R10BlockMatch {
    std::int32_t vx = 0;
    std::int32_t vy = 0;
    float mean_sad = 0.0f;  // mean abs diff per RGB channel
    bool valid = false;
};

// Symmetric SAD cost of one candidate vector for one block:
// previous at (x - v/2) vs current at (x + v/2), RGB only
// (alpha2 is a 2-bit flag, not motion evidence). Samples
// outside either frame are skipped; under half in frame is
// not credible. Penalty 0.8 per pixel of deviation from the
// predictor (10-bit scaling of the RGBA 0.2).
float a2r10_block_candidate_cost(
    const A2R10ImageView& previous, const A2R10ImageView& current,
    std::uint32_t block_x, std::uint32_t block_y,
    std::uint32_t block_w, std::uint32_t block_h, std::int32_t vx,
    std::int32_t vy, std::int32_t predictor_vx,
    std::int32_t predictor_vy, float abort_cost,
    float* mean_sad_out) noexcept {
    const std::uint32_t step_x = (block_w + 3) / 4;
    const std::uint32_t step_y = (block_h + 3) / 4;
    const std::uint32_t count_x =
        (block_w - 1 - step_x / 2) / step_x + 1;
    const std::uint32_t count_y =
        (block_h - 1 - step_y / 2) / step_y + 1;
    const std::uint32_t total = count_x * count_y;
    const std::int32_t deviation =
        a2r10_int_abs(vx - predictor_vx) + a2r10_int_abs(vy - predictor_vy);
    const float penalty = 0.8f * static_cast<float>(deviation);
    const float sad_abort =
        (abort_cost - penalty) * static_cast<float>(total) * 3.0f;
    std::uint64_t sad = 0;
    std::uint32_t valid = 0;
    for (std::uint32_t y = block_y + step_y / 2; y < block_y + block_h;
         y += step_y) {
        for (std::uint32_t x = block_x + step_x / 2;
             x < block_x + block_w; x += step_x) {
            std::uint32_t prev10[4];
            std::uint32_t curr10[4];
            const std::int32_t x2 = static_cast<std::int32_t>(x) * 2;
            const std::int32_t y2 = static_cast<std::int32_t>(y) * 2;
            if (!a2r10_sample_half(previous, x2 - vx, y2 - vy,
                                   prev10) ||
                !a2r10_sample_half(current, x2 + vx, y2 + vy,
                                   curr10))
                continue;
            ++valid;
            for (int channel = 1; channel < 4; ++channel) {
                sad += static_cast<std::uint32_t>(a2r10_int_abs(
                    static_cast<std::int32_t>(prev10[channel]) -
                    static_cast<std::int32_t>(curr10[channel])));
            }
            if (static_cast<float>(sad) > sad_abort) return 1.0e30f;
        }
    }
    if (valid * 2 < total) return 1.0e30f;
    const float mean_sad =
        static_cast<float>(sad) / (static_cast<float>(valid) * 3.0f);
    *mean_sad_out = mean_sad;
    return mean_sad + penalty;
}

A2R10BlockMatch a2r10_estimate_block_motion(
    const A2R10ImageView& previous, const A2R10ImageView& current,
    std::uint32_t block_x, std::uint32_t block_y,
    std::uint32_t block_w, std::uint32_t block_h,
    std::int32_t predictor_vx, std::int32_t predictor_vy,
    std::uint32_t search_radius) noexcept {
    A2R10BlockMatch best;
    best.vx = predictor_vx;
    best.vy = predictor_vy;
    float best_cost = a2r10_block_candidate_cost(
        previous, current, block_x, block_y, block_w, block_h,
        best.vx, best.vy, predictor_vx, predictor_vy, 1.0e30f,
        &best.mean_sad);
    best.valid = best_cost < 1.0e29f;
    const std::int32_t radius =
        static_cast<std::int32_t>(search_radius);
    for (std::int32_t ring = 1; ring <= 2 * radius; ++ring) {
        if (0.8f * static_cast<float>(ring) >= best_cost) break;
        for (std::int32_t dx = -ring; dx <= ring; ++dx) {
            if (a2r10_int_abs(dx) > radius) continue;
            const std::int32_t rem = ring - a2r10_int_abs(dx);
            for (int sign = 0; sign < 2; ++sign) {
                const std::int32_t dy = sign == 0 ? rem : -rem;
                if (sign == 1 && rem == 0) continue;
                if (a2r10_int_abs(dy) > radius) continue;
                const std::int32_t vx = predictor_vx + dx;
                const std::int32_t vy = predictor_vy + dy;
                float mean_sad = 0.0f;
                const float cost = a2r10_block_candidate_cost(
                    previous, current, block_x, block_y, block_w,
                    block_h, vx, vy, predictor_vx, predictor_vy,
                    best_cost, &mean_sad);
                if (cost < best_cost - 1.0e-6f) {
                    best_cost = cost;
                    best.vx = vx;
                    best.vy = vy;
                    best.mean_sad = mean_sad;
                    best.valid = true;
                }
            }
        }
    }
    return best;
}

}  // namespace

A2R10Result a2r10_synthesize_blocks(
    const A2R10BlockSynthesisRequest& request) noexcept {
    const A2R10ImageView& previous = request.previous;
    const A2R10ImageView& current = request.current;
    const A2R10ImageMutableView& output = request.output;
    // Same fail-closed validation as a2r10_synthesize, plus
    // block params; nothing is written before all of it holds.
    if (!a2r10_view_valid(previous) || !a2r10_view_valid(current) ||
        !a2r10_view_valid(output))
        return A2R10Result::invalid_argument;
    if (previous.width != current.width ||
        previous.height != current.height ||
        previous.width != output.width ||
        previous.height != output.height)
        return A2R10Result::geometry_mismatch;
    if (static_cast<std::uint8_t>(request.motion_estimation) >
        static_cast<std::uint8_t>(
            A2R10MotionEstimation::global_translation))
        return A2R10Result::invalid_argument;
    if ((request.block_size_pixels != 0 &&
         (request.block_size_pixels < kA2R10MinBlockSizePixels ||
          request.block_size_pixels > kA2R10MaxBlockSizePixels)) ||
        request.search_radius_pixels > kA2R10MaxSearchRadiusPixels)
        return A2R10Result::invalid_argument;
    if (request.previous_weight_permille > 1000u ||
        request.current_weight_permille > 1000u ||
        request.previous_weight_permille +
                request.current_weight_permille !=
            1000u)
        return A2R10Result::invalid_weights;
    const std::int64_t ox = request.offset_x_pixels;
    const std::int64_t oy = request.offset_y_pixels;
    if (ox > static_cast<std::int64_t>(previous.width) ||
        ox < -static_cast<std::int64_t>(previous.width) ||
        oy > static_cast<std::int64_t>(previous.height) ||
        oy < -static_cast<std::int64_t>(previous.height))
        return A2R10Result::invalid_offset;
    const std::uint64_t out_bytes =
        a2r10_bytes(output.pitch_pixels, output.height);
    if (ranges_overlap(previous.pixels,
                       a2r10_bytes(previous.pitch_pixels,
                                   previous.height),
                       output.pixels, out_bytes) ||
        ranges_overlap(current.pixels,
                       a2r10_bytes(current.pitch_pixels,
                                   current.height),
                       output.pixels, out_bytes))
        return A2R10Result::output_aliases_input;
    // Same distinct-pair rule as a2r10_synthesize: aliased
    // previous/current is one frame, not a pair.
    if (ranges_overlap(previous.pixels,
                       a2r10_bytes(previous.pitch_pixels,
                                   previous.height),
                       current.pixels,
                       a2r10_bytes(current.pitch_pixels,
                                   current.height)))
        return A2R10Result::invalid_argument;
    if (request.stats != nullptr) {
        const std::uint8_t* stats_bytes =
            reinterpret_cast<const std::uint8_t*>(request.stats);
        if (ranges_overlap(stats_bytes, sizeof(A2R10BlockStats),
                           output.pixels, out_bytes) ||
            ranges_overlap(stats_bytes, sizeof(A2R10BlockStats),
                           previous.pixels,
                           a2r10_bytes(previous.pitch_pixels,
                                       previous.height)) ||
            ranges_overlap(stats_bytes, sizeof(A2R10BlockStats),
                           current.pixels,
                           a2r10_bytes(current.pitch_pixels,
                                       current.height)))
            return A2R10Result::invalid_argument;
    }

    const std::uint32_t block_size =
        request.block_size_pixels != 0
            ? request.block_size_pixels
            : kA2R10DefaultBlockSizePixels;
    const std::uint32_t search_radius =
        request.search_radius_pixels != 0
            ? request.search_radius_pixels
            : kA2R10DefaultSearchRadiusPixels;
    const bool use_blocks =
        request.motion_estimation ==
            A2R10MotionEstimation::block_matching &&
        output.width >= block_size * 2 &&
        output.height >= block_size * 2;
    A2R10BlockStats stats;
    if (!use_blocks) {
        // Exact global path (same code as a2r10_synthesize).
        const A2R10Result global = a2r10_synthesize(
            previous, current, output, request.offset_x_pixels,
            request.offset_y_pixels,
            request.previous_weight_permille,
            request.current_weight_permille);
        if (global != A2R10Result::ok) return global;
    } else {
        const std::int32_t predictor_vx =
            -2 * request.offset_x_pixels;
        const std::int32_t predictor_vy =
            -2 * request.offset_y_pixels;
        for (std::uint32_t block_y = 0; block_y < output.height;
             block_y += block_size) {
            const std::uint32_t block_h =
                block_y + block_size <= output.height
                    ? block_size
                    : output.height - block_y;
            for (std::uint32_t block_x = 0;
                 block_x < output.width; block_x += block_size) {
                const std::uint32_t block_w =
                    block_x + block_size <= output.width
                        ? block_size
                        : output.width - block_x;
                const A2R10BlockMatch match =
                    a2r10_estimate_block_motion(
                        previous, current, block_x, block_y, block_w,
                        block_h, predictor_vx, predictor_vy,
                        search_radius);
                ++stats.blocks_total;
                const bool matched =
                    match.valid &&
                    match.mean_sad <= kA2R10BlockMatchMaxMeanSad;
                if (matched) {
                    ++stats.blocks_matched;
                    for (std::uint32_t y = block_y;
                         y < block_y + block_h; ++y) {
                        std::uint32_t* dst =
                            output.pixels +
                            static_cast<std::size_t>(y) *
                                output.pitch_pixels;
                        for (std::uint32_t x = block_x;
                             x < block_x + block_w; ++x) {
                            std::uint32_t prev10[4];
                            std::uint32_t curr10[4];
                            const std::int32_t x2 =
                                static_cast<std::int32_t>(x) * 2;
                            const std::int32_t y2 =
                                static_cast<std::int32_t>(y) * 2;
                            a2r10_sample_half_clamped(
                                previous, x2 - match.vx, y2 - match.vy,
                                prev10);
                            a2r10_sample_half_clamped(
                                current, x2 + match.vx, y2 + match.vy,
                                curr10);
                            A2R10Pixel out;
                            out.alpha2 =
                                static_cast<std::uint8_t>(blend10(
                                    prev10[0], curr10[0],
                                    request.previous_weight_permille,
                                    request.current_weight_permille));
                            out.r10 = static_cast<std::uint16_t>(
                                blend10(prev10[1], curr10[1],
                                        request.previous_weight_permille,
                                        request.current_weight_permille));
                            out.g10 = static_cast<std::uint16_t>(
                                blend10(prev10[2], curr10[2],
                                        request.previous_weight_permille,
                                        request.current_weight_permille));
                            out.b10 = static_cast<std::uint16_t>(
                                blend10(prev10[3], curr10[3],
                                        request.previous_weight_permille,
                                        request.current_weight_permille));
                            std::uint32_t packed = 0;
                            a2r10_pack(out, &packed);
                            dst[x] = packed;
                        }
                    }
                } else {
                    // No credible correspondence: plain global
                    // blend for this block, never a guessed warp.
                    ++stats.blocks_fallback;
                    for (std::uint32_t y = block_y;
                         y < block_y + block_h; ++y) {
                        const std::uint32_t prev_y = clamp_coord(
                            static_cast<std::int64_t>(y) + oy,
                            previous.height);
                        const std::uint32_t curr_y = clamp_coord(
                            static_cast<std::int64_t>(y) - oy,
                            current.height);
                        const std::uint32_t* prev_row =
                            previous.pixels +
                            static_cast<std::size_t>(prev_y) *
                                previous.pitch_pixels;
                        const std::uint32_t* curr_row =
                            current.pixels +
                            static_cast<std::size_t>(curr_y) *
                                current.pitch_pixels;
                        std::uint32_t* dst =
                            output.pixels +
                            static_cast<std::size_t>(y) *
                                output.pitch_pixels;
                        for (std::uint32_t x = block_x;
                             x < block_x + block_w; ++x) {
                            const std::uint32_t prev_x = clamp_coord(
                                static_cast<std::int64_t>(x) + ox,
                                previous.width);
                            const std::uint32_t curr_x = clamp_coord(
                                static_cast<std::int64_t>(x) - ox,
                                current.width);
                            const A2R10Pixel p =
                                a2r10_unpack(prev_row[prev_x]);
                            const A2R10Pixel c =
                                a2r10_unpack(curr_row[curr_x]);
                            A2R10Pixel out;
                            out.alpha2 =
                                static_cast<std::uint8_t>(blend10(
                                    p.alpha2, c.alpha2,
                                    request.previous_weight_permille,
                                    request.current_weight_permille));
                            out.r10 = static_cast<std::uint16_t>(
                                blend10(p.r10, c.r10,
                                        request.previous_weight_permille,
                                        request.current_weight_permille));
                            out.g10 = static_cast<std::uint16_t>(
                                blend10(p.g10, c.g10,
                                        request.previous_weight_permille,
                                        request.current_weight_permille));
                            out.b10 = static_cast<std::uint16_t>(
                                blend10(p.b10, c.b10,
                                        request.previous_weight_permille,
                                        request.current_weight_permille));
                            std::uint32_t packed = 0;
                            a2r10_pack(out, &packed);
                            dst[x] = packed;
                        }
                    }
                }
            }
        }
    }
    if (request.stats != nullptr) *request.stats = stats;
    return A2R10Result::ok;
}

}  // namespace pne::gcn8
