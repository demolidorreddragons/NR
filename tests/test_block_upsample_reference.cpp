#include "block_upsample_reference.h"

#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace pne::gcn8::host;

namespace {

int g_checks = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        ++g_checks;                                                     \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            assert(cond);                                               \
        }                                                               \
    } while (0)

// Evidenced channel groups and nothing outside 48-69.
void test_channel_groups() {
    for (int b = 48; b <= 55; ++b) CHECK(upsample_channels_for_block(b) == 256);
    for (int b = 56; b <= 61; ++b) CHECK(upsample_channels_for_block(b) == 128);
    for (int b = 62; b <= 65; ++b) CHECK(upsample_channels_for_block(b) == 64);
    for (int b = 66; b <= 69; ++b) CHECK(upsample_channels_for_block(b) == 32);
    CHECK(upsample_channels_for_block(47) == 0);
    CHECK(upsample_channels_for_block(70) == 0);
}

// Contradiction 1, named: .comp/block_graph treat all 22 blocks
// 48-69 as UPSAMPLE, but manifest record sizes distinguish only
// the 4 transition blocks 48/56/62/66; the other 18 carry the
// fused-block size fused_end(c)+16.
void test_range_vs_transition_contradiction() {
    int transitions = 0;
    for (int b = kUpsampleFirstBlock; b <= kUpsampleLastBlock; ++b) {
        if (upsample_is_transition_block(b)) ++transitions;
    }
    CHECK(kUpsampleLastBlock - kUpsampleFirstBlock + 1 == 22);
    CHECK(transitions == 4);
    CHECK(upsample_is_transition_block(48));
    CHECK(upsample_is_transition_block(56));
    CHECK(upsample_is_transition_block(62));
    CHECK(upsample_is_transition_block(66));
    CHECK(!upsample_is_transition_block(49));
    CHECK(!upsample_is_transition_block(69));
    // Within a group, every non-transition block has the same
    // (fused) record size, different from the transition record.
    for (const UpsampleGroup& g : kUpsampleGroups) {
        const std::size_t transition =
            upsample_manifest_record_bytes(g.first_block);
        for (int b = g.first_block + 1; b <= g.last_block; ++b) {
            CHECK(upsample_manifest_record_bytes(b) ==
                  upsample_manifest_record_bytes(g.first_block + 1));
            CHECK(upsample_manifest_record_bytes(b) != transition);
        }
    }
    CHECK(upsample_manifest_record_bytes(47) == 0);
    CHECK(upsample_manifest_record_bytes(70) == 0);
}

// Exact manifest record sizes (reference_layout_sizes arithmetic)
// and the transition delta: 2c*c projection elements plus the
// extra transition scale/padding term. The delta alone does not
// prove offset/order/dtype inside the record.
void test_record_sizes_and_delta() {
    struct Expected {
        int transition_block;
        std::uint32_t c;
        std::size_t transition_bytes;
        std::size_t fused_bytes;
    };
    const Expected expected[4] = {
        {48, 256, 820784, 689232},
        {56, 128, 230176, 197184},
        {62, 64, 70048, 61760},
        {66, 32, 22784, 20672},
    };
    for (const Expected& e : expected) {
        CHECK(upsample_manifest_record_bytes(e.transition_block) ==
              e.transition_bytes);
        CHECK(upsample_manifest_record_bytes(e.transition_block + 1) ==
              e.fused_bytes);
        const std::size_t delta = e.transition_bytes - e.fused_bytes;
        const std::size_t proj =
            upsample_transition_projection_elements(e.c);
        CHECK(proj == std::size_t{2} * e.c * e.c);
        CHECK(delta > proj);  // extra scale/padding term exists
        std::printf("c=%u transition=%zu fused=%zu delta=%zu "
                    "2c*c=%zu extra=%zu\n",
                    e.c, e.transition_bytes, e.fused_bytes, delta, proj,
                    delta - proj);
    }
}

// Contradiction 2, named: a 2x pixel shuffle emitting c channels
// needs 4c input channels; the evidenced transition is 2c -> c.
// The .comp's other claim (out = in/2, in = group channels c)
// needs 4*(c/2) = 2c input channels, also != c. Neither shuffle
// reading fits the evidenced shapes.
void test_pixel_shuffle_ratio_contradiction() {
    for (const UpsampleGroup& g : kUpsampleGroups) {
        const std::uint32_t c = g.channels;
        CHECK(pixel_shuffle2_required_input_channels(c) == 4 * c);
        CHECK(pixel_shuffle2_required_input_channels(c) != 2 * c);
        CHECK(pixel_shuffle2_required_input_channels(c / 2) == 2 * c);
        CHECK(pixel_shuffle2_required_input_channels(c / 2) != c);
    }
}

// Contradictions 3-5, named: no H/W, 1 record vs 8 bindings,
// skip binding with no manifest tensor.
void test_missing_evidence() {
    for (int b = kUpsampleFirstBlock; b <= kUpsampleLastBlock; ++b) {
        CHECK(!upsample_spatial_dims_known(b));
    }
    CHECK(kUpsampleManifestRecordsPerBlock == 1);
    CHECK(kUpsampleWeightBindingCount == 8);
    CHECK(kUpsampleManifestRecordsPerBlock != kUpsampleWeightBindingCount);
    CHECK(kUpsampleFirstWeightBinding == 3);
    CHECK(kUpsampleFirstWeightBinding + kUpsampleWeightBindingCount - 1 ==
          10);
    CHECK(kUpsampleInputBinding == 0);
    CHECK(kUpsampleSkipBinding == 2);
    CHECK(!kUpsampleSkipTensorInManifest);
    CHECK(kUpsampleIntermediateInBinding == 11);
    CHECK(kUpsampleIntermediateOutBinding == 12);
}

// Gate: semantics incomplete, all blockers named, and the
// full-block reference refuses without writing output (sentinel).
void test_gate_closed_and_no_write() {
    CHECK(!upsample_semantics_complete());
    const std::uint32_t blockers = upsample_blockers();
    const UpsampleBlocker all[] = {
        UpsampleBlocker::block_range_vs_transition_blocks,
        UpsampleBlocker::pixel_shuffle_channel_ratio,
        UpsampleBlocker::spatial_dims_unknown,
        UpsampleBlocker::weight_record_vs_bindings,
        UpsampleBlocker::skip_tensor_absent,
        UpsampleBlocker::layout_nhwc_vs_nchw,
        UpsampleBlocker::semantics_incomplete,
    };
    for (UpsampleBlocker b : all) {
        CHECK((blockers & static_cast<std::uint32_t>(b)) != 0);
        std::printf("blocker: %s\n", upsample_blocker_name(b));
    }
    const float in[4] = {1.0f, 2.0f, 3.0f, 4.0f};
    float out[4] = {-777.0f, -777.0f, -777.0f, -777.0f};
    for (int b : {48, 56, 62, 66, 69}) {
        CHECK(block_upsample_reference(b, in, 4, out, 4) ==
              UpsampleRefStatus::gated_semantics_unproven);
    }
    for (float v : out) CHECK(v == -777.0f);  // nothing written
    CHECK(block_upsample_reference(47, in, 4, out, 4) ==
          UpsampleRefStatus::invalid_argument);
    CHECK(block_upsample_reference(48, nullptr, 4, out, 4) ==
          UpsampleRefStatus::invalid_argument);
}

// The one shape-proved piece: 2c -> c projection under a
// caller-declared layout, checked against an independent naive
// recomputation in double precision for every evidenced c.
void test_transition_projection_equivalence() {
    for (const UpsampleGroup& g : kUpsampleGroups) {
        const std::uint32_t c = g.channels;
        const std::size_t spatial = 3;
        std::vector<float> in(spatial * 2 * c);
        std::vector<float> w(std::size_t{c} * 2 * c);
        std::vector<float> out(spatial * c, -1.0f);
        for (std::size_t i = 0; i < in.size(); ++i) {
            in[i] = static_cast<float>((i * 37) % 101) / 50.0f - 1.0f;
        }
        for (std::size_t i = 0; i < w.size(); ++i) {
            w[i] = static_cast<float>((i * 53) % 89) / 89.0f - 0.5f;
        }
        CHECK(transition_projection_2c_to_c(in.data(), w.data(), spatial,
                                            c, out.data()) ==
              UpsampleRefStatus::ok_projection_only);
        double max_err = 0.0;
        for (std::size_t p = 0; p < spatial; ++p) {
            for (std::uint32_t o = 0; o < c; ++o) {
                double acc = 0.0;
                for (std::size_t i = 0; i < std::size_t{2} * c; ++i) {
                    acc += static_cast<double>(w[std::size_t{o} * 2 * c + i]) *
                           in[p * 2 * c + i];
                }
                const double err =
                    std::abs(acc - static_cast<double>(out[p * c + o]));
                if (err > max_err) max_err = err;
            }
        }
        std::printf("projection c=%u spatial=%zu max_err_vs_double=%g\n",
                    c, spatial, max_err);
        CHECK(max_err < 1e-3);
    }
    float dummy = 0.0f;
    CHECK(transition_projection_2c_to_c(nullptr, &dummy, 1, 32, &dummy) ==
          UpsampleRefStatus::invalid_argument);
    CHECK(transition_projection_2c_to_c(&dummy, &dummy, 0, 32, &dummy) ==
          UpsampleRefStatus::invalid_argument);
    CHECK(transition_projection_2c_to_c(&dummy, &dummy, 1, 0, &dummy) ==
          UpsampleRefStatus::invalid_argument);
}

}  // namespace

int main() {
    test_channel_groups();
    test_range_vs_transition_contradiction();
    test_record_sizes_and_delta();
    test_pixel_shuffle_ratio_contradiction();
    test_missing_evidence();
    test_gate_closed_and_no_write();
    test_transition_projection_equivalence();
    std::printf("block_upsample_reference: %d checks PASSED "
                "(gate remains closed)\n",
                g_checks);
    return 0;
}
