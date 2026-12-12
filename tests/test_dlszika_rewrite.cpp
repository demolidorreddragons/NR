// Testes DLSZIKA frente 2/3/5. TODOS os dados sao fixtures
// SINTETICAS rotuladas (LCG deterministico): nenhum peso real.
#include "dlszika_rewrite.h"
#include <cmath>
#include <cstdio>
#include <vector>
using namespace pne::gcn8::host::dlszika;
static int failures = 0;
#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) {                                                      \
      std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);        \
      ++failures;                                                       \
    }                                                                   \
  } while (0)
// Fixture sintetica rotulada: LCG -> [-1,1).
static std::vector<float> synthetic(std::size_t n, std::uint32_t seed,
                                    float amp = 1.0f) {
  std::vector<float> v(n);
  std::uint32_t s = seed;
  for (auto& e : v) {
    s = s * 1664525u + 1013904223u;
    e = ((s >> 8) / 8388608.0f - 1.0f) * amp;
  }
  return v;
}
int main() {
  // Grafo provado: 106 = 1+64+16+16+8+1; reescrita so Attn+LN = 24.
  std::vector<BlockKind> kinds;
  kinds.push_back(BlockKind::input);
  for (int i = 0; i < 64; ++i) kinds.push_back(BlockKind::conv);
  for (int i = 0; i < 16; ++i) kinds.push_back(BlockKind::attention);
  for (int i = 0; i < 16; ++i) kinds.push_back(BlockKind::linear);
  for (int i = 0; i < 8; ++i) kinds.push_back(BlockKind::layer_norm);
  kinds.push_back(BlockKind::output);
  auto sum = summarize_rewrites(kinds);
  CHECK(sum.matches_proven_graph && sum.rewritten_blocks == 24 &&
        sum.native_blocks == 82);
  kinds[3] = BlockKind::unknown;
  CHECK(!summarize_rewrites(kinds).matches_proven_graph);
  CHECK(rewrite_plan(BlockKind::attention).size() == 6);
  CHECK(rewrite_plan(BlockKind::layer_norm).size() == 3);
  CHECK(rewrite_plan(BlockKind::conv).empty());

  // LayerNorm vs referencia ingenua f64 (formula identica).
  {
    auto x = synthetic(257, 7, 3.0f), g = synthetic(257, 8, 0.5f),
         b = synthetic(257, 9, 0.25f);
    for (auto& e : g) e += 1.0f;
    std::vector<float> y(257);
    CHECK(layer_norm_rewrite(x.data(), g.data(), b.data(), 257, 1e-5f,
                             y.data()));
    double mean = 0, var = 0;
    for (float e : x) mean += e;
    mean /= 257;
    for (float e : x) var += (e - mean) * (e - mean);
    var /= 257;
    double max_err = 0;
    for (int i = 0; i < 257; ++i) {
      double ref = (x[i] - mean) / std::sqrt(var + 1e-5) * g[i] + b[i];
      max_err = std::max(max_err, std::fabs(ref - y[i]));
    }
    std::printf("layernorm max_err=%.3g\n", max_err);
    CHECK(max_err < 1e-5);
    std::vector<float> bad = x; bad[0] = NAN;
    CHECK(!layer_norm_rewrite(bad.data(), nullptr, nullptr, 257, 1e-5f,
                              y.data()));
  }
  // Attention online-softmax (tiles) vs ingenuo f64 com matriz cheia.
  for (std::size_t tile : {1u, 5u, 64u}) {
    const std::size_t seq = 37, d = 16;
    auto q = synthetic(seq * d, 11), k = synthetic(seq * d, 12),
         v = synthetic(seq * d, 13);
    std::vector<float> out(seq * d);
    const float scale = 0.25f;
    CHECK(attention_rewrite(q.data(), k.data(), v.data(), seq, d, scale,
                            tile, out.data()));
    double max_err = 0;
    for (std::size_t i = 0; i < seq; ++i) {
      std::vector<double> p(seq);
      double mx = -1e300, l = 0;
      for (std::size_t j = 0; j < seq; ++j) {
        double dot = 0;
        for (std::size_t e = 0; e < d; ++e) dot += (double)q[i*d+e]*k[j*d+e];
        p[j] = dot * scale; mx = std::max(mx, p[j]);
      }
      for (auto& e : p) { e = std::exp(e - mx); l += e; }
      for (std::size_t e = 0; e < d; ++e) {
        double ref = 0;
        for (std::size_t j = 0; j < seq; ++j) ref += p[j] / l * v[j*d+e];
        max_err = std::max(max_err, std::fabs(ref - out[i*d+e]));
      }
    }
    std::printf("attention tile=%zu max_err=%.3g\n", tile, max_err);
    CHECK(max_err < 1e-5);
  }
  // Entradas: layout nao declarado recusa; declarado empacota NCHW.
  {
    const std::size_t px = (std::size_t)kInputWidth * kInputHeight;
    std::vector<float> color(px * 3, 0.5f), depth(px, 0.25f),
        motion(px * 2, 0.0f);
    color[0] = 1.0f; color[1] = 0.0f; color[2] = 0.5f;
    motion[0] = 192.0f; motion[1] = -108.0f;
    FrameInputs in;
    in.color = color.data(); in.depth = depth.data();
    in.motion = motion.data();
    in.color_stride = kInputWidth * 3; in.depth_stride = kInputWidth;
    in.motion_stride = kInputWidth * 2;
    in.width = kInputWidth; in.height = kInputHeight;
    std::vector<std::uint16_t> packed(px * 6);
    CHECK(pack_inputs(in, InputLayout{}, packed.data()) ==
          InputError::layout_undeclared);
    InputLayout layout{ChannelOrder::color_depth_motion,
                       ColorRange::signed_unit,
                       MotionUnits::normalized_by_size};
    CHECK(pack_inputs(in, layout, packed.data()) == InputError::none);
    CHECK(f16_to_f32_local(packed[0]) == 1.0f);            // R: 1->[1]
    CHECK(f16_to_f32_local(packed[px]) == -1.0f);          // G: 0->[-1]
    CHECK(f16_to_f32_local(packed[3 * px]) == 0.25f);      // depth
    CHECK(std::fabs(f16_to_f32_local(packed[4 * px]) - 0.1f) < 1e-3);
    CHECK(std::fabs(f16_to_f32_local(packed[5 * px]) + 0.1f) < 1e-3);
    FrameInputs wrong = in; wrong.width = 1280;
    CHECK(pack_inputs(wrong, layout, packed.data()) ==
          InputError::bad_dimensions);
    color[3] = 2.0f;  // fora de [0,1]: erro, nao clamp silencioso
    CHECK(pack_inputs(in, layout, packed.data()) ==
          InputError::out_of_range);
    color[3] = 0.5f;
    ChannelStats st[6];
    CHECK(input_stats(in, st) && st[3].min == 0.25f && st[3].max == 0.25f);
  }
  // Quantizacao: erro MEDIDO em fixtures sinteticas rotuladas.
  {
    // Sintetico A: uniforme por canal; B: com outlier (pior caso int8).
    auto a = synthetic(8 * 1024, 21, 0.5f);
    auto b = a; b[0] = 50.0f;
    for (auto* fx : {&a, &b}) {
      for (auto scheme : {QuantScheme::keep_f16,
                          QuantScheme::int8_per_channel,
                          QuantScheme::e4m3}) {
        QuantError e;
        CHECK(measure_quant_error(fx->data(), 8, 1024, scheme, &e));
        std::printf("quant synthetic%s scheme=%d max=%.3g rmse=%.3g "
                    "snr=%.2fdB cos=%.6f\n",
                    fx == &b ? "_outlier" : "", (int)scheme, e.max_abs,
                    e.rmse, e.snr_db, e.cosine);
        CHECK(e.count == 8192 && e.cosine > 0.99);
      }
    }
    QuantError ea, eb;
    CHECK(measure_quant_error(a.data(), 8, 1024,
                              QuantScheme::int8_per_channel, &ea));
    CHECK(measure_quant_error(b.data(), 8, 1024,
                              QuantScheme::int8_per_channel, &eb));
    // Outlier degrada SNR int8 de verdade (medido, nao afirmado).
    CHECK(eb.snr_db < ea.snr_db);
    // Limite teorico int8: max_err <= scale/2 (+eps de arredondamento).
    CHECK(ea.max_abs <= 0.5 / 127.0 + 1e-6);
    // Recomendacao fail-closed: limiar alto mantem f16.
    CHECK(recommend_scheme(ea, QuantScheme::int8_per_channel, 30.0) ==
          QuantScheme::int8_per_channel);
    CHECK(recommend_scheme(ea, QuantScheme::int8_per_channel, 90.0) ==
          QuantScheme::keep_f16);
    CHECK(recommend_scheme(QuantError{}, QuantScheme::e4m3, 0.0) ==
          QuantScheme::keep_f16);
  }
  // Conversoes: valores conhecidos.
  CHECK(f16_to_f32_local(0x3c00) == 1.0f);
  CHECK(f32_to_f16_local(1.0f) == 0x3c00);
  CHECK(f32_to_f16_local(-2.0f) == 0xc000);
  CHECK(e4m3_to_f32_local(0x38) == 1.0f);
  CHECK(f32_to_e4m3_local(1.0f) == 0x38);
  CHECK(e4m3_to_f32_local(f32_to_e4m3_local(448.0f)) == 448.0f);
  std::printf(failures ? "FAILED %d\n" : "ALL OK\n", failures);
  return failures ? 1 : 0;
}
