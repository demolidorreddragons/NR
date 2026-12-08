#include "block_final_reference.h"

#include <algorithm>
#include <cmath>

namespace pne::gcn8::host {
namespace {

constexpr std::size_t kChannels = 32;

// LayerNorm + output projection for one spatial position, mirroring
// block_final_s1.comp operation-for-operation (ascending order).
void ln_project(const float* feat_in, const float* w0, const float* w1,
                const float* w2, float ln_eps, float* proj) {
    float feat[kChannels];
    float mean = 0.0f;
    for (std::size_t c = 0; c < kChannels; ++c) {
        feat[c] = feat_in[c];
        mean += feat[c];
    }
    mean /= 32.0f;

    float var = 0.0f;
    for (std::size_t c = 0; c < kChannels; ++c) {
        const float diff = feat[c] - mean;
        var += diff * diff;
    }
    var /= 32.0f;

    const float inv_std = 1.0f / std::sqrt(var + ln_eps);
    for (std::size_t c = 0; c < kChannels; ++c) {
        feat[c] = (feat[c] - mean) * inv_std * w0[c] + w1[c];
    }

    for (std::size_t c = 0; c < kChannels; ++c) {
        const std::size_t wbase = c * kChannels;
        float acc = 0.0f;
        for (std::size_t k = 0; k < kChannels; ++k) {
            acc += feat[k] * w2[wbase + k];
        }
        proj[c] = acc;
    }
}

// Blend + clamp + quirk for one position, mirroring
// block_final_s2.comp. Writes out[0..31] and out[32] (quirk).
void blend_clamp(const float* proj, const float* image4, float blend_weight,
                 float* out) {
    const float inv_blend = 1.0f - blend_weight;
    for (std::size_t c = 0; c < kChannels; ++c) {
        float v = proj[c];
        if (c < 4) {
            v = v * blend_weight + image4[c] * inv_blend;
        }
        out[c] = std::clamp(v, 0.0f, 1.0f);
    }
    out[kChannels] = blend_weight;  // preserved original quirk write
}

}  // namespace

void block_final_monolithic(const float* upsampled, const float* image,
                            const float* w0, const float* w1,
                            const float* w2, std::size_t spatial,
                            const BlockFinalParams& params, float* out) {
    for (std::size_t s = 0; s < spatial; ++s) {
        float proj[kChannels];
        ln_project(upsampled + s * kChannels, w0, w1, w2, params.ln_eps,
                   proj);
        blend_clamp(proj, image + s * 4, params.blend_weight,
                    out + s * kChannels);
    }
}

void block_final_staged(const float* upsampled, const float* image,
                        const float* w0, const float* w1, const float* w2,
                        std::size_t spatial, const BlockFinalParams& params,
                        float* intermediate, float* out) {
    // Stage 1 for every position first (barrier), then stage 2.
    for (std::size_t s = 0; s < spatial; ++s) {
        ln_project(upsampled + s * kChannels, w0, w1, w2, params.ln_eps,
                   intermediate + s * kChannels);
    }
    for (std::size_t s = 0; s < spatial; ++s) {
        blend_clamp(intermediate + s * kChannels, image + s * 4,
                    params.blend_weight, out + s * kChannels);
    }
}

}  // namespace pne::gcn8::host
