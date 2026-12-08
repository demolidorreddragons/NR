#pragma once

#include <cstddef>
#include <vector>

// CPU reference for block_final (Block 70), used to prove on the host
// that the two stage kernels (block_final_s1 -> block_final_s2)
// reproduce the monolithic block_final.comp math exactly, without a
// GPU. Both paths use identical operations and ascending summation
// order as the GLSL sources; the staged path materializes the
// intermediate proj[32] buffer (binding 12) between stages, exactly
// like the ping-pong dispatch, while the monolithic path keeps proj
// in registers. Final output lands in a 32-channel-per-position
// buffer; the original quirk write output[base+32] = blend_weight
// (lane 0 of subgroup 0, i.e. every position in this sequential
// model) is preserved in both paths, so the output buffer needs one
// extra float past the last position.
//
// This validates decomposition equivalence only; it does not prove
// GPU execution, PSBC codegen, or hardware behavior.

namespace pne::gcn8::host {

struct BlockFinalParams {
    float ln_eps;
    float blend_weight;
};

// inputs:  upsampled[spatial*32], image[spatial*4],
//          w0[32] (LN gain), w1[32] (LN bias), w2[32*32] (projection)
// output:  out[spatial*32 + 1]
void block_final_monolithic(const float* upsampled, const float* image,
                            const float* w0, const float* w1,
                            const float* w2, std::size_t spatial,
                            const BlockFinalParams& params, float* out);

// Same math split as block_final_s1 (LN+proj -> intermediate) and
// block_final_s2 (blend+clamp+quirk). intermediate is caller-owned
// scratch of spatial*32 floats (binding 12 in the real dispatch).
void block_final_staged(const float* upsampled, const float* image,
                        const float* w0, const float* w1, const float* w2,
                        std::size_t spatial, const BlockFinalParams& params,
                        float* intermediate, float* out);

}  // namespace pne::gcn8::host
