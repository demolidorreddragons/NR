#include "block_vit_reference.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace pne::gcn8::host {
namespace {

constexpr std::size_t kPerLane = kBlockVitChannelsPerLane;  // 16
constexpr std::size_t kHidden = 64;                         // FFN hidden

float inversesqrt(float x) { return 1.0f / std::sqrt(x); }

// Verbatim from dlss_nr_common.glsl (constants are float in GLSL).
float gelu(float x) {
    const float x3 = x * x * x;
    const float inner = 0.7978845608028654f * (x + 0.044715f * x3);
    const float tanh_inner = std::tanh(inner);
    return 0.5f * x * (1.0f + tanh_inner);
}

// One lane of the monolithic block_vit.comp: in/out point at this
// lane's 16 channels within one spatial position.
void monolithic_lane(const float* in, const BlockVitWeights& w,
                     std::size_t lane, const BlockVitParams& params,
                     float* out) {
    const std::size_t wb = lane * kPerLane;

    float layer_in[kPerLane];
    float mean = 0.0f;
    for (std::size_t c = 0; c < kPerLane; ++c) {
        layer_in[c] = in[c];
        mean += layer_in[c];
    }
    mean /= 16.0f;

    float var = 0.0f;
    for (std::size_t c = 0; c < kPerLane; ++c) {
        const float diff = layer_in[c] - mean;
        var += diff * diff;
    }
    var /= 16.0f;

    float ln_out[kPerLane];
    const float inv_std = inversesqrt(var + params.ln_eps);
    for (std::size_t c = 0; c < kPerLane; ++c) {
        ln_out[c] = (layer_in[c] - mean) * inv_std * w.w0[wb + c] +
                    w.w1[wb + c];
    }

    float q[kPerLane];
    float k[kPerLane];
    float v[kPerLane];
    for (std::size_t c = 0; c < kPerLane; ++c) {
        float q_acc = 0.0f;
        float k_acc = 0.0f;
        float v_acc = 0.0f;
        for (std::size_t j = 0; j < kPerLane; ++j) {
            const std::size_t wi = (wb + c) * kPerLane + j;
            q_acc += ln_out[j] * w.w2[wi];
            k_acc += ln_out[j] * w.w2[wi + 16 * 1024];
            v_acc += ln_out[j] * w.w2[wi + 32 * 1024];
        }
        q[c] = q_acc;
        k[c] = k_acc;
        v[c] = v_acc;
    }

    float attn_scores[kPerLane];
    float max_score = -std::numeric_limits<float>::infinity();
    for (std::size_t c = 0; c < kPerLane; ++c) {
        attn_scores[c] = q[c] * k[c] * params.attn_scale;
        max_score = std::max(max_score, attn_scores[c]);
    }

    float sum_exp = 0.0f;
    for (std::size_t c = 0; c < kPerLane; ++c) {
        attn_scores[c] = std::exp(attn_scores[c] - max_score);
        sum_exp += attn_scores[c];
    }
    for (std::size_t c = 0; c < kPerLane; ++c) {
        attn_scores[c] /= sum_exp;
    }

    float attn_out[kPerLane];
    for (std::size_t c = 0; c < kPerLane; ++c) {
        attn_out[c] = attn_scores[c] * v[c];
    }

    float attn_proj[kPerLane];
    for (std::size_t c = 0; c < kPerLane; ++c) {
        float acc = 0.0f;
        for (std::size_t j = 0; j < kPerLane; ++j) {
            acc += attn_out[j] * w.w3[(wb + c) * kPerLane + j];
        }
        attn_proj[c] = acc;
    }

    float ln2_mean = 0.0f;
    for (std::size_t c = 0; c < kPerLane; ++c) ln2_mean += attn_proj[c];
    ln2_mean /= 16.0f;

    float ln2_var = 0.0f;
    for (std::size_t c = 0; c < kPerLane; ++c) {
        const float diff = attn_proj[c] - ln2_mean;
        ln2_var += diff * diff;
    }
    ln2_var /= 16.0f;

    float ln2_out[kPerLane];
    const float inv_std2 = inversesqrt(ln2_var + params.ln_eps);
    for (std::size_t c = 0; c < kPerLane; ++c) {
        ln2_out[c] = (attn_proj[c] - ln2_mean) * inv_std2 * w.w4[wb + c] +
                     w.w5[wb + c];
    }
    for (std::size_t c = 0; c < kPerLane; ++c) ln2_out[c] += ln_out[c];

    float ffn_hidden[kHidden];
    for (std::size_t i = 0; i < kHidden; ++i) {
        float acc = 0.0f;
        for (std::size_t j = 0; j < kPerLane; ++j) {
            acc += ln2_out[j] * w.w6[(lane * kHidden + i) * kPerLane + j];
        }
        ffn_hidden[i] = gelu(acc);
    }

    float ffn_out[kPerLane];
    for (std::size_t c = 0; c < kPerLane; ++c) {
        float acc = 0.0f;
        for (std::size_t i = 0; i < kHidden; ++i) {
            acc += ffn_hidden[i] * w.w7[(wb + c) * kHidden + i];
        }
        ffn_out[c] = acc;
    }

    float ln3_mean = 0.0f;
    for (std::size_t c = 0; c < kPerLane; ++c) ln3_mean += ffn_out[c];
    ln3_mean /= 16.0f;

    float ln3_var = 0.0f;
    for (std::size_t c = 0; c < kPerLane; ++c) {
        const float diff = ffn_out[c] - ln3_mean;
        ln3_var += diff * diff;
    }
    ln3_var /= 16.0f;

    const float inv_std3 = inversesqrt(ln3_var + params.ln_eps);
    for (std::size_t c = 0; c < kPerLane; ++c) {
        out[c] = (ffn_out[c] - ln3_mean) * inv_std3;
    }
    for (std::size_t c = 0; c < kPerLane; ++c) out[c] += ln2_out[c];
}

// block_vit_s1.comp for one lane: writes ln_out / exp / v into the
// three buffer12 planes at this lane's offset within each plane.
void stage1_lane(const float* in, const BlockVitWeights& w, std::size_t lane,
                 const BlockVitParams& params, float* plane0, float* plane1,
                 float* plane2) {
    const std::size_t wb = lane * kPerLane;

    float s[kPerLane];       // layer_in -> ln_out
    float mean = 0.0f;
    for (std::size_t c = 0; c < kPerLane; ++c) {
        s[c] = in[c];
        mean += s[c];
    }
    mean /= 16.0f;

    float var = 0.0f;
    for (std::size_t c = 0; c < kPerLane; ++c) {
        const float d = s[c] - mean;
        var += d * d;
    }
    var /= 16.0f;

    const float inv_std = inversesqrt(var + params.ln_eps);
    for (std::size_t c = 0; c < kPerLane; ++c) {
        s[c] = (s[c] - mean) * inv_std * w.w0[wb + c] + w.w1[wb + c];
    }

    float q[kPerLane];  // q -> attn_scores -> exp(scores - max)
    float k[kPerLane];
    float v[kPerLane];
    for (std::size_t c = 0; c < kPerLane; ++c) {
        float q_acc = 0.0f;
        float k_acc = 0.0f;
        float v_acc = 0.0f;
        for (std::size_t j = 0; j < kPerLane; ++j) {
            const std::size_t wi = (wb + c) * kPerLane + j;
            const float lnj = s[j];
            q_acc += lnj * w.w2[wi];
            k_acc += lnj * w.w2[wi + 16 * 1024];
            v_acc += lnj * w.w2[wi + 32 * 1024];
        }
        q[c] = q_acc;
        k[c] = k_acc;
        v[c] = v_acc;
    }

    float max_score = -std::numeric_limits<float>::infinity();
    for (std::size_t c = 0; c < kPerLane; ++c) {
        const float sc = q[c] * k[c] * params.attn_scale;
        q[c] = sc;
        max_score = std::max(max_score, sc);
    }

    for (std::size_t c = 0; c < kPerLane; ++c) {
        q[c] = std::exp(q[c] - max_score);
    }

    for (std::size_t c = 0; c < kPerLane; ++c) {
        plane0[c] = s[c];
        plane1[c] = q[c];
        plane2[c] = v[c];
    }
}

// block_vit_s2.comp for one lane: reads the three planes, re-sums
// plane 1 for sum_exp, recomputes attn_out in the projection inner
// loop, writes ln2_out (with ln_out residual) to buffer11.
void stage2_lane(const float* plane0, const float* plane1,
                 const float* plane2, const BlockVitWeights& w,
                 std::size_t lane, const BlockVitParams& params, float* out) {
    const std::size_t wb = lane * kPerLane;

    float ln_out[kPerLane];
    float exp_scores[kPerLane];
    float v[kPerLane];
    float sum_exp = 0.0f;
    for (std::size_t c = 0; c < kPerLane; ++c) {
        ln_out[c] = plane0[c];
        const float e = plane1[c];
        exp_scores[c] = e;
        sum_exp += e;
        v[c] = plane2[c];
    }

    float attn_proj[kPerLane];
    float mean = 0.0f;
    for (std::size_t c = 0; c < kPerLane; ++c) {
        float acc = 0.0f;
        for (std::size_t j = 0; j < kPerLane; ++j) {
            acc += ((exp_scores[j] / sum_exp) * v[j]) *
                   w.w3[(wb + c) * kPerLane + j];
        }
        attn_proj[c] = acc;
        mean += acc;
    }
    mean /= 16.0f;

    float var = 0.0f;
    for (std::size_t c = 0; c < kPerLane; ++c) {
        const float d = attn_proj[c] - mean;
        var += d * d;
    }
    var /= 16.0f;

    const float inv_std = inversesqrt(var + params.ln_eps);
    for (std::size_t c = 0; c < kPerLane; ++c) {
        out[c] = (attn_proj[c] - mean) * inv_std * w.w4[wb + c] +
                 w.w5[wb + c] + ln_out[c];
    }
}

// block_vit_s3.comp for one lane: FFN + LN3 + ln2_out residual.
void stage3_lane(const float* in, const BlockVitWeights& w, std::size_t lane,
                 const BlockVitParams& params, float* out) {
    const std::size_t wb = lane * kPerLane;

    float ln2_out[kPerLane];
    for (std::size_t c = 0; c < kPerLane; ++c) ln2_out[c] = in[c];

    float hidden[kHidden];
    for (std::size_t i = 0; i < kHidden; ++i) {
        float acc = 0.0f;
        for (std::size_t j = 0; j < kPerLane; ++j) {
            acc += ln2_out[j] * w.w6[(lane * kHidden + i) * kPerLane + j];
        }
        hidden[i] = gelu(acc);
    }

    float ffn_out[kPerLane];
    float ln3_mean = 0.0f;
    for (std::size_t c = 0; c < kPerLane; ++c) {
        float acc = 0.0f;
        for (std::size_t i = 0; i < kHidden; ++i) {
            acc += hidden[i] * w.w7[(wb + c) * kHidden + i];
        }
        ffn_out[c] = acc;
        ln3_mean += acc;
    }
    ln3_mean /= 16.0f;

    float ln3_var = 0.0f;
    for (std::size_t c = 0; c < kPerLane; ++c) {
        const float d = ffn_out[c] - ln3_mean;
        ln3_var += d * d;
    }
    ln3_var /= 16.0f;

    const float inv_std3 = inversesqrt(ln3_var + params.ln_eps);
    for (std::size_t c = 0; c < kPerLane; ++c) {
        out[c] = (ffn_out[c] - ln3_mean) * inv_std3 + ln2_out[c];
    }
}

}  // namespace

void block_vit_monolithic(const float* input, const BlockVitWeights& weights,
                          std::size_t spatial, const BlockVitParams& params,
                          float* out) {
    for (std::size_t s = 0; s < spatial; ++s) {
        for (std::size_t lane = 0; lane < kBlockVitLanes; ++lane) {
            const std::size_t base = s * kBlockVitChannels + lane * kPerLane;
            monolithic_lane(input + base, weights, lane, params, out + base);
        }
    }
}

void block_vit_staged(const float* input, const BlockVitWeights& weights,
                      std::size_t spatial, const BlockVitParams& params,
                      float* buffer12, float* buffer11, float* out) {
    const std::size_t plane = spatial * kBlockVitChannels;
    // Stage 1 for every position/lane first (barrier), then s2, then s3.
    for (std::size_t s = 0; s < spatial; ++s) {
        for (std::size_t lane = 0; lane < kBlockVitLanes; ++lane) {
            const std::size_t base = s * kBlockVitChannels + lane * kPerLane;
            stage1_lane(input + base, weights, lane, params, buffer12 + base,
                        buffer12 + plane + base, buffer12 + plane * 2 + base);
        }
    }
    for (std::size_t s = 0; s < spatial; ++s) {
        for (std::size_t lane = 0; lane < kBlockVitLanes; ++lane) {
            const std::size_t base = s * kBlockVitChannels + lane * kPerLane;
            stage2_lane(buffer12 + base, buffer12 + plane + base,
                        buffer12 + plane * 2 + base, weights, lane, params,
                        buffer11 + base);
        }
    }
    for (std::size_t s = 0; s < spatial; ++s) {
        for (std::size_t lane = 0; lane < kBlockVitLanes; ++lane) {
            const std::size_t base = s * kBlockVitChannels + lane * kPerLane;
            // Final result lands in buffer12 plane 0, as in the dispatch.
            stage3_lane(buffer11 + base, weights, lane, params,
                        buffer12 + base);
        }
    }
    std::memcpy(out, buffer12, plane * sizeof(float));
}

}  // namespace pne::gcn8::host
