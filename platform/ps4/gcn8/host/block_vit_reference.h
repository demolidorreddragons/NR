#pragma once

#include <cstddef>

// CPU reference for block_vit (ViT blocks 31-38), used to prove on the
// host that the three stage kernels (block_vit_s1 -> block_vit_s2 ->
// block_vit_s3) reproduce the monolithic block_vit.comp math exactly,
// without a GPU. Both paths mirror their GLSL sources
// operation-for-operation with ascending summation order, so the
// comparison is bit-identical (memcmp), no tolerance needed: the only
// structural differences are that s2 re-sums the exp plane in
// ascending c to recover sum_exp and recomputes
// attn_out[j] = (exp_j / sum_exp) * v[j] inside the projection inner
// loop (same operands/order as the monolithic precomputed attn_out),
// s2/s3 accumulate the LN mean interleaved with the projection loop
// (same ascending addition order), and the residuals are folded into
// the LN expression instead of a separate += (same left-associative
// grouping).
//
// Thread/channel model (preserved quirks of the original shader):
// channels is fixed at 1024 = 64 subgroup lanes x 16 channels per
// lane, and every LayerNorm statistic is over one lane's 16 values
// (mean/var divided by 16), not over all 1024 channels. Attention is
// per-lane and elementwise: score[c] = q[c] * k[c] * attn_scale,
// softmax over the lane's 16 channels, attn_out[c] = prob[c] * v[c]
// (no spatial or cross-lane attention). Weight indexing is likewise
// per-lane: QKV reads w2[(lane*16 + c)*16 + j] with K at +16*1024
// and V at +32*1024, the output projection reads
// w3[(lane*16 + c)*16 + j], FFN expand reads
// w6[(lane*64 + i)*16 + j] (i in 0..63) and FFN project reads
// w7[(lane*16 + c)*64 + i]; each output therefore only mixes its own
// lane's 16 inputs. LN3 has no weight/bias, and the residuals add
// ln_out (after LN2) and ln2_out (after LN3), never the block input.
// gelu is the tanh approximation from dlss_nr_common.glsl with its
// constants rounded to float, as in GLSL. inversesqrt is modeled as
// 1.0f / sqrtf and exp/tanh use the float std:: overloads in both
// paths, so this proves decomposition equivalence only; it does not
// prove GPU transcendental bit-exactness, PSBC codegen, or hardware
// behavior.

namespace pne::gcn8::host {

inline constexpr std::size_t kBlockVitChannels = 1024;
inline constexpr std::size_t kBlockVitLanes = 64;
inline constexpr std::size_t kBlockVitChannelsPerLane = 16;
// Weight element counts implied by the per-lane indexing above.
inline constexpr std::size_t kBlockVitW0Size = 1024;   // LN gain
inline constexpr std::size_t kBlockVitW1Size = 1024;   // LN bias
inline constexpr std::size_t kBlockVitW2Size = 49152;  // QKV (3 x 16384)
inline constexpr std::size_t kBlockVitW3Size = 16384;  // attn proj
inline constexpr std::size_t kBlockVitW4Size = 1024;   // LN2 gain
inline constexpr std::size_t kBlockVitW5Size = 1024;   // LN2 bias
inline constexpr std::size_t kBlockVitW6Size = 65536;  // FFN expand
inline constexpr std::size_t kBlockVitW7Size = 65536;  // FFN project

struct BlockVitParams {
    float ln_eps;
    float attn_scale;
};

struct BlockVitWeights {
    const float* w0;
    const float* w1;
    const float* w2;
    const float* w3;
    const float* w4;
    const float* w5;
    const float* w6;
    const float* w7;
};

// input: spatial*kBlockVitChannels, output: spatial*kBlockVitChannels
// at the same per-position channel offsets as the shader's
// output_intermediate[spatial*channels + lane*16 + c].
void block_vit_monolithic(const float* input, const BlockVitWeights& weights,
                          std::size_t spatial, const BlockVitParams& params,
                          float* out);

// Same math split as block_vit_s1 (LN + QKV + scores + exp),
// block_vit_s2 (attn proj + LN2 + residual) and block_vit_s3
// (FFN + LN3 + residual), with a barrier between stages.
// buffer12 is caller-owned scratch of 3*spatial*kBlockVitChannels
// floats holding s1's three planes (ln_out, exp(score - max), v),
// each spatial*kBlockVitChannels; s3 writes the final result into
// plane 0 of buffer12 exactly like the real dispatch, and it is
// copied to out (spatial*kBlockVitChannels) for comparison.
// buffer11 is caller-owned scratch of spatial*kBlockVitChannels
// floats holding ln2_out between s2 and s3.
void block_vit_staged(const float* input, const BlockVitWeights& weights,
                      std::size_t spatial, const BlockVitParams& params,
                      float* buffer12, float* buffer11, float* out);

}  // namespace pne::gcn8::host
