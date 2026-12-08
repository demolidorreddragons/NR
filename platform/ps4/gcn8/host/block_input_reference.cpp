#include "block_input_reference.h"

#include <cmath>

namespace pne::gcn8::host {
namespace {

constexpr std::size_t kChannels = 32;

// gelu() from dlss_nr_common.glsl, operation-for-operation.
float gelu(float x) {
    const float x3 = x * x * x;
    const float inner = 0.7978845608028654f * (x + 0.044715f * x3);
    const float tanh_inner = std::tanh(inner);
    return 0.5f * x * (1.0f + tanh_inner);
}

// One spatial position of the original block_input.comp: projection,
// LayerNorm, pointwise conv and bias as separate loops, GeLU, then
// the output projection, all in ascending order.
void monolithic_position(const float* input4, const float* w0,
                         const float* w1, const float* w2, const float* w3,
                         const float* w4, const float* w5, const float* w6,
                         float ln_eps, float* out) {
    float projected[kChannels];
    for (std::size_t c = 0; c < kChannels; ++c) {
        float acc = 0.0f;
        for (std::size_t k = 0; k < 4; ++k) {
            acc += input4[k] * w0[c * 4 + k];
        }
        projected[c] = acc;
    }

    float mean = 0.0f;
    for (std::size_t c = 0; c < kChannels; ++c) {
        mean += projected[c];
    }
    mean /= 32.0f;

    float var = 0.0f;
    for (std::size_t c = 0; c < kChannels; ++c) {
        const float diff = projected[c] - mean;
        var += diff * diff;
    }
    var /= 32.0f;

    float ln_out[kChannels];
    const float inv_std = 1.0f / std::sqrt(var + ln_eps);
    for (std::size_t c = 0; c < kChannels; ++c) {
        ln_out[c] = (projected[c] - mean) * inv_std * w1[c] + w2[c];
    }

    float conv_out[kChannels];
    for (std::size_t c = 0; c < kChannels; ++c) {
        conv_out[c] = ln_out[c] * w3[c];
    }
    for (std::size_t c = 0; c < kChannels; ++c) {
        conv_out[c] += w4[c];
    }
    for (std::size_t c = 0; c < kChannels; ++c) {
        conv_out[c] = gelu(conv_out[c]);
    }

    for (std::size_t c = 0; c < kChannels; ++c) {
        float acc = 0.0f;
        for (std::size_t k = 0; k < kChannels; ++k) {
            acc += conv_out[k] * w5[c * kChannels + k];
        }
        out[c] = acc + w6[c];
    }
}

// block_input_s1.comp for one position: mean accumulated interleaved
// with the projection, LN+conv fused per channel, gelu written to
// the intermediate buffer.
void stage1_position(const float* input4, const float* w0, const float* w1,
                     const float* w2, const float* w3, const float* w4,
                     float ln_eps, float* intermediate) {
    const float in0 = input4[0];
    const float in1 = input4[1];
    const float in2 = input4[2];
    const float in3 = input4[3];

    float proj[kChannels];
    float mean = 0.0f;
    for (std::size_t c = 0; c < kChannels; ++c) {
        const std::size_t wbase = c * 4;
        float acc = 0.0f;
        acc += in0 * w0[wbase];
        acc += in1 * w0[wbase + 1];
        acc += in2 * w0[wbase + 2];
        acc += in3 * w0[wbase + 3];
        proj[c] = acc;
        mean += acc;
    }
    mean /= 32.0f;

    float var = 0.0f;
    for (std::size_t c = 0; c < kChannels; ++c) {
        const float diff = proj[c] - mean;
        var += diff * diff;
    }
    var /= 32.0f;

    const float inv_std = 1.0f / std::sqrt(var + ln_eps);
    for (std::size_t c = 0; c < kChannels; ++c) {
        const float ln = (proj[c] - mean) * inv_std * w1[c] + w2[c];
        const float conv = ln * w3[c] + w4[c];
        intermediate[c] = gelu(conv);
    }
}

// block_input_s2.comp for one position: reload the intermediate,
// then the output projection in ascending k.
void stage2_position(const float* intermediate, const float* w5,
                     const float* w6, float* out) {
    float conv[kChannels];
    for (std::size_t c = 0; c < kChannels; ++c) {
        conv[c] = intermediate[c];
    }
    for (std::size_t c = 0; c < kChannels; ++c) {
        const std::size_t wbase = c * kChannels;
        float acc = 0.0f;
        for (std::size_t k = 0; k < kChannels; ++k) {
            acc += conv[k] * w5[wbase + k];
        }
        out[c] = acc + w6[c];
    }
}

}  // namespace

void block_input_monolithic(const float* input_image, const float* w0,
                            const float* w1, const float* w2,
                            const float* w3, const float* w4,
                            const float* w5, const float* w6,
                            std::size_t spatial,
                            const BlockInputParams& params, float* out) {
    for (std::size_t s = 0; s < spatial; ++s) {
        monolithic_position(input_image + s * 4, w0, w1, w2, w3, w4, w5, w6,
                            params.ln_eps, out + s * kChannels);
    }
}

void block_input_staged(const float* input_image, const float* w0,
                        const float* w1, const float* w2, const float* w3,
                        const float* w4, const float* w5, const float* w6,
                        std::size_t spatial, const BlockInputParams& params,
                        float* intermediate, float* out) {
    // Stage 1 for every position first (barrier), then stage 2.
    for (std::size_t s = 0; s < spatial; ++s) {
        stage1_position(input_image + s * 4, w0, w1, w2, w3, w4,
                        params.ln_eps, intermediate + s * kChannels);
    }
    for (std::size_t s = 0; s < spatial; ++s) {
        stage2_position(intermediate + s * kChannels, w5, w6,
                        out + s * kChannels);
    }
}

}  // namespace pne::gcn8::host
