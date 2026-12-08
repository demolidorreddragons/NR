// Host QA: block_split_512 monolithic math vs s1->s2->s3 staged
// decomposition must be bit-identical on deterministic synthetic data.
// This proves decomposition equivalence only, not GPU/hardware execution.
#include "block_split_512_reference.h"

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

struct Case {
    const char* name;
    std::size_t spatial;
    std::size_t spatial_size;  // >= spatial (plane stride padding)
    std::size_t channels;
    uint32_t subgroup_id;
    float feat_scale;
    float weight_scale;
    float attn_scale;
    bool constant_features;
    bool zero_weights;
};

void run_case(const Case& tc) {
    Rng rng(0x512512u + static_cast<uint32_t>(tc.spatial * 8 + tc.subgroup_id));
    const std::size_t plane = tc.spatial_size * tc.channels;
    std::vector<float> input(plane);
    std::vector<float> w0(512), w1(512), w4(512), w5(512);
    std::vector<float> w2(3 * 64 * 512), w3(64 * 512);
    std::vector<float> w6(131072), w7(131072);
    for (auto& v : input) v = tc.constant_features ? 0.75f : rng.next(tc.feat_scale);
    for (auto& v : w0) v = 1.0f + rng.next(0.25f);
    for (auto& v : w1) v = rng.next(0.25f);
    for (auto& v : w4) v = 1.0f + rng.next(0.25f);
    for (auto& v : w5) v = rng.next(0.25f);
    for (auto& v : w2) v = rng.next(tc.weight_scale);
    for (auto& v : w3) v = rng.next(tc.weight_scale);
    for (auto& v : w6) v = rng.next(tc.weight_scale);
    for (auto& v : w7) v = rng.next(tc.weight_scale);
    if (tc.zero_weights) {
        for (auto* w : {&w2, &w3, &w6, &w7})
            for (auto& v : *w) v = 0.0f;
    }

    const pne::gcn8::host::BlockSplit512Params params{
        1e-5f, tc.attn_scale, tc.channels, tc.spatial_size, tc.subgroup_id};
    // Distinct sentinels: channels outside the subgroup slice and
    // positions past `spatial` must stay untouched in both paths.
    std::vector<float> out_mono(plane, -123.0f);
    std::vector<float> x = input;  // binding 11, overwritten with ln2 by s2
    std::vector<float> y(2 * plane, -456.0f);  // binding 12, 2 planes
    // Plane 0 starts as the same sentinel buffer as the monolithic out,
    // so the full-plane memcmp also proves untouched slots match.
    for (std::size_t i = 0; i < plane; ++i) y[i] = -123.0f;

    pne::gcn8::host::block_split_512_monolithic(
        input.data(), w0.data(), w1.data(), w2.data(), w3.data(), w4.data(),
        w5.data(), w6.data(), w7.data(), tc.spatial, params, out_mono.data());
    pne::gcn8::host::block_split_512_staged(
        w0.data(), w1.data(), w2.data(), w3.data(), w4.data(), w5.data(),
        w6.data(), w7.data(), tc.spatial, params, x.data(), y.data());

    const bool identical =
        std::memcmp(out_mono.data(), y.data(), plane * sizeof(float)) == 0;
    if (!identical) {
        for (std::size_t i = 0; i < plane; ++i) {
            if (std::memcmp(&out_mono[i], &y[i], sizeof(float)) != 0) {
                std::printf("  %s first diff at %zu: mono=%g staged=%g\n",
                            tc.name, i, out_mono[i], y[i]);
                break;
            }
        }
    }
    check(identical, tc.name);

    // The written slice must actually change (guards a no-op harness),
    // except in the zero-weights case where ln2/final can still move.
    bool slice_written = false;
    const std::size_t sg64 = static_cast<std::size_t>(tc.subgroup_id) * 64;
    for (std::size_t c = 0; c < 64; ++c)
        if (y[sg64 + c] != -123.0f) slice_written = true;
    check(slice_written, "subgroup slice written");
    // Plane 1 (attn_proj) must be materialized by s1, not left sentinel.
    bool plane1_written = false;
    for (std::size_t c = 0; c < 64; ++c)
        if (y[plane + sg64 + c] != -456.0f) plane1_written = true;
    check(plane1_written, "Y plane 1 materialized");
}

}  // namespace

int main() {
    // name, spatial, spatial_size, channels, subgroup, feat, weight,
    // attn_scale, constant, zero_weights
    run_case({"single position, subgroup 0", 1, 1, 512, 0, 2.0f, 0.05f,
              0.125f, false, false});
    run_case({"65 positions, subgroup 0", 65, 65, 512, 0, 2.0f, 0.05f,
              0.125f, false, false});
    run_case({"last slice, subgroup 7", 17, 17, 512, 7, 2.0f, 0.05f,
              0.125f, false, false});
    run_case({"middle slice, subgroup 3", 17, 17, 512, 3, 2.0f, 0.05f,
              0.125f, false, false});
    run_case({"channels=64 (slice fills row)", 9, 9, 64, 0, 2.0f, 0.05f,
              0.125f, false, false});
    run_case({"spatial_size padding (plane stride)", 5, 8, 512, 2, 2.0f,
              0.05f, 0.125f, false, false});
    run_case({"constant features (var=0)", 9, 9, 512, 0, 2.0f, 0.05f,
              0.125f, true, false});
    run_case({"zero projection weights", 9, 9, 512, 1, 2.0f, 0.05f,
              0.125f, false, true});
    run_case({"attn_scale 0 (uniform softmax)", 9, 9, 512, 0, 2.0f, 0.05f,
              0.0f, false, false});
    run_case({"large attn_scale (softmax saturation)", 9, 9, 512, 0, 2.0f,
              0.2f, 100.0f, false, false});
    run_case({"large values", 33, 33, 512, 5, 50.0f, 0.5f, 0.125f, false,
              false});
    run_case({"tiny values", 33, 33, 512, 0, 1e-4f, 1e-3f, 0.125f, false,
              false});

    if (failures == 0) std::printf("all tests passed\n");
    return failures == 0 ? 0 : 1;
}
