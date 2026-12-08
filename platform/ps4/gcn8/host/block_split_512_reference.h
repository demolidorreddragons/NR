#pragma once

#include <cstddef>
#include <cstdint>

// CPU reference for block_split_512, used to prove on the host that the
// three stage kernels (block_split_512_s1 -> s2 -> s3) reproduce the
// monolithic block_split_512.comp math exactly, without a GPU. Both
// paths use identical operations and ascending summation order as the
// GLSL sources, so results are bit-identical (memcmp), no tolerance:
//  - softmax: monolithic t = exp(s-max)/sum_exp; attn = t*v and staged
//    exp(s-max)/sum_exp*v are the same two operations in the same order;
//  - FFN project: staged processes hidden units in ascending chunks of
//    64 carrying the accumulator, which is the monolithic ascending
//    i = 0..255 sum unchanged.
// The staged path materializes intermediates exactly like the ping-pong
// dispatch (host barrier between stages, descriptors never move):
//   s1: binding 11 = X (input) -> binding 12 = Y plane 0 = ln_out,
//       Y plane 1 = attn_proj
//   s2: binding 12 = Y (read both planes) -> binding 11 = X plane 0 = ln2
//       (the original input in X is dead after s1 and is overwritten)
//   s3: binding 11 = X (read ln2) -> binding 12 = Y plane 0 = final
// Final result is in Y plane 0, i.e. binding 12 as in the original.
// Plane stride is spatial_size*channels (spatial_size >= spatial,
// normally equal), so Y needs 2*spatial_size*channels floats.
//
// Preserved indexing quirks (identical in monolithic and stages):
//  - one thread per spatial position owns only the 64-channel slice at
//    subgroup_id*64 inside push.channels (LayerNorm mean/var divide by
//    64, not by channels); channels outside the slice are never read
//    or written. subgroup_id is a parameter here so tests can cover
//    every slice; on GCN wave64 with an 8x8 workgroup it is 0.
//  - QKV weight rows are (subgroup_id*64 + c)*64 + j with K/V at fixed
//    +64*512 / +128*512 offsets regardless of push.channels;
//  - FFN expand rows are (subgroup_id*256 + i)*64 + j, project rows
//    (subgroup_id*64 + c)*256 + i;
//  - attention is single-position: score[c] = q[c]*k[c]*attn_scale,
//    softmax over the 64 channels, attn_out[c] = score[c]*v[c];
//  - LayerNorm3 has no weight/bias; residuals add ln_out (into ln2)
//    and ln2 (into final), not the original input.
//
// This validates decomposition equivalence only; it does not prove
// GPU execution, PSBC codegen, or hardware behavior.

namespace pne::gcn8::host {

struct BlockSplit512Params {
    float ln_eps;
    float attn_scale;
    std::size_t channels;      // push.channels (512 in production)
    std::size_t spatial_size;  // push.spatial_size, >= spatial
    uint32_t subgroup_id;      // gl_SubgroupID; slice = subgroup_id*64
};

// Weight sizes (floats), for subgroup_id in [0, 8):
//   w0, w1, w4, w5: 512 (LN gain/bias, indexed subgroup_id*64 + c)
//   w2: 3*64*512 (QKV), w3: 64*512 (attn output projection)
//   w6, w7: 131072 (FFN expand/project)
// input/out: spatial_size*channels; only the first `spatial`
// positions' 64-channel slice is written in out.
void block_split_512_monolithic(const float* input, const float* w0,
                                const float* w1, const float* w2,
                                const float* w3, const float* w4,
                                const float* w5, const float* w6,
                                const float* w7, std::size_t spatial,
                                const BlockSplit512Params& params, float* out);

// Same math split as s1/s2/s3. x is caller-owned scratch of
// spatial_size*channels floats (binding 11; input copied in by the
// caller, overwritten with ln2 by s2), y is caller-owned scratch of
// 2*spatial_size*channels floats (binding 12; final result in plane 0).
void block_split_512_staged(const float* w0, const float* w1, const float* w2,
                            const float* w3, const float* w4, const float* w5,
                            const float* w6, const float* w7,
                            std::size_t spatial,
                            const BlockSplit512Params& params, float* x,
                            float* y);

}  // namespace pne::gcn8::host
