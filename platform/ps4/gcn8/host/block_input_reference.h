#pragma once

#include <cstddef>

// CPU reference for block_input (Block 0), used to prove on the host
// that the two stage kernels (block_input_s1 -> block_input_s2)
// reproduce the monolithic block_input.comp math exactly, without a
// GPU. Both paths mirror their GLSL sources operation-for-operation
// with ascending summation order; the staged path materializes the
// intermediate gelu(conv)[32] buffer (binding 12) between stages,
// exactly like the ping-pong dispatch, while the monolithic path
// keeps conv in registers. Final output (32 channels per position)
// lands in binding 11 in both paths.
//
// Differences between the sources, preserved as written:
//   - s1 accumulates mean interleaved with the 4->32 projection
//     (mean += acc per channel); the monolithic sums projected[c]
//     in a separate ascending loop. Same addition sequence.
//   - s1 fuses conv = ln * w3[c] + w4[c] in one expression; the
//     monolithic does conv_out[c] = ln_out[c] * w3[c] and then a
//     separate conv_out[c] += w4[c] loop. Identical under IEEE
//     round-to-nearest without FMA contraction (the default host
//     build: no -mfma / -ffast-math), so bit-identical output is
//     expected and checked with memcmp, no tolerance.
//   - The "Conv3x3 depthwise" of the monolithic is pointwise in
//     both sources: only w3[c]/w4[c] per channel, no neighbours.
//   - w7 (binding 10) is declared but unused by the monolithic and
//     not declared by the stages; it is not an input here.
//
// This validates decomposition equivalence only; it does not prove
// GPU execution, PSBC codegen, or hardware behavior.

namespace pne::gcn8::host {

struct BlockInputParams {
    float ln_eps;
};

// inputs:  input_image[spatial*4], w0[32*4] (4->32 projection),
//          w1[32] (LN gain), w2[32] (LN bias), w3[32] (pointwise
//          conv weight), w4[32] (conv bias), w5[32*32] (output
//          projection), w6[32] (output bias)
// output:  out[spatial*32]
void block_input_monolithic(const float* input_image, const float* w0,
                            const float* w1, const float* w2,
                            const float* w3, const float* w4,
                            const float* w5, const float* w6,
                            std::size_t spatial,
                            const BlockInputParams& params, float* out);

// Same math split as block_input_s1 (projection+LN+conv+gelu ->
// intermediate) and block_input_s2 (output projection).
// intermediate is caller-owned scratch of spatial*32 floats
// (binding 12 in the real dispatch).
void block_input_staged(const float* input_image, const float* w0,
                        const float* w1, const float* w2, const float* w3,
                        const float* w4, const float* w5, const float* w6,
                        std::size_t spatial, const BlockInputParams& params,
                        float* intermediate, float* out);

}  // namespace pne::gcn8::host
