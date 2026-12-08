// Host QA: block_fused monolithic math vs s1->s2->s3 staged
// decomposition must be bit-identical on deterministic synthetic
// data. This proves decomposition equivalence only, not
// GPU/hardware execution.
#include "block_fused_reference.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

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

void run_case(const char* name, std::size_t spatial, float input_scale,
              float weight_scale, float attn_scale, bool constant_features,
              bool zero_weights) {
    Rng rng(0xC0FFEEu + static_cast<uint32_t>(spatial));
    std::vector<float> input(spatial * 4);
    std::vector<float> w0(16), w1(4), w2(16), w3(16), w4(16), w5(16);
    std::vector<float> w6(64), w7(64);
    for (auto& v : input) v = constant_features ? 0.75f : rng.next(input_scale);
    for (auto& v : w0) v = rng.next(weight_scale);
    for (auto& v : w1) v = rng.next(0.25f);
    for (auto& v : w2) v = rng.next(weight_scale);
    for (auto& v : w3) v = rng.next(weight_scale);
    for (auto& v : w4) v = rng.next(weight_scale);
    for (auto& v : w5) v = rng.next(weight_scale);
    for (auto& v : w6) v = rng.next(weight_scale);
    for (auto& v : w7) v = rng.next(weight_scale);
    if (zero_weights) {
        for (auto* w : {&w0, &w1, &w2, &w3, &w4, &w5, &w6, &w7}) {
            for (auto& v : *w) v = 0.0f;
        }
    }

    const pne::gcn8::host::BlockFusedWeights weights{
        w0.data(), w1.data(), w2.data(), w3.data(),
        w4.data(), w5.data(), w6.data(), w7.data()};
    const pne::gcn8::host::BlockFusedParams params{1e-5f, attn_scale};
    std::vector<float> out_mono(spatial * 4, -123.0f);
    std::vector<float> out_staged(spatial * 4, -456.0f);
    std::vector<float> intermediate11(spatial * 4, 0.0f);
    std::vector<float> intermediate12(spatial * 4, 0.0f);

    pne::gcn8::host::block_fused_monolithic(input.data(), weights, spatial,
                                            params, out_mono.data());
    pne::gcn8::host::block_fused_staged(input.data(), weights, spatial, params,
                                        intermediate11.data(),
                                        intermediate12.data(),
                                        out_staged.data());

    const bool identical =
        std::memcmp(out_mono.data(), out_staged.data(),
                    out_mono.size() * sizeof(float)) == 0;
    if (!identical) {
        for (std::size_t i = 0; i < out_mono.size(); ++i) {
            if (std::memcmp(&out_mono[i], &out_staged[i], sizeof(float)) != 0) {
                std::printf("  %s first diff at %zu: mono=%g staged=%g\n", name,
                            i, out_mono[i], out_staged[i]);
                break;
            }
        }
    }
    check(identical, name);
    // Ping-pong end state: binding 12 holds the final output.
    check(std::memcmp(intermediate12.data(), out_staged.data(),
                      out_staged.size() * sizeof(float)) == 0,
          "binding 12 holds final output");
    bool finite = true;
    for (float v : out_staged) {
        if (!std::isfinite(v)) finite = false;
    }
    for (float v : intermediate11) {  // ln2 left in binding 11
        if (!std::isfinite(v)) finite = false;
    }
    check(finite, "finite output and ln2");
    if (zero_weights) {
        bool all_zero = true;
        for (float v : out_staged) {
            if (v != 0.0f) all_zero = false;
        }
        check(all_zero, "zero weights -> zero output");
    }
}

}  // namespace

int main() {
    run_case("single position", 1, 2.0f, 0.2f, 0.5f, false, false);
    run_case("65 positions", 65, 2.0f, 0.2f, 0.5f, false, false);
    run_case("attn_scale 0 (uniform softmax)", 17, 2.0f, 0.2f, 0.0f, false,
             false);
    run_case("attn_scale large (softmax saturation)", 17, 2.0f, 0.5f, 10.0f,
             false, false);
    run_case("attn_scale negative", 17, 2.0f, 0.2f, -0.5f, false, false);
    run_case("constant features", 9, 2.0f, 0.2f, 0.5f, true, false);
    run_case("zero weights", 9, 2.0f, 0.2f, 0.5f, false, true);
    run_case("large values", 33, 50.0f, 2.0f, 0.5f, false, false);
    run_case("tiny values", 33, 1e-4f, 1e-3f, 0.5f, false, false);

    if (failures == 0) std::printf("all tests passed\n");
    return failures == 0 ? 0 : 1;
}
