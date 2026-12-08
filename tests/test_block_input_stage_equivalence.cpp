// Host QA: block_input monolithic math vs s1->s2 staged decomposition
// must be bit-identical on deterministic synthetic data. This proves
// decomposition equivalence only, not GPU/hardware execution.
#include "block_input_reference.h"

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

enum class Mode { kRandom, kConstantInput, kZeroInput, kZeroW0 };

void run_case(const char* name, std::size_t spatial, float input_scale,
              float weight_scale, float ln_eps, Mode mode) {
    Rng rng(0xB10C0u + static_cast<uint32_t>(spatial));
    std::vector<float> input(spatial * 4);
    std::vector<float> w0(32 * 4), w1(32), w2(32), w3(32), w4(32);
    std::vector<float> w5(32 * 32), w6(32);
    for (auto& v : input) {
        v = mode == Mode::kConstantInput ? 0.75f
            : mode == Mode::kZeroInput   ? 0.0f
                                         : rng.next(input_scale);
    }
    for (auto& v : w0) v = mode == Mode::kZeroW0 ? 0.0f : rng.next(weight_scale);
    for (auto& v : w1) v = 1.0f + rng.next(0.25f);
    for (auto& v : w2) v = rng.next(0.25f);
    for (auto& v : w3) v = rng.next(weight_scale);
    for (auto& v : w4) v = rng.next(0.25f);
    for (auto& v : w5) v = rng.next(weight_scale);
    for (auto& v : w6) v = rng.next(0.25f);

    const pne::gcn8::host::BlockInputParams params{ln_eps};
    std::vector<float> out_mono(spatial * 32, -123.0f);
    std::vector<float> out_staged(spatial * 32, -456.0f);
    std::vector<float> intermediate(spatial * 32, 0.0f);

    pne::gcn8::host::block_input_monolithic(
        input.data(), w0.data(), w1.data(), w2.data(), w3.data(), w4.data(),
        w5.data(), w6.data(), spatial, params, out_mono.data());
    pne::gcn8::host::block_input_staged(
        input.data(), w0.data(), w1.data(), w2.data(), w3.data(), w4.data(),
        w5.data(), w6.data(), spatial, params, intermediate.data(),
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
    // Finite inputs must stay finite through LN, gelu and projection.
    bool finite = true;
    for (float v : intermediate) finite = finite && std::isfinite(v);
    for (float v : out_staged) finite = finite && std::isfinite(v);
    check(finite, "finite intermediate/output");
}

}  // namespace

int main() {
    run_case("single position", 1, 2.0f, 0.2f, 1e-5f, Mode::kRandom);
    run_case("65 positions", 65, 2.0f, 0.2f, 1e-5f, Mode::kRandom);
    run_case("constant input", 9, 2.0f, 0.2f, 1e-5f, Mode::kConstantInput);
    run_case("zero input", 17, 2.0f, 0.2f, 1e-5f, Mode::kZeroInput);
    run_case("zero w0 (var=0)", 17, 2.0f, 0.2f, 1e-5f, Mode::kZeroW0);
    run_case("large values (gelu saturation)", 33, 50.0f, 2.0f, 1e-5f,
             Mode::kRandom);
    run_case("tiny values", 33, 1e-4f, 1e-3f, 1e-5f, Mode::kRandom);
    run_case("large ln_eps", 17, 2.0f, 0.2f, 1.0f, Mode::kRandom);

    if (failures == 0) std::printf("all tests passed\n");
    return failures == 0 ? 0 : 1;
}
