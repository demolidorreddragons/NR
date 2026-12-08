// Host QA: block_vit monolithic math vs s1->s2->s3 staged
// decomposition must be bit-identical on deterministic synthetic
// data. This proves decomposition equivalence only, not GPU/hardware
// execution.
#include "block_vit_reference.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

using pne::gcn8::host::kBlockVitChannels;
using pne::gcn8::host::kBlockVitChannelsPerLane;
using pne::gcn8::host::kBlockVitLanes;

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

// Deterministic LCG -> float in [-scale, scale).
struct Rng {
    uint32_t state;
    explicit Rng(uint32_t seed) : state(seed) {}
    float next(float scale) {
        state = state * 1664525u + 1013904223u;
        const float unit = static_cast<float>(state >> 8) / 16777216.0f;
        return (unit * 2.0f - 1.0f) * scale;
    }
};

void run_case(const char* name, std::size_t spatial, float feat_scale,
              float weight_scale, float attn_scale, float ln_eps,
              bool constant_features) {
    using namespace pne::gcn8::host;
    Rng rng(0xB17u + static_cast<uint32_t>(spatial));
    std::vector<float> input(spatial * kBlockVitChannels);
    std::vector<float> w0(kBlockVitW0Size), w1(kBlockVitW1Size);
    std::vector<float> w2(kBlockVitW2Size), w3(kBlockVitW3Size);
    std::vector<float> w4(kBlockVitW4Size), w5(kBlockVitW5Size);
    std::vector<float> w6(kBlockVitW6Size), w7(kBlockVitW7Size);
    for (auto& v : input) v = constant_features ? 0.75f : rng.next(feat_scale);
    for (auto& v : w0) v = 1.0f + rng.next(weight_scale);
    for (auto& v : w1) v = rng.next(weight_scale);
    for (auto& v : w2) v = rng.next(weight_scale);
    for (auto& v : w3) v = rng.next(weight_scale);
    for (auto& v : w4) v = 1.0f + rng.next(weight_scale);
    for (auto& v : w5) v = rng.next(weight_scale);
    for (auto& v : w6) v = rng.next(weight_scale);
    for (auto& v : w7) v = rng.next(weight_scale);

    const BlockVitWeights weights{w0.data(), w1.data(), w2.data(), w3.data(),
                                  w4.data(), w5.data(), w6.data(), w7.data()};
    const BlockVitParams params{ln_eps, attn_scale};
    const std::size_t plane = spatial * kBlockVitChannels;
    std::vector<float> out_mono(plane, -123.0f);
    std::vector<float> out_staged(plane, -456.0f);
    std::vector<float> buffer12(3 * plane, -789.0f);
    std::vector<float> buffer11(plane, -1011.0f);

    block_vit_monolithic(input.data(), weights, spatial, params,
                         out_mono.data());
    block_vit_staged(input.data(), weights, spatial, params, buffer12.data(),
                     buffer11.data(), out_staged.data());

    const bool identical =
        std::memcmp(out_mono.data(), out_staged.data(),
                    plane * sizeof(float)) == 0;
    if (!identical) {
        for (std::size_t i = 0; i < plane; ++i) {
            if (std::memcmp(&out_mono[i], &out_staged[i], sizeof(float)) != 0) {
                std::printf("  %s first diff at %zu: mono=%g staged=%g\n",
                            name, i, out_mono[i], out_staged[i]);
                break;
            }
        }
    }
    check(identical, name);

    // Final result must also sit in buffer12 plane 0 (real dispatch
    // layout), and every output must be finite for these inputs.
    check(std::memcmp(buffer12.data(), out_staged.data(),
                      plane * sizeof(float)) == 0,
          "final output in buffer12 plane 0");
    bool finite = true;
    for (float v : out_staged) finite = finite && std::isfinite(v);
    for (float v : buffer11) finite = finite && std::isfinite(v);
    check(finite, "finite outputs");

    // Plane 1 holds exp(score - max): every value in (0, 1] and the
    // per-lane maximum exactly 1 (the max score itself).
    bool exp_ok = true;
    for (std::size_t s = 0; s < spatial; ++s) {
        for (std::size_t lane = 0; lane < kBlockVitLanes; ++lane) {
            const std::size_t base =
                plane + s * kBlockVitChannels + lane * kBlockVitChannelsPerLane;
            float lane_max = 0.0f;
            for (std::size_t c = 0; c < kBlockVitChannelsPerLane; ++c) {
                const float e = buffer12[base + c];
                if (!(e > 0.0f && e <= 1.0f)) exp_ok = false;
                if (e > lane_max) lane_max = e;
            }
            if (lane_max != 1.0f) exp_ok = false;
        }
    }
    check(exp_ok, "exp plane in (0,1] with per-lane max 1");
}

}  // namespace

int main() {
    run_case("single position", 1, 2.0f, 0.2f, 0.25f, 1e-5f, false);
    run_case("5 positions", 5, 2.0f, 0.2f, 0.25f, 1e-5f, false);
    run_case("attn_scale 0", 3, 2.0f, 0.2f, 0.0f, 1e-5f, false);
    run_case("attn_scale negative", 3, 2.0f, 0.2f, -0.25f, 1e-5f, false);
    run_case("attn_scale large (softmax saturation)", 3, 2.0f, 0.5f, 4.0f,
             1e-5f, false);
    run_case("constant features (var=0)", 2, 2.0f, 0.2f, 0.25f, 1e-5f, true);
    run_case("zero input and weights", 2, 0.0f, 0.0f, 0.25f, 1e-5f, false);
    run_case("large values", 3, 50.0f, 1.0f, 0.25f, 1e-5f, false);
    run_case("tiny values", 3, 1e-4f, 1e-3f, 0.25f, 1e-5f, false);
    run_case("large ln_eps", 3, 2.0f, 0.2f, 0.25f, 1.0f, false);

    if (failures == 0) std::printf("all tests passed\n");
    return failures == 0 ? 0 : 1;
}
