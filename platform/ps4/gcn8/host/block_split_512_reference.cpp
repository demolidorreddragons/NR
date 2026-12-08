#include "block_split_512_reference.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace pne::gcn8::host {
namespace {

constexpr std::size_t kSlice = 64;   // channels per subgroup/thread
constexpr std::size_t kHidden = 256; // FFN hidden units per slice

// Same gelu formula as dlss_nr_common.glsl (inlined in s3).
float gelu(float x) {
    const float x3 = x * x * x;
    const float inner = 0.7978845608028654f * (x + 0.044715f * x3);
    return 0.5f * x * (1.0f + std::tanh(inner));
}

// LayerNorm over the thread's own 64 channels (mean/var divided by 64),
// mirroring all three GLSL LayerNorms operation-for-operation. gain and
// bias may be nullptr (LayerNorm3 has neither).
void layer_norm_64(const float* in, const float* gain, const float* bias,
                   float ln_eps, float* out) {
    float mean = 0.0f;
    for (std::size_t c = 0; c < kSlice; ++c) mean += in[c];
    mean /= 64.0f;

    float var = 0.0f;
    for (std::size_t c = 0; c < kSlice; ++c) {
        const float d = in[c] - mean;
        var += d * d;
    }
    var /= 64.0f;

    const float inv_std = 1.0f / std::sqrt(var + ln_eps);
    for (std::size_t c = 0; c < kSlice; ++c) {
        float v = (in[c] - mean) * inv_std;
        if (gain != nullptr) v = v * gain[c] + bias[c];
        out[c] = v;
    }
}

// Stage 1 for one position: LN (w0/w1) -> ln_out, QKV (w2) + softmax
// attention + output projection (w3) -> attn_proj. sg64 = subgroup_id*64.
void stage1(const float* in, const float* w0, const float* w1,
            const float* w2, const float* w3, std::size_t sg64,
            const BlockSplit512Params& params, float* ln_out,
            float* attn_proj) {
    layer_norm_64(in, w0 + sg64, w1 + sg64, params.ln_eps, ln_out);

    float scores[kSlice];
    float v[kSlice];
    float max_score = -std::numeric_limits<float>::infinity();  // -1.0/0.0
    for (std::size_t c = 0; c < kSlice; ++c) {
        float q = 0.0f;
        float k = 0.0f;
        float vacc = 0.0f;
        for (std::size_t j = 0; j < kSlice; ++j) {
            const std::size_t wi = (sg64 + c) * 64 + j;
            q += ln_out[j] * w2[wi];
            k += ln_out[j] * w2[wi + 64 * 512];
            vacc += ln_out[j] * w2[wi + 128 * 512];
        }
        const float score = q * k * params.attn_scale;
        scores[c] = score;
        v[c] = vacc;
        max_score = std::max(max_score, score);
    }

    float sum_exp = 0.0f;
    for (std::size_t c = 0; c < kSlice; ++c) {
        const float e = std::exp(scores[c] - max_score);
        scores[c] = e;
        sum_exp += e;
    }
    // attn_out[c] = scores[c] / sum_exp * v[c], staged in scores[].
    for (std::size_t c = 0; c < kSlice; ++c) {
        scores[c] = scores[c] / sum_exp * v[c];
    }

    for (std::size_t c = 0; c < kSlice; ++c) {
        float acc = 0.0f;
        for (std::size_t j = 0; j < kSlice; ++j) {
            acc += scores[j] * w3[(sg64 + c) * 64 + j];
        }
        attn_proj[c] = acc;
    }
}

// Stage 2 for one position: LN2 (w4/w5) over attn_proj, plus the ln_out
// residual, producing ln2.
void stage2(const float* ln_out, const float* attn_proj, const float* w4,
            const float* w5, std::size_t sg64,
            const BlockSplit512Params& params, float* ln2) {
    layer_norm_64(attn_proj, w4 + sg64, w5 + sg64, params.ln_eps, ln2);
    for (std::size_t c = 0; c < kSlice; ++c) ln2[c] += ln_out[c];
}

// Stage 3 for one position: FFN (w6 expand + gelu, w7 project, hidden
// 256 in ascending chunks of 64 carrying the accumulator, as in s3)
// + LayerNorm3 without weight/bias plus the ln2 residual.
void stage3(const float* ln2, const float* w6, const float* w7,
            std::size_t sg64, const BlockSplit512Params& params, float* out) {
    const std::size_t subgroup_id = sg64 / 64;
    float ffn_out[kSlice] = {};
    for (std::size_t hbase = 0; hbase < kHidden; hbase += 64) {
        float hidden[64];
        for (std::size_t i = 0; i < 64; ++i) {
            float acc = 0.0f;
            for (std::size_t j = 0; j < kSlice; ++j) {
                acc += ln2[j] * w6[(subgroup_id * 256 + hbase + i) * 64 + j];
            }
            hidden[i] = gelu(acc);
        }
        for (std::size_t c = 0; c < kSlice; ++c) {
            float acc = ffn_out[c];
            for (std::size_t i = 0; i < 64; ++i) {
                acc += hidden[i] * w7[(sg64 + c) * 256 + hbase + i];
            }
            ffn_out[c] = acc;
        }
    }

    layer_norm_64(ffn_out, nullptr, nullptr, params.ln_eps, out);
    for (std::size_t c = 0; c < kSlice; ++c) out[c] += ln2[c];
}

}  // namespace

void block_split_512_monolithic(const float* input, const float* w0,
                                const float* w1, const float* w2,
                                const float* w3, const float* w4,
                                const float* w5, const float* w6,
                                const float* w7, std::size_t spatial,
                                const BlockSplit512Params& params,
                                float* out) {
    const std::size_t sg64 = static_cast<std::size_t>(params.subgroup_id) * 64;
    for (std::size_t s = 0; s < spatial; ++s) {
        const std::size_t base = s * params.channels + sg64;
        float ln_out[kSlice];
        float attn_proj[kSlice];
        float ln2[kSlice];
        stage1(input + base, w0, w1, w2, w3, sg64, params, ln_out, attn_proj);
        stage2(ln_out, attn_proj, w4, w5, sg64, params, ln2);
        stage3(ln2, w6, w7, sg64, params, out + base);
    }
}

void block_split_512_staged(const float* w0, const float* w1, const float* w2,
                            const float* w3, const float* w4, const float* w5,
                            const float* w6, const float* w7,
                            std::size_t spatial,
                            const BlockSplit512Params& params, float* x,
                            float* y) {
    const std::size_t sg64 = static_cast<std::size_t>(params.subgroup_id) * 64;
    const std::size_t plane = params.spatial_size * params.channels;
    // Stage 1 for every position first (barrier), then s2, then s3.
    for (std::size_t s = 0; s < spatial; ++s) {
        const std::size_t base = s * params.channels + sg64;
        stage1(x + base, w0, w1, w2, w3, sg64, params, y + base,
               y + plane + base);
    }
    for (std::size_t s = 0; s < spatial; ++s) {
        const std::size_t base = s * params.channels + sg64;
        stage2(y + base, y + plane + base, w4, w5, sg64, params, x + base);
    }
    for (std::size_t s = 0; s < spatial; ++s) {
        const std::size_t base = s * params.channels + sg64;
        stage3(x + base, w6, w7, sg64, params, y + base);
    }
}

}  // namespace pne::gcn8::host
