// Host QA: block_final monolithic math vs s1->s2 staged decomposition
// must be bit-identical on deterministic synthetic data. This proves
// decomposition equivalence only, not GPU/hardware execution.
#include "block_final_reference.h"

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

void run_case(const char* name, std::size_t spatial, float feat_scale,
              float weight_scale, float blend, bool constant_features) {
    Rng rng(0xC0FFEEu + static_cast<uint32_t>(spatial));
    std::vector<float> up(spatial * 32), image(spatial * 4);
    std::vector<float> w0(32), w1(32), w2(32 * 32);
    for (auto& v : up) v = constant_features ? 0.75f : rng.next(feat_scale);
    for (auto& v : image) v = rng.next(1.5f);
    for (auto& v : w0) v = 1.0f + rng.next(0.25f);
    for (auto& v : w1) v = rng.next(0.25f);
    for (auto& v : w2) v = rng.next(weight_scale);

    const pne::gcn8::host::BlockFinalParams params{1e-5f, blend};
    std::vector<float> out_mono(spatial * 32 + 1, -123.0f);
    std::vector<float> out_staged(spatial * 32 + 1, -456.0f);
    std::vector<float> intermediate(spatial * 32, 0.0f);

    pne::gcn8::host::block_final_monolithic(up.data(), image.data(), w0.data(),
                                            w1.data(), w2.data(), spatial,
                                            params, out_mono.data());
    pne::gcn8::host::block_final_staged(up.data(), image.data(), w0.data(),
                                        w1.data(), w2.data(), spatial, params,
                                        intermediate.data(), out_staged.data());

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
    // Quirk write past the last position must be the blend weight.
    check(out_staged.back() == blend, "quirk write at base+32");
    // Clamp range on real channels (quirk slot excluded).
    bool in_range = true;
    for (std::size_t i = 0; i + 1 < out_staged.size(); ++i) {
        // Interior quirk slots are overwritten by the next position in
        // this sequential model; every slot except the last is a
        // clamped channel value.
        if (out_staged[i] < 0.0f || out_staged[i] > 1.0f) in_range = false;
    }
    check(in_range, "clamp range");
}

}  // namespace

int main() {
    run_case("single position", 1, 2.0f, 0.2f, 0.37f, false);
    run_case("65 positions", 65, 2.0f, 0.2f, 0.37f, false);
    run_case("blend 0", 17, 2.0f, 0.2f, 0.0f, false);
    run_case("blend 1", 17, 2.0f, 0.2f, 1.0f, false);
    run_case("constant features (var=0)", 9, 2.0f, 0.2f, 0.5f, true);
    run_case("large values (clamp)", 33, 50.0f, 2.0f, 0.8f, false);
    run_case("tiny values", 33, 1e-4f, 1e-3f, 0.25f, false);

    if (failures == 0) std::printf("all tests passed\n");
    return failures == 0 ? 0 : 1;
}
