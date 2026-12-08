// Bit-identity between the monolithic expression chains and the
// staged accumulator loops holds only without FMA contraction, which
// would fuse mul+add differently in the two forms under optimization
// on FMA-capable targets. Disable contraction for this translation
// unit (MSVC's default /fp:precise already does not contract).
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("-ffp-contract=off")
#endif

#include "block_fused_reference.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace pne::gcn8::host {
namespace {

constexpr std::size_t kChannels = 4;
constexpr std::size_t kHidden = 16;

// gelu() from dlss_nr_common.glsl, float literals as in GLSL.
float gelu(float x) {
    const float x3 = x * x * x;
    const float inner = 0.7978845608028654f * (x + 0.044715f * x3);
    const float tanh_inner = std::tanh(inner);
    return 0.5f * x * (1.0f + tanh_inner);
}

// GLSL inversesqrt(), via host libm in both paths.
float inversesqrt(float x) { return 1.0f / std::sqrt(x); }

// ------------------------------------------------------------------
// Monolithic path: mirrors block_fused.comp (HEAD) for one position,
// including its unrolled left-associative expression chains.
// ------------------------------------------------------------------
void fused_monolithic_position(const float* input_pixel,
                               const BlockFusedWeights& w,
                               const BlockFusedParams& params,
                               float* final_out) {
    const float* w0 = w.w0;
    const float* w1 = w.w1;
    const float* w2 = w.w2;
    const float* w3 = w.w3;
    const float* w4 = w.w4;
    const float* w5 = w.w5;
    const float* w6 = w.w6;
    const float* w7 = w.w7;

    // STAGE 1: input projection (pointwise), bias last.
    float projected[4];
    projected[0] = input_pixel[0] * w0[0] + input_pixel[1] * w0[1] +
                   input_pixel[2] * w0[2] + input_pixel[3] * w0[3] + w1[0];
    projected[1] = input_pixel[0] * w0[4] + input_pixel[1] * w0[5] +
                   input_pixel[2] * w0[6] + input_pixel[3] * w0[7] + w1[1];
    projected[2] = input_pixel[0] * w0[8] + input_pixel[1] * w0[9] +
                   input_pixel[2] * w0[10] + input_pixel[3] * w0[11] + w1[2];
    projected[3] = input_pixel[0] * w0[12] + input_pixel[1] * w0[13] +
                   input_pixel[2] * w0[14] + input_pixel[3] * w0[15] + w1[3];

    // STAGE 2: LayerNorm, no weight/bias.
    const float mean =
        (projected[0] + projected[1] + projected[2] + projected[3]) * 0.25f;

    float var = 0.0f;
    const float diff0 = projected[0] - mean;
    var += diff0 * diff0;
    const float diff1 = projected[1] - mean;
    var += diff1 * diff1;
    const float diff2 = projected[2] - mean;
    var += diff2 * diff2;
    const float diff3 = projected[3] - mean;
    var += diff3 * diff3;
    var *= 0.25f;

    float ln_out[4];
    const float inv_std = inversesqrt(var + params.ln_eps);
    ln_out[0] = (projected[0] - mean) * inv_std;
    ln_out[1] = (projected[1] - mean) * inv_std;
    ln_out[2] = (projected[2] - mean) * inv_std;
    ln_out[3] = (projected[3] - mean) * inv_std;

    // STAGE 3: QKV projections (no bias), per-channel self-attention.
    float q[4], k[4], v[4];
    q[0] = ln_out[0] * w2[0] + ln_out[1] * w2[1] + ln_out[2] * w2[2] +
           ln_out[3] * w2[3];
    q[1] = ln_out[0] * w2[4] + ln_out[1] * w2[5] + ln_out[2] * w2[6] +
           ln_out[3] * w2[7];
    q[2] = ln_out[0] * w2[8] + ln_out[1] * w2[9] + ln_out[2] * w2[10] +
           ln_out[3] * w2[11];
    q[3] = ln_out[0] * w2[12] + ln_out[1] * w2[13] + ln_out[2] * w2[14] +
           ln_out[3] * w2[15];

    k[0] = ln_out[0] * w3[0] + ln_out[1] * w3[1] + ln_out[2] * w3[2] +
           ln_out[3] * w3[3];
    k[1] = ln_out[0] * w3[4] + ln_out[1] * w3[5] + ln_out[2] * w3[6] +
           ln_out[3] * w3[7];
    k[2] = ln_out[0] * w3[8] + ln_out[1] * w3[9] + ln_out[2] * w3[10] +
           ln_out[3] * w3[11];
    k[3] = ln_out[0] * w3[12] + ln_out[1] * w3[13] + ln_out[2] * w3[14] +
           ln_out[3] * w3[15];

    v[0] = ln_out[0] * w4[0] + ln_out[1] * w4[1] + ln_out[2] * w4[2] +
           ln_out[3] * w4[3];
    v[1] = ln_out[0] * w4[4] + ln_out[1] * w4[5] + ln_out[2] * w4[6] +
           ln_out[3] * w4[7];
    v[2] = ln_out[0] * w4[8] + ln_out[1] * w4[9] + ln_out[2] * w4[10] +
           ln_out[3] * w4[11];
    v[3] = ln_out[0] * w4[12] + ln_out[1] * w4[13] + ln_out[2] * w4[14] +
           ln_out[3] * w4[15];

    float attn_scores[4];
    float max_score = -std::numeric_limits<float>::infinity();  // -1.0/0.0
    attn_scores[0] = q[0] * k[0] * params.attn_scale;
    max_score = std::max(max_score, attn_scores[0]);
    attn_scores[1] = q[1] * k[1] * params.attn_scale;
    max_score = std::max(max_score, attn_scores[1]);
    attn_scores[2] = q[2] * k[2] * params.attn_scale;
    max_score = std::max(max_score, attn_scores[2]);
    attn_scores[3] = q[3] * k[3] * params.attn_scale;
    max_score = std::max(max_score, attn_scores[3]);

    float sum_exp = 0.0f;
    attn_scores[0] = std::exp(attn_scores[0] - max_score);
    sum_exp += attn_scores[0];
    attn_scores[1] = std::exp(attn_scores[1] - max_score);
    sum_exp += attn_scores[1];
    attn_scores[2] = std::exp(attn_scores[2] - max_score);
    sum_exp += attn_scores[2];
    attn_scores[3] = std::exp(attn_scores[3] - max_score);
    sum_exp += attn_scores[3];

    attn_scores[0] /= sum_exp;
    attn_scores[1] /= sum_exp;
    attn_scores[2] /= sum_exp;
    attn_scores[3] /= sum_exp;

    float attn_out[4];
    attn_out[0] = attn_scores[0] * v[0];
    attn_out[1] = attn_scores[1] * v[1];
    attn_out[2] = attn_scores[2] * v[2];
    attn_out[3] = attn_scores[3] * v[3];

    float attn_proj[4];
    attn_proj[0] = attn_out[0] * w5[0] + attn_out[1] * w5[1] +
                   attn_out[2] * w5[2] + attn_out[3] * w5[3];
    attn_proj[1] = attn_out[0] * w5[4] + attn_out[1] * w5[5] +
                   attn_out[2] * w5[6] + attn_out[3] * w5[7];
    attn_proj[2] = attn_out[0] * w5[8] + attn_out[1] * w5[9] +
                   attn_out[2] * w5[10] + attn_out[3] * w5[11];
    attn_proj[3] = attn_out[0] * w5[12] + attn_out[1] * w5[13] +
                   attn_out[2] * w5[14] + attn_out[3] * w5[15];

    // STAGE 4: LayerNorm + residual (ln_out).
    const float ln2_mean =
        (attn_proj[0] + attn_proj[1] + attn_proj[2] + attn_proj[3]) * 0.25f;

    float ln2_var = 0.0f;
    const float diff2_0 = attn_proj[0] - ln2_mean;
    ln2_var += diff2_0 * diff2_0;
    const float diff2_1 = attn_proj[1] - ln2_mean;
    ln2_var += diff2_1 * diff2_1;
    const float diff2_2 = attn_proj[2] - ln2_mean;
    ln2_var += diff2_2 * diff2_2;
    const float diff2_3 = attn_proj[3] - ln2_mean;
    ln2_var += diff2_3 * diff2_3;
    ln2_var *= 0.25f;

    float ln2_out[4];
    const float inv_std2 = inversesqrt(ln2_var + params.ln_eps);
    ln2_out[0] = (attn_proj[0] - ln2_mean) * inv_std2 + ln_out[0];
    ln2_out[1] = (attn_proj[1] - ln2_mean) * inv_std2 + ln_out[1];
    ln2_out[2] = (attn_proj[2] - ln2_mean) * inv_std2 + ln_out[2];
    ln2_out[3] = (attn_proj[3] - ln2_mean) * inv_std2 + ln_out[3];

    // STAGE 5: FFN (hidden 16, gelu). w6 indexed [i*4+j], w7 [c*16+i].
    float ffn_hidden[kHidden];
    for (std::size_t i = 0; i < kHidden; ++i) {
        float acc = 0.0f;
        for (std::size_t j = 0; j < kChannels; ++j) {
            acc += ln2_out[j] * w6[i * kChannels + j];
        }
        ffn_hidden[i] = gelu(acc);
    }

    float ffn_out[4];
    for (std::size_t c = 0; c < kChannels; ++c) {
        float acc = 0.0f;
        for (std::size_t i = 0; i < kHidden; ++i) {
            acc += ffn_hidden[i] * w7[c * kHidden + i];
        }
        ffn_out[c] = acc;
    }

    // STAGE 6: LayerNorm + residual (ln2_out) + output.
    const float ln3_mean =
        (ffn_out[0] + ffn_out[1] + ffn_out[2] + ffn_out[3]) * 0.25f;

    float ln3_var = 0.0f;
    const float diff3_0 = ffn_out[0] - ln3_mean;
    ln3_var += diff3_0 * diff3_0;
    const float diff3_1 = ffn_out[1] - ln3_mean;
    ln3_var += diff3_1 * diff3_1;
    const float diff3_2 = ffn_out[2] - ln3_mean;
    ln3_var += diff3_2 * diff3_2;
    const float diff3_3 = ffn_out[3] - ln3_mean;
    ln3_var += diff3_3 * diff3_3;
    ln3_var *= 0.25f;

    const float inv_std3 = inversesqrt(ln3_var + params.ln_eps);
    final_out[0] = (ffn_out[0] - ln3_mean) * inv_std3 + ln2_out[0];
    final_out[1] = (ffn_out[1] - ln3_mean) * inv_std3 + ln2_out[1];
    final_out[2] = (ffn_out[2] - ln3_mean) * inv_std3 + ln2_out[2];
    final_out[3] = (ffn_out[3] - ln3_mean) * inv_std3 + ln2_out[3];
}

// ------------------------------------------------------------------
// Staged path: mirrors block_fused_s1/s2/s3.comp for one position,
// including rolled ascending loops and in-place slot reuse.
// ------------------------------------------------------------------

// s1: projection + LayerNorm, binding 11 -> ln[4] in binding 12.
void fused_s1_position(const float* input_pixel, const float* w0,
                       const float* w1, float ln_eps, float* ln) {
    float projected[kChannels];
    float mean = 0.0f;
    for (std::size_t c = 0; c < kChannels; ++c) {
        float acc = 0.0f;
        for (std::size_t j = 0; j < kChannels; ++j) {
            acc += input_pixel[j] * w0[c * kChannels + j];
        }
        projected[c] = acc + w1[c];
        mean += projected[c];
    }
    mean *= 0.25f;

    float var = 0.0f;
    for (std::size_t c = 0; c < kChannels; ++c) {
        const float d = projected[c] - mean;
        var += d * d;
    }
    var *= 0.25f;

    const float inv_std = inversesqrt(var + ln_eps);
    for (std::size_t c = 0; c < kChannels; ++c) {
        ln[c] = (projected[c] - mean) * inv_std;
    }
}

// s2: QKV + softmax attention + output projection + LayerNorm2 with
// the ln residual, binding 12 -> ln2[4] in binding 11.
void fused_s2_position(const float* ln, const BlockFusedWeights& w,
                       const BlockFusedParams& params, float* ln2) {
    float v[kChannels];
    float q[kChannels];  // scores, then exp scores, overwrite q
    float k[kChannels];  // attn_proj overwrites k once scores are done

    // One rolled loop for all three projections, as in s2:
    // t = 0 -> v (w4), t = 1 -> q (w2), t = 2 -> k (w3).
    for (std::size_t t = 0; t < 3; ++t) {
        float* dst = t == 0 ? v : (t == 1 ? q : k);
        for (std::size_t c = 0; c < kChannels; ++c) {
            float acc = 0.0f;
            for (std::size_t j = 0; j < kChannels; ++j) {
                const std::size_t wi = c * kChannels + j;
                const float weight =
                    t == 0 ? w.w4[wi] : (t == 1 ? w.w2[wi] : w.w3[wi]);
                acc += ln[j] * weight;
            }
            dst[c] = acc;
        }
    }

    // scores[c] = q[c] * k[c] * attn_scale, in place over q.
    float max_score = -std::numeric_limits<float>::infinity();  // -1.0/0.0
    for (std::size_t c = 0; c < kChannels; ++c) {
        const float sc = q[c] * k[c] * params.attn_scale;
        q[c] = sc;
        max_score = std::max(max_score, sc);
    }

    float sum_exp = 0.0f;
    for (std::size_t c = 0; c < kChannels; ++c) {
        const float e = std::exp(q[c] - max_score);
        q[c] = e;
        sum_exp += e;
    }

    // attn_proj[c] = sum_j ((exp_score[j] / sum_exp) * v[j]) * w5[c*4+j],
    // folded into one loop as in s2; overwrites the dead k slot. The
    // LayerNorm2 mean is accumulated in ascending c order.
    float mean = 0.0f;
    for (std::size_t c = 0; c < kChannels; ++c) {
        float acc = 0.0f;
        for (std::size_t j = 0; j < kChannels; ++j) {
            acc += ((q[j] / sum_exp) * v[j]) * w.w5[c * kChannels + j];
        }
        k[c] = acc;
        mean += acc;
    }
    mean *= 0.25f;

    float var = 0.0f;
    for (std::size_t c = 0; c < kChannels; ++c) {
        const float d = k[c] - mean;
        var += d * d;
    }
    var *= 0.25f;

    const float inv_std = inversesqrt(var + params.ln_eps);
    for (std::size_t c = 0; c < kChannels; ++c) {
        ln2[c] = (k[c] - mean) * inv_std + ln[c];
    }
}

// s3: FFN (hidden 16, gelu) + LayerNorm3 with the ln2 residual,
// binding 11 -> final 4 channels in binding 12.
void fused_s3_position(const float* ln2, const float* w6, const float* w7,
                       float ln_eps, float* final_out) {
    float hidden[kHidden];
    for (std::size_t i = 0; i < kHidden; ++i) {
        float acc = 0.0f;
        for (std::size_t j = 0; j < kChannels; ++j) {
            acc += ln2[j] * w6[i * kChannels + j];
        }
        hidden[i] = gelu(acc);
    }

    float ffn_out[kChannels];
    float mean = 0.0f;
    for (std::size_t c = 0; c < kChannels; ++c) {
        float acc = 0.0f;
        for (std::size_t i = 0; i < kHidden; ++i) {
            acc += hidden[i] * w7[c * kHidden + i];
        }
        ffn_out[c] = acc;
        mean += acc;
    }
    mean *= 0.25f;

    float var = 0.0f;
    for (std::size_t c = 0; c < kChannels; ++c) {
        const float d = ffn_out[c] - mean;
        var += d * d;
    }
    var *= 0.25f;

    const float inv_std = inversesqrt(var + ln_eps);
    for (std::size_t c = 0; c < kChannels; ++c) {
        final_out[c] = (ffn_out[c] - mean) * inv_std + ln2[c];
    }
}

}  // namespace

void block_fused_monolithic(const float* input,
                            const BlockFusedWeights& weights,
                            std::size_t spatial,
                            const BlockFusedParams& params, float* out) {
    for (std::size_t s = 0; s < spatial; ++s) {
        fused_monolithic_position(input + s * kChannels, weights, params,
                                  out + s * kChannels);
    }
}

void block_fused_staged(const float* input, const BlockFusedWeights& weights,
                        std::size_t spatial, const BlockFusedParams& params,
                        float* intermediate11, float* intermediate12,
                        float* out) {
    // Binding 11 starts out holding the input, as in the real dispatch.
    std::memcpy(intermediate11, input, spatial * kChannels * sizeof(float));
    // Stage 1 for every position first (barrier), then s2, then s3,
    // alternating the intermediate buffers 11 -> 12 -> 11 -> 12.
    for (std::size_t s = 0; s < spatial; ++s) {
        fused_s1_position(intermediate11 + s * kChannels, weights.w0,
                          weights.w1, params.ln_eps,
                          intermediate12 + s * kChannels);
    }
    for (std::size_t s = 0; s < spatial; ++s) {
        fused_s2_position(intermediate12 + s * kChannels, weights, params,
                          intermediate11 + s * kChannels);
    }
    for (std::size_t s = 0; s < spatial; ++s) {
        fused_s3_position(intermediate11 + s * kChannels, weights.w6,
                          weights.w7, params.ln_eps,
                          intermediate12 + s * kChannels);
    }
    std::memcpy(out, intermediate12, spatial * kChannels * sizeof(float));
}

}  // namespace pne::gcn8::host
