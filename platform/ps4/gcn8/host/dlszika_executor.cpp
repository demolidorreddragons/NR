#include "dlszika_executor.h"

#include <algorithm>
#include <cmath>

namespace pne::dlszika {
namespace {
bool shape_ok(const Tensor& t, std::size_t dims) {
  if (t.shape.size() != dims) return false;
  std::size_t n = 1;
  for (auto d : t.shape) {
    if (d == 0) return false;
    n *= d;
  }
  return n == t.data.size();
}
}  // namespace

ExecResult conv2d(const Tensor& in, const Tensor& weight,
                  const Tensor* bias, std::uint32_t stride_h,
                  std::uint32_t stride_w, std::uint32_t pad_h,
                  std::uint32_t pad_w, Tensor* out) {
  if (!out || !shape_ok(in, 4) || !shape_ok(weight, 4) ||
      stride_h == 0 || stride_w == 0)
    return ExecResult::shape_mismatch;
  const auto n = in.shape[0], ci = in.shape[1], h = in.shape[2],
             w = in.shape[3];
  const auto co = weight.shape[0], kh = weight.shape[2],
             kw = weight.shape[3];
  if (weight.shape[1] != ci) return ExecResult::shape_mismatch;
  if (bias && bias->data.size() != co)
    return ExecResult::shape_mismatch;
  const std::uint32_t oh =
      (h + 2 * pad_h >= kh) ? (h + 2 * pad_h - kh) / stride_h + 1 : 0;
  const std::uint32_t ow =
      (w + 2 * pad_w >= kw) ? (w + 2 * pad_w - kw) / stride_w + 1 : 0;
  if (oh == 0 || ow == 0) return ExecResult::shape_mismatch;
  out->shape = {n, co, oh, ow};
  out->data.assign(static_cast<std::size_t>(n) * co * oh * ow, 0.0f);
  for (std::uint32_t b = 0; b < n; ++b)
    for (std::uint32_t o = 0; o < co; ++o)
      for (std::uint32_t y = 0; y < oh; ++y)
        for (std::uint32_t x = 0; x < ow; ++x) {
          float acc = bias ? bias->data[o] : 0.0f;
          for (std::uint32_t c = 0; c < ci; ++c)
            for (std::uint32_t ky = 0; ky < kh; ++ky)
              for (std::uint32_t kx = 0; kx < kw; ++kx) {
                const std::int64_t iy =
                    static_cast<std::int64_t>(y * stride_h + ky) - pad_h;
                const std::int64_t ix =
                    static_cast<std::int64_t>(x * stride_w + kx) - pad_w;
                if (iy < 0 || ix < 0 || iy >= h || ix >= w) continue;
                acc += in.data[((static_cast<std::size_t>(b) * ci + c) * h +
                                iy) * w + ix] *
                       weight.data[((static_cast<std::size_t>(o) * ci + c) *
                                        kh + ky) * kw + kx];
              }
          out->data[((static_cast<std::size_t>(b) * co + o) * oh + y) *
                        ow + x] = acc;
        }
  return ExecResult::ok;
}

ExecResult linear(const Tensor& in, const Tensor& weight,
                  const Tensor* bias, Tensor* out) {
  if (!out || !shape_ok(in, 2) || !shape_ok(weight, 2) ||
      weight.shape[1] != in.shape[1])
    return ExecResult::shape_mismatch;
  const auto rows = in.shape[0], cols = in.shape[1],
             o = weight.shape[0];
  if (bias && bias->data.size() != o)
    return ExecResult::shape_mismatch;
  out->shape = {rows, o};
  out->data.assign(static_cast<std::size_t>(rows) * o, 0.0f);
  for (std::uint32_t r = 0; r < rows; ++r)
    for (std::uint32_t j = 0; j < o; ++j) {
      float acc = bias ? bias->data[j] : 0.0f;
      for (std::uint32_t c = 0; c < cols; ++c)
        acc += in.data[static_cast<std::size_t>(r) * cols + c] *
               weight.data[static_cast<std::size_t>(j) * cols + c];
      out->data[static_cast<std::size_t>(r) * o + j] = acc;
    }
  return ExecResult::ok;
}

ExecResult layer_norm(const Tensor& in, const Tensor* gamma,
                      const Tensor* beta, float eps, Tensor* out) {
  if (!out || in.shape.empty() || in.data.empty() || eps <= 0)
    return ExecResult::shape_mismatch;
  const std::uint32_t cols = in.shape.back();
  if (cols == 0 || in.data.size() % cols != 0)
    return ExecResult::shape_mismatch;
  if ((gamma && gamma->data.size() != cols) ||
      (beta && beta->data.size() != cols))
    return ExecResult::shape_mismatch;
  *out = in;
  for (std::size_t r = 0; r < in.data.size(); r += cols) {
    double mean = 0, var = 0;
    for (std::uint32_t c = 0; c < cols; ++c) mean += in.data[r + c];
    mean /= cols;
    for (std::uint32_t c = 0; c < cols; ++c) {
      const double d = in.data[r + c] - mean;
      var += d * d;
    }
    var /= cols;
    const double inv = 1.0 / std::sqrt(var + eps);
    for (std::uint32_t c = 0; c < cols; ++c) {
      float v = static_cast<float>((in.data[r + c] - mean) * inv);
      if (gamma) v *= gamma->data[c];
      if (beta) v += beta->data[c];
      out->data[r + c] = v;
    }
  }
  return ExecResult::ok;
}

ExecResult attention(const Tensor& q, const Tensor& k,
                     const Tensor& v, Tensor* out) {
  if (!out || !shape_ok(q, 3) || !shape_ok(k, 3) ||
      !shape_ok(v, 3) || q.shape != k.shape || k.shape != v.shape)
    return ExecResult::shape_mismatch;
  const auto heads = q.shape[0], seq = q.shape[1], dim = q.shape[2];
  *out = q;
  const float scale = 1.0f / std::sqrt(static_cast<float>(dim));
  std::vector<float> scores(seq);
  for (std::uint32_t hd = 0; hd < heads; ++hd)
    for (std::uint32_t i = 0; i < seq; ++i) {
      float mx = -1e30f;
      for (std::uint32_t j = 0; j < seq; ++j) {
        float s = 0;
        for (std::uint32_t d = 0; d < dim; ++d)
          s += q.data[(static_cast<std::size_t>(hd) * seq + i) * dim + d] *
               k.data[(static_cast<std::size_t>(hd) * seq + j) * dim + d];
        scores[j] = s * scale;
        mx = std::max(mx, scores[j]);
      }
      float sum = 0;
      for (auto& s : scores) { s = std::exp(s - mx); sum += s; }
      for (std::uint32_t d = 0; d < dim; ++d) {
        float acc = 0;
        for (std::uint32_t j = 0; j < seq; ++j)
          acc += (scores[j] / sum) *
                 v.data[(static_cast<std::size_t>(hd) * seq + j) * dim + d];
        out->data[(static_cast<std::size_t>(hd) * seq + i) * dim + d] = acc;
      }
    }
  return ExecResult::ok;
}

ExecResult silu(const Tensor& in, Tensor* out) {
  if (!out) return ExecResult::shape_mismatch;
  *out = in;
  for (auto& v : out->data) v = v / (1.0f + std::exp(-v));
  return ExecResult::ok;
}

ExecResult add(const Tensor& a, const Tensor& b, Tensor* out) {
  if (!out || a.shape != b.shape || a.data.size() != b.data.size())
    return ExecResult::shape_mismatch;
  *out = a;
  for (std::size_t i = 0; i < a.data.size(); ++i)
    out->data[i] = a.data[i] + b.data[i];
  return ExecResult::ok;
}

std::uint32_t relevance_share_permille(
    std::uint32_t multiplier) noexcept {
  const std::uint32_t m = std::clamp(multiplier, 1u, 10u);
  return (m * 1000 + (1 + m) / 2) / (1 + m);
}

ExecResult relevance_blend(const Tensor& base,
                           const Tensor& neural,
                           std::uint32_t multiplier, Tensor* out) {
  if (!out || base.shape != neural.shape ||
      base.data.size() != neural.data.size())
    return ExecResult::shape_mismatch;
  const float m =
      static_cast<float>(std::clamp(multiplier, 1u, 10u));
  *out = base;
  for (std::size_t i = 0; i < base.data.size(); ++i)
    out->data[i] = (base.data[i] + m * neural.data[i]) / (1.0f + m);
  return ExecResult::ok;
}

}  // namespace pne::dlszika
