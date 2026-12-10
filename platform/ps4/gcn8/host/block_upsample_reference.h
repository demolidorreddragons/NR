#pragma once

#include <cstddef>
#include <cstdint>

// CPU reference for the block_upsample range (blocks 48-69),
// parametrized ONLY by what the repo evidences today. It does NOT
// implement upsample semantics, because those are not proven:
//
// Evidenced (tools/validate_model_manifest.py reference_layout_sizes,
// platform/ps4/gcn8/shaders/block_upsample.comp,
// platform/ps4/gcn8/ps4/block_graph.cpp,
// platform/ps4/gcn8/host/stage_sequence.cpp):
//   * Channel groups: 256 (48-55), 128 (56-61), 64 (62-65),
//     32 (66-69).
//   * Only the first block of each group (48/56/62/66) has a
//     distinct manifest record size, upsample_size(2c, c); the
//     remaining blocks use fused_end(c) + 16, i.e. the fused-block
//     size. So the manifest distinguishes 4 transition blocks,
//     while the .comp header and block_graph.cpp label all of
//     48-69 UPSAMPLE. Both statements are encoded below; neither
//     is silently preferred.
//   * The size delta of a transition record over a fused record
//     is 2c*c plus a small scale/padding term, consistent with a
//     2c -> c projection existing in the record. Record-internal
//     offset, shape order, dtype and layout are NOT evidenced.
//   * Shader bindings: input 0, skip 2, weights w0-w7 at 3-10,
//     intermediate in 11, intermediate out 12. The manifest has
//     exactly one weight record per block in 48-69 and no skip
//     tensor record, so the 1-record <-> 8-binding split and the
//     skip source are unproven.
//   * block_upsample.comp is a template/no-op (stages 2-5 are
//     comments, binding 12 is never written, 24 B of GCN) and
//     stage_sequence.cpp keeps semantics_complete=false. That
//     gate stays closed: upsample_semantics_complete() is false
//     and block_upsample_reference() refuses to write output.
//
// Contradictions kept explicit (see UpsampleBlocker):
//   * 48-69 all-UPSAMPLE (.comp/block_graph) vs only 48/56/62/66
//     distinguished (manifest sizes).
//   * .comp claims out_channels = in_channels/2 at 2x spatial AND
//     pixel-shuffle [C*4,H,W] -> [C,2H,2W]; a 2x shuffle needs
//     4x output channels on input, the evidenced transition is
//     2c -> c (ratio 2). Both cannot describe the same tensor.
//   * No per-block H/W is evidenced anywhere.
//   * cpu_reference pixel_shuffle_fp32 is NCHW; the .comp indexes
//     NHWC ((h*W+w)*channels). Layout of the real tensors is
//     unproven either way.
//
// The one implementable piece is the shape-proved 2c -> c linear
// projection as a caller-declared-layout primitive
// (transition_projection_2c_to_c). Its weight order/layout is a
// parameter of the call, NOT a claim about the model record.

namespace pne::gcn8::host {

struct UpsampleGroup {
    int first_block;
    int last_block;
    std::uint32_t channels;  // c for the group
};

inline constexpr UpsampleGroup kUpsampleGroups[4] = {
    {48, 55, 256},
    {56, 61, 128},
    {62, 65, 64},
    {66, 69, 32},
};

inline constexpr int kUpsampleFirstBlock = 48;
inline constexpr int kUpsampleLastBlock = 69;
// Shader binding contract from block_upsample.comp.
inline constexpr std::uint32_t kUpsampleInputBinding = 0;
inline constexpr std::uint32_t kUpsampleSkipBinding = 2;
inline constexpr std::uint32_t kUpsampleFirstWeightBinding = 3;
inline constexpr std::uint32_t kUpsampleWeightBindingCount = 8;  // w0-w7, 3-10
inline constexpr std::uint32_t kUpsampleIntermediateInBinding = 11;
inline constexpr std::uint32_t kUpsampleIntermediateOutBinding = 12;
// Manifest evidence: one layer0.layer record per block 48-69.
inline constexpr std::uint32_t kUpsampleManifestRecordsPerBlock = 1;
inline constexpr bool kUpsampleSkipTensorInManifest = false;

// 0 when block_id is outside 48-69.
std::uint32_t upsample_channels_for_block(int block_id) noexcept;

// True only for 48/56/62/66 (manifest-distinguished transitions).
bool upsample_is_transition_block(int block_id) noexcept;

// Manifest record byte length for a block in 48-69, replicating
// reference_layout_sizes() arithmetic (sizes only; no semantics).
// 0 when block_id is outside 48-69.
std::size_t upsample_manifest_record_bytes(int block_id) noexcept;

// Element count of the shape-proved 2c -> c projection: 2c*c.
// (Dtype/byte width inside the record is not evidenced.)
std::size_t upsample_transition_projection_elements(
    std::uint32_t channels) noexcept;

// Input channels a factor-2 pixel shuffle would require to emit
// out_channels: 4 * out_channels. Compare with the evidenced
// 2c -> c transition (ratio 2, not 4).
std::uint32_t pixel_shuffle2_required_input_channels(
    std::uint32_t out_channels) noexcept;

// No per-block spatial dims are evidenced; always false today.
bool upsample_spatial_dims_known(int block_id) noexcept;

// The semantics gate. Stays false until real model/weights plus
// numeric boundary vectors prove the block math.
bool upsample_semantics_complete() noexcept;

enum class UpsampleBlocker : std::uint32_t {
    none = 0,
    // .comp/block_graph: all 48-69 UPSAMPLE; manifest sizes
    // distinguish only 48/56/62/66.
    block_range_vs_transition_blocks = 1u << 0,
    // 2x pixel-shuffle needs 4x channels; evidenced transition
    // is 2c -> c, and .comp also claims out = in/2.
    pixel_shuffle_channel_ratio = 1u << 1,
    // No H/W per block anywhere in the evidence.
    spatial_dims_unknown = 1u << 2,
    // 1 manifest record vs 8 shader weight bindings w0-w7, with
    // no offsets/shapes/dtypes/order for the split.
    weight_record_vs_bindings = 1u << 3,
    // Binding 2 skip input has no tensor in the manifest.
    skip_tensor_absent = 1u << 4,
    // pixel_shuffle_fp32 is NCHW, .comp indexes NHWC.
    layout_nhwc_vs_nchw = 1u << 5,
    // Template/no-op shader; semantics_complete=false gate.
    semantics_incomplete = 1u << 6,
};

std::uint32_t upsample_blockers() noexcept;  // bitmask of the above
const char* upsample_blocker_name(UpsampleBlocker blocker) noexcept;

enum class UpsampleRefStatus {
    ok_projection_only,
    gated_semantics_unproven,
    invalid_argument,
};

// Full-block reference entry point. While semantics are unproven
// it returns gated_semantics_unproven and writes NOTHING to out
// (mirrors the no-op shader instead of inventing math).
UpsampleRefStatus block_upsample_reference(int block_id,
                                           const float* in,
                                           std::size_t in_elements,
                                           float* out,
                                           std::size_t out_elements) noexcept;

// Shape-proved piece only: per-position linear map 2c -> c.
// Caller-declared layout: in[spatial][2c] row-major,
// weight[c][2c] row-major, out[spatial][c]. No bias (none is
// evidenced), no activation, no spatial change. This convention
// is a parameter, not a claim about the model record layout.
UpsampleRefStatus transition_projection_2c_to_c(
    const float* in, const float* weight, std::size_t spatial,
    std::uint32_t channels, float* out) noexcept;

}  // namespace pne::gcn8::host
