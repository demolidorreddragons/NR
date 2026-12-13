#ifndef PNE_GCN8_FRAME_GENERATOR_PRESENTATION_H
#define PNE_GCN8_FRAME_GENERATOR_PRESENTATION_H

#include <cstddef>
#include <cstdint>

#include "display_overlay.h"
#include "frame_generator.h"

namespace pne::gcn8 {

// Frame Generator presentation contract: fail-closed gate
// between "a generated frame was synthesized" and "a generated
// frame may be shown". Two presentation modes:
// - midpoint (default): insert an own flip halfway between
//   real frames. No executor exists for it and on device the
//   flip queue never drains (min_pending=1), so this mode can
//   never authorize presentation: the strongest verdict is
//   evidence_complete=true with the single remaining blocker
//   presentation_executor_unimplemented, action always the
//   plain-flip fallback. Its pending==0 requirement (plugin
//   planner) is not relaxed by the other mode.
// - substitute_next_flip: the generated surface takes the
//   queue slot of the game's next flip and the real frame is
//   queued immediately behind it (plugin fg_substitute_flip.h,
//   opt-in off by default, one-shot proof). This mode may
//   authorize presentation -- may_present_generated is not
//   structural -- but only when every blocker below is
//   cleared by consistent evidence including an executed
//   substitution proof and explicit opt-in. No such proof
//   exists on device yet, so today every real input still
//   falls back.
//
// Named blockers (bitmask: all that apply are reported, so a
// log line shows every missing proof at once):
// - display_identity_unproven: full identity evidence is
//   incomplete. On device (2026-12-10, build 8e79b8e)
//   flip_status correlated currentBuffer with the submitted
//   index in 29/30 consecutive samples (indices 0/1/2,
//   pending=3; see frame_gen_flip_identity_evaluate), but
//   that capture had disp_num=0 (registration missed before
//   lazy hook install), so registration generation/layout/
//   coherency are still unproven and the bubble stays gated.
// - display_surface_unqualified: surface is not the qualified
//   A2R10G10B10 display surface (format/tiling/geometry/pitch).
// - coherent_two_frame_capture_missing: no proven coherent
//   capture of two consecutive real frames (distinct buffers,
//   consecutive sequences, monotonic sane timestamps, same
//   registration generation and geometry, capture complete).
// - generated_surface_missing: no owned generated-frame
//   surface distinct from every display/capture buffer.
// - own_flip_unproven: presenting an extra frame with our
//   own flip is not proven on device.
// - own_pacing_unproven: midpoint pacing is not proven
//   (generated frame halfway, current real frame delayed by
//   the same half interval, deadlines still in the future).
// - fallback_unproven: abandoning the generated frame and
//   plain-flipping the real frame is not proven executable
//   before the generated frame's presentation deadline.
// - fg_decision_blocked: frame_generator_evaluate did not
//   authorize generation for this pair.
// - presentation_executor_unimplemented: always set in
//   midpoint mode; cleared in substitute mode only by the
//   executed substitution proof below.
// - substitute_opt_in_missing / substitute_unproven:
//   substitute mode only -- explicit opt-in absent, or the
//   executed substitution (generated present, substituted
//   real present immediately after, half-interval spacing)
//   not proven for this generation.
//
// Evidence structs are claims supplied by a future device
// layer; this contract cross-checks their mutual consistency
// (generations, geometry, indices, sequences, timestamps,
// pacing arithmetic) so stale or mismatched proof from a
// previous registration/title cannot combine into a pass.

enum class FrameGenPresentationBlocker : std::uint32_t {
    none = 0,
    display_identity_unproven = 1u << 0,
    display_surface_unqualified = 1u << 1,
    coherent_two_frame_capture_missing = 1u << 2,
    generated_surface_missing = 1u << 3,
    own_flip_unproven = 1u << 4,
    own_pacing_unproven = 1u << 5,
    fallback_unproven = 1u << 6,
    fg_decision_blocked = 1u << 7,
    presentation_executor_unimplemented = 1u << 8,
    substitute_opt_in_missing = 1u << 9,
    substitute_unproven = 1u << 10,
};

enum class FrameGenPresentationMode : std::uint8_t {
    midpoint = 0,             // default; never authorizes
    substitute_next_flip = 1, // fg_substitute_flip.h path
};

constexpr std::uint32_t frame_gen_presentation_blocker_bit(
    FrameGenPresentationBlocker blocker) noexcept {
    return static_cast<std::uint32_t>(blocker);
}

struct FrameGenDisplayIdentityEvidence {
    // Proven on device that display_buffer_index is the buffer
    // scanout presents for registration_generation, and that
    // layout (base/Neo tiling interpretation) is the proven one.
    bool scanout_identity_proven = false;
    bool layout_proven = false;
    DisplayGpuMode layout = DisplayGpuMode::base;
    std::uint64_t registration_generation = 0;
    // Absolute VideoOut indices: the game range is
    // [registered_start_index, +registered_buffer_count).
    // Assuming start 0 misjudged every title registering at a
    // nonzero start (capture/display/generated all absolute).
    std::int32_t registered_start_index = 0;
    std::uint32_t registered_buffer_count = 0;
    std::int32_t display_buffer_index = -1;
    DisplaySurface surface{};
};

struct FrameGenCapturedFrameEvidence {
    // capture_complete: the frame's pixels are fully written
    // and readable; coherent: readback is one whole frame, not
    // a torn mix of two. Both are device proofs, not defaults.
    bool capture_complete = false;
    bool coherent = false;
    std::uint64_t sequence = 0;
    std::uint64_t timestamp_us = 0;
    std::int32_t buffer_index = -1;
    std::uint64_t registration_generation = 0;
    DisplaySurface surface{};
};

struct FrameGenCaptureEvidence {
    FrameGenCapturedFrameEvidence previous;
    FrameGenCapturedFrameEvidence current;
};

struct FrameGenGeneratedSurfaceEvidence {
    // Owned by NR (not one of the game's registered buffers),
    // so writing it can never corrupt a real frame.
    bool owned = false;
    std::int32_t buffer_index = -1;  // must differ from all above
    std::uint64_t registration_generation = 0;
    DisplaySurface surface{};
};

struct FrameGenOwnFlipEvidence {
    bool flip_proven = false;
    bool pacing_proven = false;
    std::uint64_t proof_generation = 0;
    // Planned presentation timeline (hook-clock microseconds).
    // Midpoint: generated exactly halfway between previous and
    // current. Substitute: generated takes the current frame's
    // slot (previous + one frame interval) and the current
    // real frame follows half an interval later.
    std::uint64_t now_us = 0;
    std::uint64_t previous_present_us = 0;
    std::uint64_t generated_present_us = 0;
    std::uint64_t current_present_us = 0;
};

struct FrameGenFallbackEvidence {
    // Plain-flip fallback proven executable, with the decision
    // to abandon still available at fallback_decision_by_us.
    bool plain_flip_fallback_proven = false;
    std::uint64_t proof_generation = 0;
    std::uint64_t fallback_decision_by_us = 0;
};

struct FrameGenSubstituteEvidence {
    // Executed substitution proof (fg_substitute_flip.h):
    // generated presented in the next game flip's slot, the
    // substituted real index presented immediately after it.
    bool opt_in = false;
    bool executed_proven = false;
    bool pacing_proven = false;
    bool real_flip_after_proven = false;
    std::uint64_t proof_generation = 0;
    std::int32_t substituted_real_index = -1;
};

struct FrameGenPresentationInput {
    FrameGenPresentationMode mode =
        FrameGenPresentationMode::midpoint;
    FrameGenSubstituteEvidence substitute;
    FrameGeneratorDecision decision;
    FrameGenDisplayIdentityEvidence identity;
    FrameGenCaptureEvidence capture;
    FrameGenGeneratedSurfaceEvidence generated_surface;
    FrameGenOwnFlipEvidence own_flip;
    FrameGenFallbackEvidence fallback;
};

enum class FrameGenPresentationAction : std::uint8_t {
    fallback_plain_flip,
    // Substitute mode with zero blockers only.
    present_generated_substitute_next_flip,
};

struct FrameGenPresentationVerdict {
    FrameGenPresentationAction action =
        FrameGenPresentationAction::fallback_plain_flip;
    // True only in substitute mode with zero blockers.
    bool may_present_generated = false;
    // False only when may_present_generated is true.
    bool fallback_plain_flip = true;
    // Midpoint: every blocker except the executor blocker
    // cleared. Substitute: zero blockers.
    bool evidence_complete = false;
    std::uint32_t blockers = 0;  // FrameGenPresentationBlocker bits
    // Lowest set blocker bit, for one-line logging.
    FrameGenPresentationBlocker primary_blocker =
        FrameGenPresentationBlocker::presentation_executor_unimplemented;
};

FrameGenPresentationVerdict frame_generator_presentation_evaluate(
    const FrameGenPresentationInput& input) noexcept;

const char* frame_gen_presentation_blocker_string(
    FrameGenPresentationBlocker blocker) noexcept;

// ---- Flip-status identity correlation -------------------------
//
// Pure validator for a consecutive flip_status sample burst
// (the shape logged by flip_status_probe.h). "Correlated"
// means currentBuffer tracked the submitted index through a
// full rotation with monotonic flipArg -- the device result
// above. It does NOT prove layout, coherency, capture, an
// owned generated surface, own-flip/pacing/fallback, or an
// executor, and it never clears display_identity_unproven by
// itself: that blocker also requires registration generation
// and layout evidence this sequence does not carry.
//
// A mismatch is tolerated only as one-step skew (current ==
// previous or next submitted; the single 29/30 device case
// was current one ahead) and only
// for at most one sample in ten; anything else fails closed.

struct FrameGenFlipStatusSample {
    std::int32_t status_result = -1;
    std::int32_t submitted_index = -1;
    std::int32_t current_buffer = -1;
    std::int64_t flip_arg = 0;
    std::int32_t num_flip_pending = -1;
    std::uint32_t flip_mode = 0;
};

struct FrameGenFlipIdentityVerdict {
    bool correlated = false;
    std::uint32_t samples = 0;
    std::uint32_t matches = 0;
    std::uint32_t skew_mismatches = 0;
    std::uint32_t invalid_samples = 0;
};

// Requires >= 30 consecutive samples over expected_buffer_count
// (>= 2) rotating buffers: every status call succeeded, mode
// stable, indices in range, submitted advances by one modulo
// the count each step, flipArg increases by exactly one, and
// pending stays within [0, expected_buffer_count].
FrameGenFlipIdentityVerdict frame_gen_flip_identity_evaluate(
    const FrameGenFlipStatusSample* samples, std::size_t count,
    std::uint32_t expected_buffer_count) noexcept;

// Executor-facing plan: presentation verdict plus identity
// correlation, in one fail-closed value. Building a plan is
// not executing it -- action stays fallback_plain_flip and
// may_present_generated stays false in this revision.
struct FrameGenPresentationPlan {
    FrameGenPresentationVerdict verdict;
    FrameGenFlipIdentityVerdict identity;
};

FrameGenPresentationPlan frame_generator_presentation_plan(
    const FrameGenPresentationInput& input,
    const FrameGenFlipStatusSample* samples, std::size_t count,
    std::uint32_t expected_buffer_count) noexcept;

// ---- A2R10G10B10 reference conversion / synthesis --------------
//
// Logical row-major A2R10G10B10 (alpha 2 bits, R/G/B 10 bits,
// pitch in pixels). This is a host reference for the real
// display format; it does NOT read or write the tiled
// (tiling=0) scanout buffers and claims no de-tile/re-tile or
// coherency. Feeding it requires the coherent capture above;
// presenting its output requires the executor above. Both
// exist only as host references (frame_capture_evidence.h,
// frame_generator_executor.h) and neither runs on the console,
// so nothing here reaches the screen.
//
// Synthesis is the native-depth counterpart of the RGBA8
// global-translation warp+blend: previous sampled at
// (x + offset, y + offset_y), current at (x - offset,
// y - offset_y), edge-clamped, blended in 10-bit by permille
// weights. It is a reference, not block matching and not a
// shader; CPU cost at 3840x2160 is not realtime and no such
// claim is made.

struct A2R10Pixel {
    std::uint8_t alpha2 = 0;   // 0..3
    std::uint16_t r10 = 0;     // 0..1023
    std::uint16_t g10 = 0;
    std::uint16_t b10 = 0;
};

// False (out untouched) when any channel is out of range.
bool a2r10_pack(const A2R10Pixel& pixel,
                std::uint32_t* out_packed) noexcept;
A2R10Pixel a2r10_unpack(std::uint32_t packed) noexcept;

// RGBA8 <-> A2R10G10B10, rounded scaling. RGB round-trips
// exactly for all 256 values; alpha keeps only 4 levels
// (0/85/170/255), which is inherent to the format.
std::uint32_t a2r10_from_rgba8(std::uint8_t r, std::uint8_t g,
                               std::uint8_t b,
                               std::uint8_t a) noexcept;
void a2r10_to_rgba8(std::uint32_t packed, std::uint8_t* r,
                    std::uint8_t* g, std::uint8_t* b,
                    std::uint8_t* a) noexcept;

struct A2R10ImageView {
    const std::uint32_t* pixels = nullptr;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t pitch_pixels = 0;  // >= width
};

struct A2R10ImageMutableView {
    std::uint32_t* pixels = nullptr;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t pitch_pixels = 0;  // >= width
};

enum class A2R10Result : std::uint8_t {
    ok,
    invalid_argument,   // null pixels / zero geometry / bad pitch
    invalid_format,     // RGBA8 side is not FramePixelFormat::rgba8
    geometry_mismatch,  // input/output dimensions differ
    invalid_weights,    // permille weights do not sum to 1000
    invalid_offset,     // offset magnitude beyond the frame
    output_aliases_input,
};

// On any result other than ok the output is not written at
// all (padding beyond width in each row is never written).
// Previous and current must also be distinct buffers: an
// aliased pair is one frame, not a bracketing pair, and is
// rejected with invalid_argument.
A2R10Result a2r10_convert_from_rgba8(
    const FrameImageView& rgba8,
    const A2R10ImageMutableView& output) noexcept;
A2R10Result a2r10_convert_to_rgba8(
    const A2R10ImageView& input,
    const FrameImageMutableView& rgba8_output) noexcept;

// Warp+blend synthesis in native 10-bit depth (alpha2 blended
// the same way, rounded). offset_*_pixels is the integer
// half-step content offset; see sign convention above.
A2R10Result a2r10_synthesize(const A2R10ImageView& previous,
                             const A2R10ImageView& current,
                             const A2R10ImageMutableView& output,
                             std::int32_t offset_x_pixels,
                             std::int32_t offset_y_pixels,
                             std::uint32_t previous_weight_permille,
                             std::uint32_t current_weight_permille) noexcept;

// ---- Block-motion synthesis (v15) ---------------------------
//
// Same midway frame as a2r10_synthesize, but motion is
// estimated per block instead of one global translation: the
// RGBA8 frame_generator_synthesize block-matching contract,
// ported to native 10-bit depth so the executor path (the
// only synthesis that can reach the A2R10 generated surface)
// stops ignoring local motion. For each block an integer
// content-displacement vector v (previous -> current, pixels)
// is searched around the global predictor v = -2 * offset
// within +-search_radius, minimizing the symmetric SAD
// between previous sampled at (x - v/2) and current at
// (x + v/2) on a subsampled grid, plus a deviation penalty
// (0.8 mean-SAD units per pixel, the 10-bit scaling of the
// RGBA 0.2) so flat/ambiguous blocks keep the global motion.
// A block whose best mean SAD exceeds
// kA2R10BlockMatchMaxMeanSad (80.0: the RGBA 20.0 gate scaled
// x4 for 10-bit channels) falls back to the plain global
// blend for that block; no pixel is invented beyond the two
// source frames. Single-level blocks only in this revision:
// a block straddling a motion boundary fails the SAD gate
// and takes the global fallback instead of subdividing (the
// RGBA quadtree port is a follow-up once block-level is
// proven on device). Frames too small for at least 2x2
// blocks, or global_translation mode, run the exact
// a2r10_synthesize global path (stats.blocks_total == 0).
// Validation is identical to a2r10_synthesize, plus block
// params: block_size 0 = default 16, otherwise 8..32;
// search_radius 0 = default 16, otherwise <= 32; an
// out-of-range value is invalid_argument and the output is
// not written at all. stats is optional; when non-null it
// must not alias any frame buffer.

enum class A2R10MotionEstimation : std::uint8_t {
    block_matching = 0,
    global_translation,
};

inline constexpr std::uint32_t kA2R10DefaultBlockSizePixels = 16;
inline constexpr std::uint32_t kA2R10MinBlockSizePixels = 8;
inline constexpr std::uint32_t kA2R10MaxBlockSizePixels = 32;
inline constexpr std::uint32_t kA2R10DefaultSearchRadiusPixels = 16;
inline constexpr std::uint32_t kA2R10MaxSearchRadiusPixels = 32;
inline constexpr float kA2R10BlockMatchMaxMeanSad = 80.0f;

struct A2R10BlockStats {
    std::uint32_t blocks_total = 0;
    std::uint32_t blocks_matched = 0;   // warped by block vector
    std::uint32_t blocks_fallback = 0;  // global blend (bad match)
};

struct A2R10BlockSynthesisRequest {
    A2R10ImageView previous;
    A2R10ImageView current;
    A2R10ImageMutableView output;
    std::int32_t offset_x_pixels = 0;
    std::int32_t offset_y_pixels = 0;
    std::uint32_t previous_weight_permille = 0;
    std::uint32_t current_weight_permille = 0;
    A2R10MotionEstimation motion_estimation =
        A2R10MotionEstimation::block_matching;
    std::uint32_t block_size_pixels = 0;     // 0 = default 16
    std::uint32_t search_radius_pixels = 0;  // 0 = default 16
    A2R10BlockStats* stats = nullptr;
};

A2R10Result a2r10_synthesize_blocks(
    const A2R10BlockSynthesisRequest& request) noexcept;

const char* a2r10_result_string(A2R10Result result) noexcept;

}  // namespace pne::gcn8

#endif
