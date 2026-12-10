#include "block_upsample_reference.h"

namespace pne::gcn8::host {
namespace {

// Size arithmetic replicated from tools/validate_model_manifest.py
// (reference_layout_sizes). Sizes only; this proves nothing about
// tensor shapes, order, dtype, or math inside a record.
std::size_t align_up(std::size_t v, std::size_t a) {
    return (v + a - 1) / a * a;
}

std::size_t weights_end(std::size_t c) {
    const bool expert = c >= 64;
    const std::size_t count = expert ? c / 32 : 0;
    const std::size_t expand = expert ? count * c * 128 : c * 128;
    return expand + (expert ? (count * 128 * 32 + count * 32 * c)
                            : 128 * c);
}

std::size_t fused_end(std::size_t c) {
    const std::size_t heads = c / 32;
    const std::size_t ffn_skip = weights_end(c) + 16;
    const std::size_t qkv = ffn_skip + c * 2 + 16;
    const std::size_t relative = qkv + 3 * c * c;
    const std::size_t scale = relative + heads * 8192;
    const std::size_t projection = scale + align_up(heads * 4, 16);
    const std::size_t attention_skip = projection + c * c;
    return attention_skip + c * 2;
}

std::size_t upsample_size(std::size_t input_channels, std::size_t c) {
    const std::size_t heads = c / 32;
    const std::size_t narrow_padding = (c == 32) ? 16 : 0;
    const std::size_t ffn_skip =
        weights_end(c) + input_channels * c + narrow_padding;
    const std::size_t transition_scale = ffn_skip + c * 2 + narrow_padding;
    const std::size_t qkv = transition_scale + c * 2;
    const std::size_t relative = qkv + 3 * c * c;
    const std::size_t scale = relative + heads * 8192;
    const std::size_t projection = scale + align_up(heads * 4, 16);
    const std::size_t attention_skip = projection + c * c;
    return attention_skip + c * 2 + 16;
}

const UpsampleGroup* group_for_block(int block_id) noexcept {
    for (const UpsampleGroup& g : kUpsampleGroups) {
        if (block_id >= g.first_block && block_id <= g.last_block) {
            return &g;
        }
    }
    return nullptr;
}

}  // namespace

std::uint32_t upsample_channels_for_block(int block_id) noexcept {
    const UpsampleGroup* g = group_for_block(block_id);
    return g ? g->channels : 0;
}

bool upsample_is_transition_block(int block_id) noexcept {
    const UpsampleGroup* g = group_for_block(block_id);
    return g != nullptr && block_id == g->first_block;
}

std::size_t upsample_manifest_record_bytes(int block_id) noexcept {
    const UpsampleGroup* g = group_for_block(block_id);
    if (!g) return 0;
    const std::size_t c = g->channels;
    return block_id == g->first_block ? upsample_size(2 * c, c)
                                      : fused_end(c) + 16;
}

std::size_t upsample_transition_projection_elements(
    std::uint32_t channels) noexcept {
    return std::size_t{2} * channels * channels;
}

std::uint32_t pixel_shuffle2_required_input_channels(
    std::uint32_t out_channels) noexcept {
    return 4 * out_channels;
}

bool upsample_spatial_dims_known(int /*block_id*/) noexcept {
    return false;  // no H/W per block in the evidence
}

bool upsample_semantics_complete() noexcept {
    return false;  // gate stays closed; see header
}

std::uint32_t upsample_blockers() noexcept {
    return static_cast<std::uint32_t>(
               UpsampleBlocker::block_range_vs_transition_blocks) |
           static_cast<std::uint32_t>(
               UpsampleBlocker::pixel_shuffle_channel_ratio) |
           static_cast<std::uint32_t>(UpsampleBlocker::spatial_dims_unknown) |
           static_cast<std::uint32_t>(
               UpsampleBlocker::weight_record_vs_bindings) |
           static_cast<std::uint32_t>(UpsampleBlocker::skip_tensor_absent) |
           static_cast<std::uint32_t>(UpsampleBlocker::layout_nhwc_vs_nchw) |
           static_cast<std::uint32_t>(UpsampleBlocker::semantics_incomplete);
}

const char* upsample_blocker_name(UpsampleBlocker blocker) noexcept {
    switch (blocker) {
        case UpsampleBlocker::none:
            return "none";
        case UpsampleBlocker::block_range_vs_transition_blocks:
            return "block_range_vs_transition_blocks: .comp/block_graph "
                   "label all 48-69 UPSAMPLE, manifest sizes distinguish "
                   "only 48/56/62/66";
        case UpsampleBlocker::pixel_shuffle_channel_ratio:
            return "pixel_shuffle_channel_ratio: 2x shuffle needs 4x "
                   "input channels, evidenced transition is 2c->c and "
                   ".comp also claims out=in/2";
        case UpsampleBlocker::spatial_dims_unknown:
            return "spatial_dims_unknown: no H/W per block evidenced";
        case UpsampleBlocker::weight_record_vs_bindings:
            return "weight_record_vs_bindings: 1 manifest record vs 8 "
                   "shader bindings w0-w7, no offsets/shapes/dtypes/order";
        case UpsampleBlocker::skip_tensor_absent:
            return "skip_tensor_absent: binding 2 skip has no manifest "
                   "tensor";
        case UpsampleBlocker::layout_nhwc_vs_nchw:
            return "layout_nhwc_vs_nchw: pixel_shuffle_fp32 is NCHW, "
                   ".comp indexes NHWC";
        case UpsampleBlocker::semantics_incomplete:
            return "semantics_incomplete: template/no-op shader, "
                   "semantics_complete=false gate closed";
    }
    return "unknown";
}

UpsampleRefStatus block_upsample_reference(int block_id, const float* in,
                                           std::size_t in_elements,
                                           float* out,
                                           std::size_t out_elements) noexcept {
    if (upsample_channels_for_block(block_id) == 0 || in == nullptr ||
        out == nullptr || in_elements == 0 || out_elements == 0) {
        return UpsampleRefStatus::invalid_argument;
    }
    // Semantics unproven: refuse, write nothing. Inventing the
    // missing math here is exactly what the gate exists to stop.
    return UpsampleRefStatus::gated_semantics_unproven;
}

UpsampleRefStatus transition_projection_2c_to_c(
    const float* in, const float* weight, std::size_t spatial,
    std::uint32_t channels, float* out) noexcept {
    if (in == nullptr || weight == nullptr || out == nullptr ||
        spatial == 0 || channels == 0) {
        return UpsampleRefStatus::invalid_argument;
    }
    const std::size_t in_c = std::size_t{2} * channels;
    for (std::size_t p = 0; p < spatial; ++p) {
        const float* x = in + p * in_c;
        float* y = out + p * channels;
        for (std::uint32_t o = 0; o < channels; ++o) {
            const float* w = weight + std::size_t{o} * in_c;
            float acc = 0.0f;
            for (std::size_t i = 0; i < in_c; ++i) acc += w[i] * x[i];
            y[o] = acc;
        }
    }
    return UpsampleRefStatus::ok_projection_only;
}

}  // namespace pne::gcn8::host
