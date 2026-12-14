#include "dlszika_executor.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <utility>

namespace pne::dlszika {
namespace {
// Overflow-checked shape product == data size. The unchecked
// product could wrap size_t and validate a shape whose real
// element count far exceeds data, turning every kernel index
// below into an out-of-bounds read.
bool shape_consistent(const Tensor& t) {
  if (t.shape.empty()) return t.data.empty();
  std::size_t n = 1;
  for (auto d : t.shape) {
    if (d == 0) return t.data.empty();
    if (n > std::numeric_limits<std::size_t>::max() / d)
      return false;
    n *= d;
  }
  return n == t.data.size();
}
bool shape_ok(const Tensor& t, std::size_t dims) {
  return t.shape.size() == dims && !t.data.empty() &&
         shape_consistent(t);
}
bool vector_ok(const Tensor& t, std::uint32_t len) {
  return t.shape.size() == 1 && t.shape[0] == len &&
         t.data.size() == len;
}
// Kernels compute into a local result and move-assign at the
// end: out may alias any input, and an allocation failure
// leaves *out untouched instead of half-written. Allocation
// failure is reported, never thrown through the caller.
bool alloc_result(Tensor* result,
                  std::vector<std::uint32_t> shape,
                  std::size_t count) {
  try {
    result->shape = std::move(shape);
    result->data.assign(count, 0.0f);
  } catch (const std::bad_alloc&) {
    return false;
  }
  return true;
}
bool copy_result(const Tensor& in, Tensor* result) {
  try {
    *result = in;
  } catch (const std::bad_alloc&) {
    return false;
  }
  return true;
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
  if (bias && !vector_ok(*bias, co))
    return ExecResult::shape_mismatch;
  // 64-bit extent math: h + 2*pad_h and y*stride_h + ky
  // overflow uint32 for large pad/stride attrs.
  const std::uint64_t padded_h =
      static_cast<std::uint64_t>(h) + 2ull * pad_h;
  const std::uint64_t padded_w =
      static_cast<std::uint64_t>(w) + 2ull * pad_w;
  const std::uint64_t oh64 =
      padded_h >= kh ? (padded_h - kh) / stride_h + 1 : 0;
  const std::uint64_t ow64 =
      padded_w >= kw ? (padded_w - kw) / stride_w + 1 : 0;
  if (oh64 == 0 || ow64 == 0 ||
      oh64 > std::numeric_limits<std::uint32_t>::max() ||
      ow64 > std::numeric_limits<std::uint32_t>::max())
    return ExecResult::shape_mismatch;
  const auto oh = static_cast<std::uint32_t>(oh64);
  const auto ow = static_cast<std::uint32_t>(ow64);
  Tensor result;
  const std::size_t out_count =
      static_cast<std::size_t>(n) * co * oh * ow;
  if (!alloc_result(&result, {n, co, oh, ow}, out_count))
    return ExecResult::unsupported;
  for (std::uint32_t b = 0; b < n; ++b)
    for (std::uint32_t o = 0; o < co; ++o)
      for (std::uint32_t y = 0; y < oh; ++y)
        for (std::uint32_t x = 0; x < ow; ++x) {
          float acc = bias ? bias->data[o] : 0.0f;
          for (std::uint32_t c = 0; c < ci; ++c)
            for (std::uint32_t ky = 0; ky < kh; ++ky)
              for (std::uint32_t kx = 0; kx < kw; ++kx) {
                const std::int64_t iy =
                    static_cast<std::int64_t>(
                        static_cast<std::uint64_t>(y) * stride_h +
                        ky) -
                    pad_h;
                const std::int64_t ix =
                    static_cast<std::int64_t>(
                        static_cast<std::uint64_t>(x) * stride_w +
                        kx) -
                    pad_w;
                if (iy < 0 || ix < 0 || iy >= h || ix >= w) continue;
                acc += in.data[((static_cast<std::size_t>(b) * ci + c) * h +
                                iy) * w + ix] *
                       weight.data[((static_cast<std::size_t>(o) * ci + c) *
                                        kh + ky) * kw + kx];
              }
          result.data[((static_cast<std::size_t>(b) * co + o) *
                           oh +
                       y) *
                          ow +
                      x] = acc;
        }
  *out = std::move(result);
  return ExecResult::ok;
}

ExecResult linear(const Tensor& in, const Tensor& weight,
                  const Tensor* bias, Tensor* out) {
  if (!out || !shape_ok(in, 2) || !shape_ok(weight, 2) ||
      weight.shape[1] != in.shape[1])
    return ExecResult::shape_mismatch;
  const auto rows = in.shape[0], cols = in.shape[1],
             o = weight.shape[0];
  if (bias && !vector_ok(*bias, o))
    return ExecResult::shape_mismatch;
  Tensor result;
  if (!alloc_result(&result, {rows, o},
                    static_cast<std::size_t>(rows) * o))
    return ExecResult::unsupported;
  for (std::uint32_t r = 0; r < rows; ++r)
    for (std::uint32_t j = 0; j < o; ++j) {
      float acc = bias ? bias->data[j] : 0.0f;
      for (std::uint32_t c = 0; c < cols; ++c)
        acc += in.data[static_cast<std::size_t>(r) * cols + c] *
               weight.data[static_cast<std::size_t>(j) * cols + c];
      result.data[static_cast<std::size_t>(r) * o + j] = acc;
    }
  *out = std::move(result);
  return ExecResult::ok;
}

ExecResult layer_norm(const Tensor& in, const Tensor* gamma,
                      const Tensor* beta, float eps, Tensor* out) {
  // eps must be finite: NaN slips past eps <= 0 and poisons
  // every output. Shape product must equal data size, not
  // merely divide it (shape {2,3} with 9 values used to
  // return an inconsistent tensor as ok).
  if (!out || in.shape.empty() || in.data.empty() ||
      !shape_consistent(in) || !std::isfinite(eps) || eps <= 0)
    return ExecResult::shape_mismatch;
  const std::uint32_t cols = in.shape.back();
  if (cols == 0 || in.data.size() % cols != 0)
    return ExecResult::shape_mismatch;
  if ((gamma && !vector_ok(*gamma, cols)) ||
      (beta && !vector_ok(*beta, cols)))
    return ExecResult::shape_mismatch;
  Tensor result;
  if (!copy_result(in, &result)) return ExecResult::unsupported;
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
    if (!std::isfinite(mean) || !std::isfinite(var) ||
        !std::isfinite(inv))
      return ExecResult::unsupported;
    for (std::uint32_t c = 0; c < cols; ++c) {
      float v = static_cast<float>((in.data[r + c] - mean) * inv);
      if (gamma) v *= gamma->data[c];
      if (beta) v += beta->data[c];
      result.data[r + c] = v;
    }
  }
  *out = std::move(result);
  return ExecResult::ok;
}

ExecResult attention(const Tensor& q, const Tensor& k,
                     const Tensor& v, Tensor* out) {
  if (!out || !shape_ok(q, 3) || !shape_ok(k, 3) ||
      !shape_ok(v, 3) || q.shape != k.shape || k.shape != v.shape)
    return ExecResult::shape_mismatch;
  const auto heads = q.shape[0], seq = q.shape[1], dim = q.shape[2];
  Tensor result;
  if (!copy_result(q, &result)) return ExecResult::unsupported;
  const float scale = 1.0f / std::sqrt(static_cast<float>(dim));
  std::vector<float> scores;
  try {
    scores.assign(seq, 0.0f);
  } catch (const std::bad_alloc&) {
    return ExecResult::unsupported;
  }
  for (std::uint32_t hd = 0; hd < heads; ++hd)
    for (std::uint32_t i = 0; i < seq; ++i) {
      for (std::uint32_t j = 0; j < seq; ++j) {
        float s = 0;
        for (std::uint32_t d = 0; d < dim; ++d)
          s += q.data[(static_cast<std::size_t>(hd) * seq + i) * dim + d] *
               k.data[(static_cast<std::size_t>(hd) * seq + j) * dim + d];
        scores[j] = s * scale;
        // Non-finite scores (NaN/inf inputs or overflow)
        // would make the softmax sum 0/NaN and every output
        // NaN while returning ok; fail closed instead. The
        // old mx seed of -1e30 also zeroed the sum for
        // legitimately very negative finite scores.
        if (!std::isfinite(scores[j]))
          return ExecResult::unsupported;
      }
      const float mx =
          *std::max_element(scores.begin(), scores.end());
      float sum = 0;
      for (auto& s : scores) { s = std::exp(s - mx); sum += s; }
      if (!(sum > 0) || !std::isfinite(sum))
        return ExecResult::unsupported;
      for (std::uint32_t d = 0; d < dim; ++d) {
        float acc = 0;
        for (std::uint32_t j = 0; j < seq; ++j)
          acc += (scores[j] / sum) *
                 v.data[(static_cast<std::size_t>(hd) * seq + j) * dim + d];
        result.data[(static_cast<std::size_t>(hd) * seq + i) *
                        dim +
                    d] = acc;
      }
    }
  *out = std::move(result);
  return ExecResult::ok;
}

ExecResult silu(const Tensor& in, Tensor* out) {
  if (!out || !shape_consistent(in))
    return ExecResult::shape_mismatch;
  Tensor result;
  if (!copy_result(in, &result)) return ExecResult::unsupported;
  for (auto& v : result.data) v = v / (1.0f + std::exp(-v));
  *out = std::move(result);
  return ExecResult::ok;
}

ExecResult add(const Tensor& a, const Tensor& b, Tensor* out) {
  if (!out || a.shape != b.shape ||
      a.data.size() != b.data.size() || !shape_consistent(a) ||
      !shape_consistent(b))
    return ExecResult::shape_mismatch;
  Tensor result;
  if (!copy_result(a, &result)) return ExecResult::unsupported;
  for (std::size_t i = 0; i < a.data.size(); ++i)
    result.data[i] = a.data[i] + b.data[i];
  *out = std::move(result);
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
      base.data.size() != neural.data.size() ||
      !shape_consistent(base) || !shape_consistent(neural))
    return ExecResult::shape_mismatch;
  const float m =
      static_cast<float>(std::clamp(multiplier, 1u, 10u));
  Tensor result;
  if (!copy_result(base, &result)) return ExecResult::unsupported;
  for (std::size_t i = 0; i < base.data.size(); ++i)
    result.data[i] =
        (base.data[i] + m * neural.data[i]) / (1.0f + m);
  *out = std::move(result);
  return ExecResult::ok;
}

}  // namespace pne::dlszika
