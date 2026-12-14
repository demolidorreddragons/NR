#pragma once
// DLSZIKA CPU executor (0.22): real op kernels for the ceded
// graph's op set (Conv, Linear, LayerNorm, Attention, blend).
// This is an executor, not a claim: dispatch of the ceded
// 106-block graph stays gated until its semantics (attrs,
// activation shapes/sources, weight internal order, pre/post)
// are evidenced -- ceded_semantics_blockers() decides that,
// never this file. Kernels take explicit shapes/attrs from
// the caller; nothing here invents graph semantics. Shape
// products are overflow-checked against data size, bias/
// gamma/beta must be exactly [len], out may alias any input
// (kernels compute into a local result first), and
// allocation failure / non-finite LayerNorm-Attention
// intermediates return unsupported with *out untouched.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace pne::dlszika {

struct Tensor {
  std::vector<std::uint32_t> shape;  // NCHW or [rows, cols]
  std::vector<float> data;
  std::size_t size() const { return data.size(); }
};

enum class ExecResult : std::uint8_t {
  ok = 0,
  shape_mismatch,
  unsupported,
};

// Conv2d NCHW, weight [O,I,KH,KW], optional bias [O].
// stride/pad explicit (attrs in a proven export).
ExecResult conv2d(const Tensor& in, const Tensor& weight,
                  const Tensor* bias, std::uint32_t stride_h,
                  std::uint32_t stride_w, std::uint32_t pad_h,
                  std::uint32_t pad_w, Tensor* out);

// Linear y = x @ W^T + b, x [rows,in], W [out,in].
ExecResult linear(const Tensor& in, const Tensor& weight,
                  const Tensor* bias, Tensor* out);

// LayerNorm over last dim, eps explicit.
ExecResult layer_norm(const Tensor& in, const Tensor* gamma,
                      const Tensor* beta, float eps, Tensor* out);

// Scaled dot-product attention, Q/K/V [heads, seq, dim].
ExecResult attention(const Tensor& q, const Tensor& k,
                     const Tensor& v, Tensor* out);

// Elementwise SiLU / residual add (graph glue ops).
ExecResult silu(const Tensor& in, Tensor* out);
ExecResult add(const Tensor& a, const Tensor& b, Tensor* out);

// Multiplier = neural relevance (Deniz, 2026-12-13): 1x is
// neural applied 1:1 vs base, 2x doubles relevance, ... 10x
// is 10:1. out = (base + m*neural) / (1+m); neural share
// 500/667/909 permille at 1x/2x/10x. m in [1,10], clamped.
ExecResult relevance_blend(const Tensor& base,
                           const Tensor& neural,
                           std::uint32_t multiplier, Tensor* out);
std::uint32_t relevance_share_permille(
    std::uint32_t multiplier) noexcept;

}  // namespace pne::dlszika
