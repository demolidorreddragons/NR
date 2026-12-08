#pragma once

#include <cstddef>

// CPU reference for block_fused, used to prove on the host that the
// three stage kernels (block_fused_s1 -> block_fused_s2 ->
// block_fused_s3) reproduce the monolithic block_fused.comp math
// exactly, without a GPU. Each path mirrors its own GLSL source
// operation-for-operation: the monolithic path keeps the original
// left-associative ascending expression chains (a + b + c + d, bias
// last) and the precomputed attn_out[], while the staged path keeps
// the stages' accumulator-from-0 ascending loops, the mean
// accumulated during projection, and s2's folded
// ((exp_score / sum_exp) * v) * w5 term (same association as the
// original separate loops, per the s2 header). The staged path
// materializes both intermediate buffers between stages, exactly
// like the ping-pong dispatch: s1 reads binding 11 and writes ln[4]
// to binding 12, s2 reads 12 and writes ln2[4] back to 11, s3 reads
// 11 and writes the final 4 channels to 12.
//
// Preserved quirks of the original shader (not "fixed" here):
//   - Attention is per-channel, not cross-position: scores[c] =
//     q[c] * k[c] * attn_scale, softmax over the 4 channels,
//     attn_out[c] = softmax[c] * v[c].
//   - No LayerNorm weight/bias anywhere; residuals add ln (in s2)
//     and ln2 (in s3).
//   - w6 is indexed w6[i * 4 + j] for i < 16 (a [16][4] layout),
//     despite the monolithic comment calling it [4, 16]; w7 is
//     indexed w7[c * 16 + i]. Channel count 4 and FFN hidden 16 are
//     hardcoded in the shaders regardless of push.channels.
//   - QKV has no bias; only the input projection adds w1.
//
// inversesqrt/exp/tanh use host libm (1/sqrt, std::exp, std::tanh)
// identically in both paths, and the .cpp disables FMA contraction
// for its translation unit so the chain form and the accumulator
// form stay bit-identical under optimization. This validates
// decomposition equivalence only; it does not prove GPU execution,
// PSBC codegen, or hardware behavior (GPU transcendentals may
// differ in last bits).

namespace pne::gcn8::host {

struct BlockFusedParams {
    float ln_eps;
    float attn_scale;
};

// Weight buffers at their original binding numbers:
//   w0[16] input projection [4][4], w1[4] its bias,
//   w2[16] Q, w3[16] K, w4[16] V, w5[16] attention output projection,
//   w6[64] FFN expand [16][4], w7[64] FFN project [4][16].
struct BlockFusedWeights {
    const float* w0;
    const float* w1;
    const float* w2;
    const float* w3;
    const float* w4;
    const float* w5;
    const float* w6;
    const float* w7;
};

// input: input[spatial*4] (binding 11 contents)
// output: out[spatial*4] (binding 12 contents)
void block_fused_monolithic(const float* input,
                            const BlockFusedWeights& weights,
                            std::size_t spatial,
                            const BlockFusedParams& params, float* out);

// Same math split as block_fused_s1/s2/s3. intermediate11 and
// intermediate12 are caller-owned scratch of spatial*4 floats each
// (bindings 11 and 12 in the real dispatch); on return,
// intermediate11 holds ln2 and intermediate12 holds the final
// output, which is also copied to out.
void block_fused_staged(const float* input, const BlockFusedWeights& weights,
                        std::size_t spatial, const BlockFusedParams& params,
                        float* intermediate11, float* intermediate12,
                        float* out);

}  // namespace pne::gcn8::host
