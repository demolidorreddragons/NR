#include "dlszika_rewrite.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
namespace pne::gcn8::host::dlszika {
namespace {
bool finite_all(const float* x, std::size_t n) {
  for (std::size_t i = 0; i < n; ++i)
    if (!std::isfinite(x[i])) return false;
  return true;
}
// Soma em arvore pareada: deterministica, espelha reducao wave/LDS.
double tree_sum(const float* x, std::size_t n) {
  if (n == 0) return 0;
  std::vector<double> buf(x, x + n);
  std::size_t m = n;
  while (m > 1) {
    std::size_t h = m / 2;
    for (std::size_t i = 0; i < h; ++i) buf[i] = buf[2 * i] + buf[2 * i + 1];
    if (m % 2) buf[h] = buf[m - 1], ++h;
    m = h;
  }
  return buf[0];
}
}  // namespace

std::vector<RewriteStep> rewrite_plan(BlockKind kind) {
  switch (kind) {
    case BlockKind::attention:
      return {{Primitive::gemm, "S = (Q * K^T) * scale"},
              {Primitive::row_max, "m = max_j S_ij (identidade exata)"},
              {Primitive::exp_elementwise, "P = exp(S - m)"},
              {Primitive::row_sum, "l = sum_j P_ij"},
              {Primitive::gemm, "O_unnorm = P * V (tiles, online rescale)"},
              {Primitive::scale_rows, "O = O_unnorm / l"}};
    case BlockKind::layer_norm:
      return {{Primitive::mean_var, "mean, var(1/N) por linha"},
              {Primitive::rsqrt, "inv = rsqrt(var + eps)"},
              {Primitive::affine_rows, "y = (x-mean)*inv*gamma + beta"}};
    default:
      return {};  // nativo ou desconhecido: sem reescrita declarada
  }
}
RewriteSummary summarize_rewrites(const std::vector<BlockKind>& kinds) {
  RewriteSummary s;
  std::uint32_t c[6] = {};
  for (BlockKind k : kinds) {
    if (k == BlockKind::unknown) return s;  // fail-closed
    c[static_cast<std::size_t>(k)]++;
    if (k == BlockKind::attention || k == BlockKind::layer_norm)
      ++s.rewritten_blocks;
    else
      ++s.native_blocks;
  }
  s.matches_proven_graph =
      kinds.size() == kGraphBlocks && c[0] == kGraphInput &&
      c[1] == kGraphConv && c[2] == kGraphAttention &&
      c[3] == kGraphLinear && c[4] == kGraphLayerNorm &&
      c[5] == kGraphOutput;
  return s;
}
bool layer_norm_rewrite(const float* x, const float* gamma,
                        const float* beta, std::size_t n, float eps,
                        float* y) {
  if (!x || !y || n == 0 || !(eps > 0) || !finite_all(x, n) ||
      (gamma && !finite_all(gamma, n)) || (beta && !finite_all(beta, n)))
    return false;
  const double mean = tree_sum(x, n) / static_cast<double>(n);
  std::vector<float> dev(n);
  for (std::size_t i = 0; i < n; ++i)
    dev[i] = static_cast<float>(static_cast<double>(x[i]) - mean);
  std::vector<float> sq(n);
  for (std::size_t i = 0; i < n; ++i) sq[i] = dev[i] * dev[i];
  const double var = tree_sum(sq.data(), n) / static_cast<double>(n);
  const double inv = 1.0 / std::sqrt(var + eps);
  for (std::size_t i = 0; i < n; ++i) {
    double v = dev[i] * inv;
    if (gamma) v *= gamma[i];
    if (beta) v += beta[i];
    y[i] = static_cast<float>(v);
  }
  return true;
}
bool attention_rewrite(const float* q, const float* k, const float* v,
                       std::size_t seq, std::size_t d, float scale,
                       std::size_t key_tile, float* out) {
  if (!q || !k || !v || !out || seq == 0 || d == 0 || key_tile == 0 ||
      !std::isfinite(scale) || !finite_all(q, seq * d) ||
      !finite_all(k, seq * d) || !finite_all(v, seq * d))
    return false;
  // Online softmax: estado por linha (m, l, acc[d]); cada tile
  // reescala por exp(m_old-m_new), identidade exata do softmax.
  for (std::size_t i = 0; i < seq; ++i) {
    double m = -std::numeric_limits<double>::infinity(), l = 0;
    std::vector<double> acc(d, 0.0);
    for (std::size_t t0 = 0; t0 < seq; t0 += key_tile) {
      const std::size_t t1 = std::min(seq, t0 + key_tile);
      std::vector<double> s(t1 - t0);
      double tile_max = m;
      for (std::size_t j = t0; j < t1; ++j) {
        double dot = 0;
        for (std::size_t e = 0; e < d; ++e)
          dot += static_cast<double>(q[i * d + e]) * k[j * d + e];
        s[j - t0] = dot * scale;
        tile_max = std::max(tile_max, s[j - t0]);
      }
      const double rescale = std::exp(m - tile_max);  // exp(-inf)=0 no 1o
      l *= rescale;
      for (double& a : acc) a *= rescale;
      m = tile_max;
      for (std::size_t j = t0; j < t1; ++j) {
        const double p = std::exp(s[j - t0] - m);
        l += p;
        for (std::size_t e = 0; e < d; ++e) acc[e] += p * v[j * d + e];
      }
    }
    for (std::size_t e = 0; e < d; ++e)
      out[i * d + e] = static_cast<float>(acc[e] / l);
  }
  return true;
}

const char* input_error_string(InputError e) noexcept {
  switch (e) {
    case InputError::none: return "none";
    case InputError::null_argument: return "null_argument";
    case InputError::layout_undeclared: return "layout_undeclared";
    case InputError::bad_dimensions: return "bad_dimensions";
    case InputError::bad_stride: return "bad_stride";
    case InputError::non_finite: return "non_finite";
    case InputError::out_of_range: return "out_of_range";
  }
  return "unknown";
}
namespace {
bool valid_frame(const FrameInputs& in, InputError* err) {
  if (!in.color || !in.depth || !in.motion) {
    *err = InputError::null_argument; return false;
  }
  if (in.width != kInputWidth || in.height != kInputHeight) {
    *err = InputError::bad_dimensions; return false;
  }
  if (in.color_stride < in.width * 3u || in.depth_stride < in.width ||
      in.motion_stride < in.width * 2u) {
    *err = InputError::bad_stride; return false;
  }
  return true;
}
}  // namespace
InputError pack_inputs(const FrameInputs& in, const InputLayout& layout,
                       std::uint16_t* out) {
  if (!out) return InputError::null_argument;
  if (!layout.declared()) return InputError::layout_undeclared;
  InputError err;
  if (!valid_frame(in, &err)) return err;
  const std::size_t plane = static_cast<std::size_t>(in.width) * in.height;
  // Ordem de planos conforme layout declarado pelo chamador.
  int plane_of[6];  // indices logicos: 0,1,2 cor; 3 depth; 4,5 motion
  if (layout.order == ChannelOrder::color_depth_motion) {
    int p[6] = {0, 1, 2, 3, 4, 5};
    std::memcpy(plane_of, p, sizeof p);
  } else {
    int p[6] = {0, 1, 2, 4, 5, 3};
    std::memcpy(plane_of, p, sizeof p);
  }
  for (std::uint32_t y = 0; y < in.height; ++y)
    for (std::uint32_t x = 0; x < in.width; ++x) {
      float logical[6];
      const float* c = in.color + y * in.color_stride + x * 3;
      const float* mo = in.motion + y * in.motion_stride + x * 2;
      logical[0] = c[0]; logical[1] = c[1]; logical[2] = c[2];
      logical[3] = in.depth[y * in.depth_stride + x];
      logical[4] = mo[0]; logical[5] = mo[1];
      for (int ch = 0; ch < 6; ++ch)
        if (!std::isfinite(logical[ch])) return InputError::non_finite;
      for (int ch = 0; ch < 3; ++ch)
        if (logical[ch] < 0.0f || logical[ch] > 1.0f)
          return InputError::out_of_range;
      if (layout.color == ColorRange::signed_unit)
        for (int ch = 0; ch < 3; ++ch) logical[ch] = logical[ch] * 2 - 1;
      if (layout.motion == MotionUnits::normalized_by_size) {
        logical[4] /= static_cast<float>(in.width);
        logical[5] /= static_cast<float>(in.height);
      }
      const std::size_t idx = static_cast<std::size_t>(y) * in.width + x;
      for (int ch = 0; ch < 6; ++ch)
        out[static_cast<std::size_t>(plane_of[ch]) * plane + idx] =
            f32_to_f16_local(logical[ch]);
    }
  return InputError::none;
}
bool input_stats(const FrameInputs& in, ChannelStats out6[6]) {
  InputError err;
  if (!out6 || !valid_frame(in, &err)) return false;
  for (int ch = 0; ch < 6; ++ch) {
    out6[ch].min = std::numeric_limits<float>::infinity();
    out6[ch].max = -std::numeric_limits<float>::infinity();
    out6[ch].mean = 0;
  }
  for (std::uint32_t y = 0; y < in.height; ++y)
    for (std::uint32_t x = 0; x < in.width; ++x) {
      const float* c = in.color + y * in.color_stride + x * 3;
      const float* mo = in.motion + y * in.motion_stride + x * 2;
      float logical[6] = {c[0], c[1], c[2],
                          in.depth[y * in.depth_stride + x], mo[0], mo[1]};
      for (int ch = 0; ch < 6; ++ch) {
        if (!std::isfinite(logical[ch])) return false;
        out6[ch].min = std::min(out6[ch].min, logical[ch]);
        out6[ch].max = std::max(out6[ch].max, logical[ch]);
        out6[ch].mean += logical[ch];
      }
    }
  const double n = static_cast<double>(in.width) * in.height;
  for (int ch = 0; ch < 6; ++ch) out6[ch].mean /= n;
  return true;
}

float f16_to_f32_local(std::uint16_t h) noexcept {
  const std::uint32_t sign = (h >> 15) & 1, exp = (h >> 10) & 0x1f,
                      frac = h & 0x3ff;
  float v;
  if (exp == 0) v = std::ldexp(static_cast<float>(frac), -24);
  else if (exp == 31)
    v = frac ? std::numeric_limits<float>::quiet_NaN()
             : std::numeric_limits<float>::infinity();
  else v = std::ldexp(1.0f + frac / 1024.0f, static_cast<int>(exp) - 15);
  return sign ? -v : v;
}
std::uint16_t f32_to_f16_local(float f) noexcept {
  std::uint32_t bits;
  std::memcpy(&bits, &f, 4);
  const std::uint32_t sign = (bits >> 16) & 0x8000;
  int exp = static_cast<int>((bits >> 23) & 0xff) - 112;
  std::uint32_t frac = bits & 0x7fffff;
  if (exp >= 31) return static_cast<std::uint16_t>(sign | 0x7c00);
  if (exp <= 0) {
    if (exp < -10) return static_cast<std::uint16_t>(sign);
    frac |= 0x800000;
    const std::uint32_t shift = static_cast<std::uint32_t>(14 - exp);
    std::uint32_t half = frac >> shift;
    if ((frac >> (shift - 1)) & 1 && ((frac & ((1u << (shift - 1)) - 1)) ||
                                      (half & 1)))
      ++half;
    return static_cast<std::uint16_t>(sign | half);
  }
  if (frac & 0x1000 && ((frac & 0xfff) || (frac & 0x2000))) {
    frac += 0x2000;
    if (frac & 0x800000) { frac = 0; ++exp; }
  }
  return static_cast<std::uint16_t>(sign | (exp << 10) | (frac >> 13));
}
float e4m3_to_f32_local(std::uint8_t b) noexcept {
  const int sign = (b >> 7) & 1, exp = (b >> 3) & 0xf, frac = b & 7;
  float v;
  if (exp == 15 && frac == 7)
    return std::numeric_limits<float>::quiet_NaN();
  if (exp == 0) v = std::ldexp(static_cast<float>(frac), -9);
  else v = std::ldexp(1.0f + frac / 8.0f, exp - 7);
  return sign ? -v : v;
}
std::uint8_t f32_to_e4m3_local(float f) noexcept {
  if (std::isnan(f)) return 0x7f;
  const std::uint8_t sign = std::signbit(f) ? 0x80 : 0;
  const float a = std::fabs(f);
  if (a >= 448.0f) return sign | 0x7e;  // saturacao no maximo finito
  // Busca do representavel mais proximo (round-to-nearest-even via
  // desempate para mantissa par); simples e auditavel.
  std::uint8_t best = 0;
  float best_err = std::numeric_limits<float>::infinity();
  for (int code = 0; code <= 0x7e; ++code) {
    const float cand = e4m3_to_f32_local(static_cast<std::uint8_t>(code));
    const float err = std::fabs(cand - a);
    if (err < best_err ||
        (err == best_err && (code & 1) == 0 && (best & 1) == 1)) {
      best_err = err; best = static_cast<std::uint8_t>(code);
    }
  }
  return sign | best;
}
bool measure_quant_error(const float* x, std::size_t channels,
                         std::size_t per_channel, QuantScheme scheme,
                         QuantError* out) {
  if (!x || !out || channels == 0 || per_channel == 0 ||
      !finite_all(x, channels * per_channel))
    return false;
  double sig = 0, noise = 0, dot = 0, norm_x = 0, norm_q = 0, max_abs = 0;
  for (std::size_t ch = 0; ch < channels; ++ch) {
    const float* row = x + ch * per_channel;
    double scale = 1;
    if (scheme == QuantScheme::int8_per_channel) {
      float peak = 0;
      for (std::size_t i = 0; i < per_channel; ++i)
        peak = std::max(peak, std::fabs(row[i]));
      scale = peak > 0 ? peak / 127.0 : 1.0;
    }
    for (std::size_t i = 0; i < per_channel; ++i) {
      double deq;
      if (scheme == QuantScheme::keep_f16)
        deq = f16_to_f32_local(f32_to_f16_local(row[i]));
      else if (scheme == QuantScheme::e4m3)
        deq = e4m3_to_f32_local(f32_to_e4m3_local(row[i]));
      else {
        long q = std::lround(row[i] / scale);
        q = std::max(-127L, std::min(127L, q));
        deq = q * scale;
      }
      const double e = row[i] - deq;
      max_abs = std::max(max_abs, std::fabs(e));
      sig += static_cast<double>(row[i]) * row[i];
      noise += e * e;
      dot += row[i] * deq;
      norm_x += static_cast<double>(row[i]) * row[i];
      norm_q += deq * deq;
    }
  }
  const std::size_t n = channels * per_channel;
  out->count = n;
  out->max_abs = max_abs;
  out->rmse = std::sqrt(noise / static_cast<double>(n));
  out->snr_db = noise > 0 ? 10.0 * std::log10(sig / noise)
                          : std::numeric_limits<double>::infinity();
  out->cosine = (norm_x > 0 && norm_q > 0)
                    ? dot / std::sqrt(norm_x * norm_q) : 1.0;
  return true;
}
QuantScheme recommend_scheme(const QuantError& measured,
                             QuantScheme candidate, double min_snr_db) {
  if (candidate == QuantScheme::keep_f16 || measured.count == 0 ||
      !(measured.snr_db >= min_snr_db))
    return QuantScheme::keep_f16;
  return candidate;
}
}  // namespace pne::gcn8::host::dlszika
