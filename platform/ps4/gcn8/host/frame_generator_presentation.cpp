#include "frame_generator_presentation.h"

#include <new>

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

bool index_in_range(std::int32_t index, std::int32_t start,
                    std::uint32_t count) noexcept {
    return start >= 0 && count != 0 && count <= 32u &&
           start <= 32 - static_cast<std::int32_t>(count) &&
           index >= start &&
           index < start + static_cast<std::int32_t>(count);
}

// Byte-range overlap without assuming either buffer is valid
// beyond its declared extent; sizes are caller-declared.
bool ranges_overlap(const void* a, std::uint64_t a_bytes,
                    const void* b, std::uint64_t b_bytes) noexcept {
    const std::uint64_t a0 =
        static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(a));
    const std::uint64_t b0 =
        static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(b));
    if (a_bytes > ~std::uint64_t{0} - a0 ||
        b_bytes > ~std::uint64_t{0} - b0)
        return true;
    return a0 < b0 + b_bytes && b0 < a0 + a_bytes;
}

// Dimension cap far above any display surface (8K): the
// block matcher's half-pixel coordinates are int32, and an
// uncapped width overflowed (width-1)*2 and the predictor
// -2*offset before any pixel was read.
constexpr std::uint32_t kA2R10MaxViewSide = 65536;
bool a2r10_view_valid(const A2R10ImageView& v) noexcept {
    return v.pixels && v.width && v.height &&
           v.width <= kA2R10MaxViewSide &&
           v.height <= kA2R10MaxViewSide &&
           v.pitch_pixels >= v.width &&
           v.pitch_pixels <= kA2R10MaxViewSide;
}
bool a2r10_view_valid(const A2R10ImageMutableView& v) noexcept {
    return v.pixels && v.width && v.height &&
           v.width <= kA2R10MaxViewSide &&
           v.height <= kA2R10MaxViewSide &&
           v.pitch_pixels >= v.width &&
           v.pitch_pixels <= kA2R10MaxViewSide;
}
std::uint64_t a2r10_bytes(std::uint32_t pitch,
                          std::uint32_t height) noexcept {
    return static_cast<std::uint64_t>(pitch) * height * 4u;
}

std::uint32_t blend10(std::uint32_t prev, std::uint32_t curr,
                      std::uint32_t prev_w,
                      std::uint32_t curr_w) noexcept {
    // Exact division by 1000 via reciprocal multiply: the
    // numerator is at most 1023*1000+500 (10-bit channels,
    // permille weights summing to 1000), and
    // (n * 1073742) >> 30 == n / 1000 for every n in that
    // range (verified exhaustively). No per-pixel division.
    const std::uint32_t n = prev * prev_w + curr * curr_w + 500u;
    return static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(n) * 1073742u) >> 30);
}

// A2R10 channels expanded into 16-bit lanes (B,G,R,A) so a
// whole pixel blends/samples with a few integer ops instead
// of per-channel unpack/blend/pack (and no division at all
// on the 500/500 midpoint path).
std::uint64_t a2r10_expand(std::uint32_t packed) noexcept {
    return (packed & 0x3ffu) |
           (static_cast<std::uint64_t>((packed >> 10) & 0x3ffu)
            << 16) |
           (static_cast<std::uint64_t>((packed >> 20) & 0x3ffu)
            << 32) |
           (static_cast<std::uint64_t>(packed >> 30) << 48);
}
std::uint32_t a2r10_pack_expanded(std::uint64_t e) noexcept {
    return static_cast<std::uint32_t>(e & 0x3ffu) |
           (static_cast<std::uint32_t>((e >> 16) & 0x3ffu)
            << 10) |
           (static_cast<std::uint32_t>((e >> 32) & 0x3ffu)
            << 20) |
           (static_cast<std::uint32_t>((e >> 48) & 0x3u) << 30);
}
std::uint64_t a2r10_blend_expanded(std::uint64_t a, std::uint64_t b,
                                   std::uint32_t prev_w,
                                   std::uint32_t curr_w) noexcept {
    if (prev_w == 500u) {
        // Per-lane (a+b+1)>>1; lane sums fit 16 bits, and the
        // mask drops cross-lane shift bits.
        return ((a + b + 0x0001000100010001ull) >> 1) &
               0x000303ff03ff03ffull;
    }
    std::uint64_t out = 0;
    for (int lane = 0; lane < 4; ++lane) {
        const std::uint32_t av =
            static_cast<std::uint32_t>((a >> (lane * 16)) & 0xffffu);
        const std::uint32_t bv =
            static_cast<std::uint32_t>((b >> (lane * 16)) & 0xffffu);
        out |= static_cast<std::uint64_t>(
                   blend10(av, bv, prev_w, curr_w))
               << (lane * 16);
    }
    return out;
}
std::uint32_t a2r10_blend_packed(std::uint32_t a, std::uint32_t b,
                                 std::uint32_t prev_w,
                                 std::uint32_t curr_w) noexcept {
    if (prev_w == 500u) {
        if (a == b) return a;
        // SWAR per-field average: B/R and G/A field pairs each
        // get a 10-bit guard gap, so field sums cannot carry
        // into a neighbour. (x+y+1)>>1 per field, rounded.
        const std::uint32_t x1 = a & 0x3ff003ffu;
        const std::uint32_t x2 = b & 0x3ff003ffu;
        const std::uint32_t y1 = (a >> 10) & 0x3ff003ffu;
        const std::uint32_t y2 = (b >> 10) & 0x3ff003ffu;
        const std::uint32_t xavg =
            ((x1 + x2 + 0x00100001u) >> 1) & 0x3ff003ffu;
        const std::uint32_t yavg =
            ((y1 + y2 + 0x00100001u) >> 1) & 0x3ff003ffu;
        return xavg | (yavg << 10);
    }
    return a2r10_pack_expanded(a2r10_blend_expanded(
        a2r10_expand(a), a2r10_expand(b), prev_w, curr_w));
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
                        id.registered_start_index,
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
        index_in_range(prev.buffer_index, id.registered_start_index,
                       id.registered_buffer_count) &&
        index_in_range(curr.buffer_index, id.registered_start_index,
                       id.registered_buffer_count) &&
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
    // The generated surface must be exactly the first slot
    // after the game's registered range (the qualified owned
    // surface every other FG gate requires): merely differing
    // from the display/capture indices would still allow the
    // third registered buffer, which the game owns and will
    // flip to, and any index beyond the range authorized a
    // surface the substitute hook could never arm. The
    // comparison is 64-bit: start + count overflowed int32
    // for a forged huge registered count.
    if (!gen.owned || generation == 0 ||
        gen.registration_generation != generation ||
        !surface_equal(gen.surface, id.surface) ||
        id.registered_buffer_count == 0 ||
        id.registered_buffer_count > 32u ||
        id.registered_start_index < 0 ||
        static_cast<std::int64_t>(gen.buffer_index) !=
            static_cast<std::int64_t>(
                id.registered_start_index) +
                static_cast<std::int64_t>(
                    id.registered_buffer_count) ||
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
                           id.registered_start_index,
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
        // Tolerance is the cadence stability bound (1/8 of
        // the frame interval), matching the substitute proof
        // judge: exact-microsecond equality rejected real
        // vsync-quantised presents that landed on the right
        // grid point. Substitute first spacing is one frame
        // interval (generated in the current frame's slot) or
        // two (one-frame-delayed pipeline: gen(N-2,N-1)
        // presented at submit N, after N-1); anything else is
        // not a paced substitution.
        const std::uint64_t tol =
            in.decision.frame_interval_us / 8;
        const auto near = [tol](std::uint64_t value,
                                std::uint64_t target) {
            return value > target ? value - target <= tol
                                  : target - value <= tol;
        };
        pacing_ok =
            near(second, in.decision.presentation_interval_us) &&
            (substitute
                 ? near(first, in.decision.frame_interval_us) ||
                       near(first,
                            2ull * in.decision.frame_interval_us)
                 : near(first,
                        in.decision.presentation_interval_us));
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

    // Exact midpoint weights only: the generated frame is
    // presented halfway between the pair (midpoint) or as
    // gen(N-2,N-1) at submit N (substitute), so its content
    // must be the 500/500 interpolation. Any other split --
    // 1000/0 or 0/1000 above all, which reproduce one real
    // frame byte-for-byte at zero offset -- is a copy or a
    // near-copy, never a generated frame, and must not count
    // as synthesized or presented-generated. The blend
    // primitives keep accepting other weights; this gate is
    // where "generated" is decided.
    if (!in.decision.generate || in.decision.plain_flip ||
        in.decision.previous_weight_permille != 500u ||
        in.decision.current_weight_permille != 500u)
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
        // Interior columns need no clamping; edges keep the
        // exact clamp_coord semantics.
        const std::int64_t lo64 =
            ox > 0 ? ox : -ox;
        const std::int64_t hi64 =
            static_cast<std::int64_t>(output.width) -
            (ox > 0 ? ox : -ox);
        const std::uint32_t lo =
            lo64 > static_cast<std::int64_t>(output.width)
                ? output.width
                : static_cast<std::uint32_t>(lo64);
        const std::uint32_t hi =
            hi64 < 0 ? 0 : static_cast<std::uint32_t>(hi64);
        for (std::uint32_t x = 0; x < lo; ++x) {
            const std::uint32_t prev_x = clamp_coord(
                static_cast<std::int64_t>(x) + ox, previous.width);
            const std::uint32_t curr_x = clamp_coord(
                static_cast<std::int64_t>(x) - ox, current.width);
            dst[x] = a2r10_blend_packed(
                prev_row[prev_x], curr_row[curr_x],
                previous_weight_permille,
                current_weight_permille);
        }
        for (std::uint32_t x = lo; x < hi; ++x)
            dst[x] = a2r10_blend_packed(
                prev_row[static_cast<std::int64_t>(x) + ox],
                curr_row[static_cast<std::int64_t>(x) - ox],
                previous_weight_permille,
                current_weight_permille);
        for (std::uint32_t x = hi; x < output.width; ++x) {
            const std::uint32_t prev_x = clamp_coord(
                static_cast<std::int64_t>(x) + ox, previous.width);
            const std::uint32_t curr_x = clamp_coord(
                static_cast<std::int64_t>(x) - ox, current.width);
            dst[x] = a2r10_blend_packed(
                prev_row[prev_x], curr_row[curr_x],
                previous_weight_permille,
                current_weight_permille);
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

// ---- A2R10 block-motion synthesis ---------------------------
//
// 10-bit mirror of the RGBA block matcher in
// frame_generator.cpp: half-pixel sampling (bounds-checked
// for matching, edge-clamped for rendering), symmetric SAD
// with a deviation penalty, searched coarse-to-fine.
//
// Cost discipline (host-measured, see
// docs/NEURAL_EVIDENCE_GATES.md): the previous exhaustive
// ring search with float costs and per-channel unpack/blend
// render measured ~44 ms at 1920x1080 and ~182 ms at
// 3840x2160 even when the predictor was exact (render
// dominated), and ~262 ms / ~1122 ms with a wrong predictor
// -- far over a 16.7 ms frame budget, on a host CPU stronger
// than the console's. This revision keeps the same contract
// (same sample grid, same SAD + 0.8/unit deviation penalty,
// same mean-SAD match gate, same global-blend fallback) and
// cuts the constant factors:
// - integer SAD in milli-units, early abort against the
//   incumbent cost, one division per candidate (never per
//   pixel; the 500/500 render blend has no division at all);
// - spatial predictors (left/top block vectors) plus the
//   global predictor, with early accept of a near-exact
//   predictor (cost <= 2.0 mean-SAD units: searching further
//   cannot change the matched/fallback verdict);
// - coarse-to-fine search instead of the exhaustive ring:
//   a step-4 grid over the full radius (step 2/1 for small
//   radii), keeping the four best seeds, each refined at
//   step 2 then step 1. A subset search can only match
//   fewer blocks than exhaustive, never invent a match the
//   exhaustive optimum would reject, so the fallback gate
//   stays honest; coherent real motion is found by the
//   predictors/coarse grid, and a block no seed credibly
//   matches still takes the global blend;
// - render through 16-bit-lane expanded pixels
//   (a2r10_expand) with the block's constant half-pixel
//   phase hoisted out of the pixel loop.
// None of this makes CPU synthesis realtime at 4K or proven
// on console: synthesis_cost_us remains a console-measured
// gate input and 0 still blocks (fg_synthesis_gate.h).

namespace {

std::int32_t a2r10_int_abs(std::int32_t v) noexcept {
    return v < 0 ? -v : v;
}

// Expanded-lane sample at half-pixel coordinates; fx/fy are
// the constant phase for a whole block/candidate. Caller
// guarantees (x0,y0) and the fx/fy neighbours are in frame.
std::uint64_t a2r10_sample_expanded(
    const std::uint32_t* px, std::uint32_t pitch, bool fx,
    bool fy) noexcept {
    if (!fx && !fy) return a2r10_expand(px[0]);
    if (fx && !fy)
        return ((a2r10_expand(px[0]) + a2r10_expand(px[1]) +
                 0x0001000100010001ull) >>
                1) &
               0x000303ff03ff03ffull;
    const std::uint32_t* below = px + pitch;
    if (!fx)
        return ((a2r10_expand(px[0]) + a2r10_expand(below[0]) +
                 0x0001000100010001ull) >>
                1) &
               0x000303ff03ff03ffull;
    return ((a2r10_expand(px[0]) + a2r10_expand(px[1]) +
             a2r10_expand(below[0]) + a2r10_expand(below[1]) +
             0x0002000200020002ull) >>
            2) &
           0x000303ff03ff03ffull;
}

struct A2R10BlockMatch {
    std::int32_t vx = 0;
    std::int32_t vy = 0;
    std::uint32_t mean_sad_milli = 0;  // mean abs diff / RGB chan
    std::uint32_t cost_milli = 0;      // mean + deviation penalty
    bool valid = false;
};

constexpr std::uint32_t kA2R10CostInvalid = 0xffffffffu;
// Near-exact predictor: accept without searching.
constexpr std::uint32_t kA2R10EarlyAcceptCostMilli = 2000u;
// Predictor already well inside the match gate: refine
// locally only instead of scanning the full coarse grid.
constexpr std::uint32_t kA2R10LocalRefineCostMilli = 20000u;

struct A2R10SampleGrid {
    std::uint32_t xs[8];
    std::uint32_t ys[8];
    std::uint32_t count_x = 0;
    std::uint32_t count_y = 0;
};

// Symmetric SAD cost (milli-units) of one candidate vector:
// previous at (x - v/2) vs current at (x + v/2), RGB only
// (alpha2 is a 2-bit flag, not motion evidence). Samples
// outside either frame are skipped; under half in frame is
// not credible. Penalty 800 milli per half-pixel unit of
// deviation from the global predictor (the original 0.8).
// Early-aborts once the partial SAD proves the candidate
// cannot beat abort_cost_milli.
std::uint32_t a2r10_block_candidate_cost(
    const A2R10ImageView& previous, const A2R10ImageView& current,
    const A2R10SampleGrid& grid, std::int32_t vx, std::int32_t vy,
    std::int32_t predictor_vx, std::int32_t predictor_vy,
    std::uint32_t abort_cost_milli,
    std::uint32_t* mean_sad_milli_out,
    std::uint32_t sample_stride = 1) noexcept {
    const std::uint32_t total =
        ((grid.count_x + sample_stride - 1) / sample_stride) *
        ((grid.count_y + sample_stride - 1) / sample_stride);
    const std::uint32_t penalty_milli =
        800u * static_cast<std::uint32_t>(
                   a2r10_int_abs(vx - predictor_vx) +
                   a2r10_int_abs(vy - predictor_vy));
    if (penalty_milli >= abort_cost_milli)
        return kA2R10CostInvalid;
    // Abort when sad*1000 exceeds this: even crediting every
    // sample as valid, the mean could not beat the incumbent.
    const std::uint64_t sad_abort_x1000 =
        static_cast<std::uint64_t>(abort_cost_milli -
                                   penalty_milli) *
        total * 3u;
    const std::int32_t max_x2 =
        static_cast<std::int32_t>(previous.width - 1) * 2;
    const std::int32_t max_y2 =
        static_cast<std::int32_t>(previous.height - 1) * 2;
    std::uint64_t sad = 0;
    std::uint32_t valid = 0;
    for (std::uint32_t yi = 0; yi < grid.count_y;
         yi += sample_stride) {
        const std::int32_t y2 =
            static_cast<std::int32_t>(grid.ys[yi]) * 2;
        const std::int32_t prev_y2 = y2 - vy;
        const std::int32_t curr_y2 = y2 + vy;
        if (prev_y2 < 0 || prev_y2 > max_y2 || curr_y2 < 0 ||
            curr_y2 > max_y2)
            continue;
        const std::uint32_t* prev_row =
            previous.pixels +
            static_cast<std::size_t>(
                static_cast<std::uint32_t>(prev_y2) >> 1) *
                previous.pitch_pixels;
        const std::uint32_t* curr_row =
            current.pixels +
            static_cast<std::size_t>(
                static_cast<std::uint32_t>(curr_y2) >> 1) *
                current.pitch_pixels;
        const bool prev_fy = (prev_y2 & 1) != 0;
        const bool curr_fy = (curr_y2 & 1) != 0;
        for (std::uint32_t xi = 0; xi < grid.count_x;
             xi += sample_stride) {
            const std::int32_t x2 =
                static_cast<std::int32_t>(grid.xs[xi]) * 2;
            const std::int32_t prev_x2 = x2 - vx;
            const std::int32_t curr_x2 = x2 + vx;
            if (prev_x2 < 0 || prev_x2 > max_x2 || curr_x2 < 0 ||
                curr_x2 > max_x2)
                continue;
            ++valid;
            const std::uint32_t* prev_px =
                prev_row + (static_cast<std::uint32_t>(prev_x2) >> 1);
            const std::uint32_t* curr_px =
                curr_row + (static_cast<std::uint32_t>(curr_x2) >> 1);
            if (!prev_fy && !curr_fy && !(prev_x2 & 1) &&
                !(curr_x2 & 1)) {
                // Integer phase: SAD straight from packed fields.
                const std::uint32_t pp = prev_px[0];
                const std::uint32_t cc = curr_px[0];
                sad += static_cast<std::uint32_t>(a2r10_int_abs(
                    static_cast<std::int32_t>(pp & 0x3ffu) -
                    static_cast<std::int32_t>(cc & 0x3ffu)));
                sad += static_cast<std::uint32_t>(a2r10_int_abs(
                    static_cast<std::int32_t>((pp >> 10) & 0x3ffu) -
                    static_cast<std::int32_t>((cc >> 10) & 0x3ffu)));
                sad += static_cast<std::uint32_t>(a2r10_int_abs(
                    static_cast<std::int32_t>((pp >> 20) & 0x3ffu) -
                    static_cast<std::int32_t>((cc >> 20) & 0x3ffu)));
            } else {
                const std::uint64_t p = a2r10_sample_expanded(
                    prev_px, previous.pitch_pixels,
                    (prev_x2 & 1) != 0, prev_fy);
                const std::uint64_t c = a2r10_sample_expanded(
                    curr_px, current.pitch_pixels,
                    (curr_x2 & 1) != 0, curr_fy);
                for (int lane = 0; lane < 3; ++lane) {
                    const std::int32_t d =
                        static_cast<std::int32_t>(
                            (p >> (lane * 16)) & 0xffffu) -
                        static_cast<std::int32_t>(
                            (c >> (lane * 16)) & 0xffffu);
                    sad +=
                        static_cast<std::uint32_t>(a2r10_int_abs(d));
                }
            }
            if (sad * 1000u > sad_abort_x1000)
                return kA2R10CostInvalid;
        }
    }
    if (valid * 2 < total) return kA2R10CostInvalid;
    const std::uint32_t mean_milli = static_cast<std::uint32_t>(
        sad * 1000u / (valid * 3u));
    *mean_sad_milli_out = mean_milli;
    return mean_milli + penalty_milli;
}

A2R10BlockMatch a2r10_estimate_block_motion(
    const A2R10ImageView& previous, const A2R10ImageView& current,
    std::uint32_t block_x, std::uint32_t block_y,
    std::uint32_t block_w, std::uint32_t block_h,
    std::int32_t predictor_vx, std::int32_t predictor_vy,
    const A2R10BlockMatch* spatial_predictors,
    std::uint32_t spatial_count, std::uint32_t search_radius) noexcept {
    A2R10SampleGrid grid;
    const std::uint32_t step_x = (block_w + 3) / 4;
    const std::uint32_t step_y = (block_h + 3) / 4;
    for (std::uint32_t x = block_x + step_x / 2;
         x < block_x + block_w && grid.count_x < 8; x += step_x)
        grid.xs[grid.count_x++] = x;
    for (std::uint32_t y = block_y + step_y / 2;
         y < block_y + block_h && grid.count_y < 8; y += step_y)
        grid.ys[grid.count_y++] = y;

    A2R10BlockMatch best;
    best.vx = predictor_vx;
    best.vy = predictor_vy;
    best.cost_milli = kA2R10CostInvalid;
    const auto consider = [&](std::int32_t vx, std::int32_t vy) {
        if (vx == best.vx && vy == best.vy && best.valid) return;
        std::uint32_t mean_milli = 0;
        const std::uint32_t cost = a2r10_block_candidate_cost(
            previous, current, grid, vx, vy, predictor_vx,
            predictor_vy, best.cost_milli, &mean_milli);
        if (cost < best.cost_milli) {
            best.vx = vx;
            best.vy = vy;
            best.mean_sad_milli = mean_milli;
            best.cost_milli = cost;
            best.valid = true;
        }
    };
    // Predictors first: global, then spatial (left/top). A
    // near-exact predictor ends the search for this block.
    consider(predictor_vx, predictor_vy);
    for (std::uint32_t i = 0; i < spatial_count; ++i) {
        if (best.valid &&
            best.cost_milli <= kA2R10EarlyAcceptCostMilli)
            return best;
        if (spatial_predictors[i].valid)
            consider(spatial_predictors[i].vx,
                     spatial_predictors[i].vy);
    }
    if (best.valid &&
        best.cost_milli <= kA2R10EarlyAcceptCostMilli)
        return best;

    const std::int32_t radius =
        static_cast<std::int32_t>(search_radius);
    const auto refine = [&](std::int32_t seed_vx, std::int32_t seed_vy,
                            std::int32_t first_step) {
        std::int32_t cx = seed_vx;
        std::int32_t cy = seed_vy;
        for (std::int32_t step = first_step; step >= 1; step /= 2) {
            // Move the centre to the incumbent if it lies in
            // this seed's neighbourhood, then probe 3x3.
            if (a2r10_int_abs(best.vx - cx) <= step &&
                a2r10_int_abs(best.vy - cy) <= step) {
                cx = best.vx;
                cy = best.vy;
            }
            for (std::int32_t dy = -step; dy <= step; dy += step)
                for (std::int32_t dx = -step; dx <= step; dx += step) {
                    if (!dx && !dy) continue;
                    const std::int32_t vx = cx + dx;
                    const std::int32_t vy = cy + dy;
                    if (a2r10_int_abs(vx - predictor_vx) > radius ||
                        a2r10_int_abs(vy - predictor_vy) > radius)
                        continue;
                    consider(vx, vy);
                }
            cx = best.vx;
            cy = best.vy;
        }
    };
    if (best.valid &&
        best.cost_milli <= kA2R10LocalRefineCostMilli) {
        refine(best.vx, best.vy, 4);
        return best;
    }
    // Coarse grid over the full radius, four best seeds kept
    // for refinement (a single seed can sit in a spurious
    // basin on repetitive texture).
    const std::int32_t coarse_step =
        radius >= 16 ? 4 : radius >= 8 ? 2 : 1;
    struct Seed {
        std::int32_t vx, vy;
        std::uint32_t cost;
    };
    Seed seeds[4] = {};
    std::uint32_t seed_count = 0;
    for (std::int32_t dy = -radius; dy <= radius; dy += coarse_step)
        for (std::int32_t dx = -radius; dx <= radius;
             dx += coarse_step) {
            const std::int32_t vx = predictor_vx + dx;
            const std::int32_t vy = predictor_vy + dy;
            std::uint32_t mean_milli = 0;
            // Seeds are ranked on their own cost, not aborted
            // against the incumbent: a seed worse than the
            // predictor can still refine past it.
            const std::uint32_t seed_abort =
                seed_count == 4 ? seeds[3].cost
                                : kA2R10CostInvalid;
            // Coarse ranking on a stride-2 subsample (4 of 16
            // samples): approximate, so it only ranks seeds;
            // the incumbent is updated by full-grid refinement.
            const std::uint32_t cost = a2r10_block_candidate_cost(
                previous, current, grid, vx, vy, predictor_vx,
                predictor_vy, seed_abort, &mean_milli, 2);
            if (cost == kA2R10CostInvalid) continue;
            std::uint32_t pos = seed_count;
            while (pos > 0 && seeds[pos - 1].cost > cost) --pos;
            if (pos < 4) {
                const std::uint32_t last =
                    seed_count < 4 ? seed_count : 3;
                for (std::uint32_t i = last; i > pos; --i)
                    seeds[i] = seeds[i - 1];
                seeds[pos] = {vx, vy, cost};
                if (seed_count < 4) ++seed_count;
            }
        }
    // Refining every seed is the worst-case cost when nothing
    // matches (occlusion everywhere). Seeds already far past
    // the match gate refine only the best one; credible seeds
    // keep the full four-seed refinement.
    const std::uint32_t refine_count =
        seed_count && seeds[0].cost > 160000u ? 1 : seed_count;
    for (std::uint32_t i = 0; i < refine_count; ++i) {
        consider(seeds[i].vx, seeds[i].vy);
        refine(seeds[i].vx, seeds[i].vy, coarse_step / 2);
    }
    return best;
}

// Render one matched block: previous at (x - v/2), current at
// (x + v/2), edge-clamped, blended by permille weights. The
// half-pixel phase is constant across the block; rows whose
// sample rect is fully in frame take the unclamped path.
void a2r10_render_block(const A2R10ImageView& previous,
                        const A2R10ImageView& current,
                        const A2R10ImageMutableView& output,
                        std::uint32_t block_x, std::uint32_t block_y,
                        std::uint32_t block_w, std::uint32_t block_h,
                        std::int32_t vx, std::int32_t vy,
                        std::uint32_t prev_w,
                        std::uint32_t curr_w) noexcept {
    if ((vx & 1) == 0 && (vy & 1) == 0) {
        // Integer-pixel motion: direct packed blend, no
        // half-pixel sampling, clamping only at frame edges.
        const std::int32_t hx = vx / 2;
        const std::int32_t hy = vy / 2;
        for (std::uint32_t y = block_y; y < block_y + block_h;
             ++y) {
            const std::uint32_t prev_y = clamp_coord(
                static_cast<std::int64_t>(y) - hy, previous.height);
            const std::uint32_t curr_y = clamp_coord(
                static_cast<std::int64_t>(y) + hy, current.height);
            const std::uint32_t* prev_row =
                previous.pixels +
                static_cast<std::size_t>(prev_y) *
                    previous.pitch_pixels;
            const std::uint32_t* curr_row =
                current.pixels +
                static_cast<std::size_t>(curr_y) *
                    current.pitch_pixels;
            std::uint32_t* dst = output.pixels +
                                 static_cast<std::size_t>(y) *
                                     output.pitch_pixels;
            for (std::uint32_t x = block_x;
                 x < block_x + block_w; ++x) {
                const std::uint32_t prev_x = clamp_coord(
                    static_cast<std::int64_t>(x) - hx,
                    previous.width);
                const std::uint32_t curr_x = clamp_coord(
                    static_cast<std::int64_t>(x) + hx,
                    current.width);
                dst[x] = a2r10_blend_packed(prev_row[prev_x],
                                            curr_row[curr_x],
                                            prev_w, curr_w);
            }
        }
        return;
    }
    const std::int32_t max_x2 =
        static_cast<std::int32_t>(previous.width - 1) * 2;
    const std::int32_t max_y2 =
        static_cast<std::int32_t>(previous.height - 1) * 2;
    for (std::uint32_t y = block_y; y < block_y + block_h; ++y) {
        const std::int32_t y2 = static_cast<std::int32_t>(y) * 2;
        std::int32_t prev_y2 = y2 - vy;
        std::int32_t curr_y2 = y2 + vy;
        if (prev_y2 < 0) prev_y2 = 0;
        if (prev_y2 > max_y2) prev_y2 = max_y2;
        if (curr_y2 < 0) curr_y2 = 0;
        if (curr_y2 > max_y2) curr_y2 = max_y2;
        const std::uint32_t* prev_row =
            previous.pixels +
            static_cast<std::size_t>(
                static_cast<std::uint32_t>(prev_y2) >> 1) *
                previous.pitch_pixels;
        const std::uint32_t* curr_row =
            current.pixels +
            static_cast<std::size_t>(
                static_cast<std::uint32_t>(curr_y2) >> 1) *
                current.pitch_pixels;
        const bool prev_fy = (prev_y2 & 1) != 0;
        const bool curr_fy = (curr_y2 & 1) != 0;
        std::uint32_t* dst = output.pixels +
                             static_cast<std::size_t>(y) *
                                 output.pitch_pixels;
        for (std::uint32_t x = block_x; x < block_x + block_w; ++x) {
            const std::int32_t x2 =
                static_cast<std::int32_t>(x) * 2;
            std::int32_t prev_x2 = x2 - vx;
            std::int32_t curr_x2 = x2 + vx;
            if (prev_x2 < 0) prev_x2 = 0;
            if (prev_x2 > max_x2) prev_x2 = max_x2;
            if (curr_x2 < 0) curr_x2 = 0;
            if (curr_x2 > max_x2) curr_x2 = max_x2;
            const std::uint64_t p = a2r10_sample_expanded(
                prev_row + (static_cast<std::uint32_t>(prev_x2) >> 1),
                previous.pitch_pixels, (prev_x2 & 1) != 0, prev_fy);
            const std::uint64_t c = a2r10_sample_expanded(
                curr_row + (static_cast<std::uint32_t>(curr_x2) >> 1),
                current.pitch_pixels, (curr_x2 & 1) != 0, curr_fy);
            dst[x] = a2r10_pack_expanded(
                a2r10_blend_expanded(p, c, prev_w, curr_w));
        }
    }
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
        const std::uint32_t blocks_x =
            (output.width + block_size - 1) / block_size;
        // Previous block row's vectors as spatial predictors.
        // Allocation failure only loses the top predictor;
        // synthesis itself never depends on it.
        A2R10BlockMatch* top_row = new (std::nothrow)
            A2R10BlockMatch[blocks_x];
        for (std::uint32_t block_y = 0; block_y < output.height;
             block_y += block_size) {
            const std::uint32_t block_h =
                block_y + block_size <= output.height
                    ? block_size
                    : output.height - block_y;
            A2R10BlockMatch left;
            for (std::uint32_t block_x = 0, bx = 0;
                 block_x < output.width;
                 block_x += block_size, ++bx) {
                const std::uint32_t block_w =
                    block_x + block_size <= output.width
                        ? block_size
                        : output.width - block_x;
                A2R10BlockMatch spatial[2];
                std::uint32_t spatial_count = 0;
                if (left.valid) spatial[spatial_count++] = left;
                if (top_row && block_y && top_row[bx].valid)
                    spatial[spatial_count++] = top_row[bx];
                const A2R10BlockMatch match =
                    a2r10_estimate_block_motion(
                        previous, current, block_x, block_y, block_w,
                        block_h, predictor_vx, predictor_vy, spatial,
                        spatial_count, search_radius);
                left = match;
                if (top_row) top_row[bx] = match;
                ++stats.blocks_total;
                const bool matched =
                    match.valid &&
                    match.mean_sad_milli <=
                        static_cast<std::uint32_t>(
                            kA2R10BlockMatchMaxMeanSad * 1000.0f);
                if (matched) {
                    ++stats.blocks_matched;
                    a2r10_render_block(
                        previous, current, output, block_x, block_y,
                        block_w, block_h, match.vx, match.vy,
                        request.previous_weight_permille,
                        request.current_weight_permille);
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
                        const std::int64_t bx0 = block_x;
                        const std::int64_t bx1 =
                            static_cast<std::int64_t>(block_x) +
                            block_w - 1;
                        const bool interior =
                            bx0 + ox >= 0 && bx0 - ox >= 0 &&
                            bx1 + ox <
                                static_cast<std::int64_t>(
                                    previous.width) &&
                            bx1 - ox <
                                static_cast<std::int64_t>(
                                    current.width);
                        for (std::uint32_t x = block_x;
                             x < block_x + block_w; ++x) {
                            if (interior) {
                                dst[x] = a2r10_blend_packed(
                                    prev_row[static_cast<std::int64_t>(
                                                 x) +
                                             ox],
                                    curr_row[static_cast<std::int64_t>(
                                                 x) -
                                             ox],
                                    request.previous_weight_permille,
                                    request.current_weight_permille);
                                continue;
                            }
                            const std::uint32_t prev_x = clamp_coord(
                                static_cast<std::int64_t>(x) + ox,
                                previous.width);
                            const std::uint32_t curr_x = clamp_coord(
                                static_cast<std::int64_t>(x) - ox,
                                current.width);
                            dst[x] = a2r10_blend_packed(
                                prev_row[prev_x], curr_row[curr_x],
                                request.previous_weight_permille,
                                request.current_weight_permille);
                        }
                    }
                }
            }
        }
        delete[] top_row;
    }
    if (request.stats != nullptr) *request.stats = stats;
    return A2R10Result::ok;
}

}  // namespace pne::gcn8
