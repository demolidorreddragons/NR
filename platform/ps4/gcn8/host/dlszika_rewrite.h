#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
// DLSZIKA frente 2/3/5 (2026-12-12): reescrita de operacoes sem
// primitiva direta no Jaguar/GCN, desenho das entradas
// cor+profundidade+movimento e quantizacao com erro medido.
//
// Base evidenciada (discovery + PR #151, grafo provado): 106 blocos,
// topo 0..105, Input1/Conv64/Attention16/Linear16/LayerNorm8/Output1,
// entrada 1920x1080 (cor/profundidade/movimento), saida 3840x2160,
// 157 tensores f16 NCHW. Este modulo NAO duplica o loader/kernels de
// referencia do #151 (ceded_neural.*) e NAO liga dispatch: attrs dos
// blocos seguem vazios, entao ordem de canais, normalizacao, shapes
// de ativacao e ordem interna dos pesos continuam nao declarados.
// Tudo que depende disso e parametro explicito do chamador e
// fail-closed quando nao declarado. Nenhum peso real aqui: os testes
// usam apenas fixtures sinteticas rotuladas.
namespace pne::gcn8::host::dlszika {

// ---- Grafo provado (constantes conferiveis, nao semantica nova) ----
inline constexpr std::uint32_t kGraphBlocks = 106;
inline constexpr std::uint32_t kGraphConv = 64;
inline constexpr std::uint32_t kGraphAttention = 16;
inline constexpr std::uint32_t kGraphLinear = 16;
inline constexpr std::uint32_t kGraphLayerNorm = 8;
inline constexpr std::uint32_t kGraphInput = 1;
inline constexpr std::uint32_t kGraphOutput = 1;
inline constexpr std::uint32_t kGraphTensors = 157;
inline constexpr std::uint32_t kInputWidth = 1920;
inline constexpr std::uint32_t kInputHeight = 1080;
inline constexpr std::uint32_t kOutputWidth = 3840;
inline constexpr std::uint32_t kOutputHeight = 2160;

// ---- 2) Reescrita Attention/LayerNorm em primitivas Jaguar/GCN ----
// Primitivas que o alvo executa direto: GEMM f16/f32 (GCN), reducao
// em arvore (wave/LDS), elementwise, exp/rsqrt (SFU), transposicao
// via LDS. Attention e LayerNorm nao tem primitiva unica: sao
// decompostas abaixo sem simplificar a matematica (mesmas formulas;
// unicas diferencas numericas sao ordem de reducao e as identidades
// exatas de max-subtraction / online-softmax, provadas nos testes
// contra referencia ingenua em f64).
enum class Primitive : std::uint8_t {
  gemm,            // C = A*B (+transposicao logica de B)
  row_max,         // reducao max por linha
  row_sum,         // reducao soma por linha (arvore)
  exp_elementwise, // SFU exp
  scale_rows,      // multiplicacao por escalar por linha
  mean_var,        // media e variancia (1/N) por linha, arvore
  rsqrt,           // SFU rsqrt(var+eps)
  affine_rows,     // (x-mean)*inv_std*gamma+beta
};
struct RewriteStep {
  Primitive primitive;
  const char* math;  // formula exata do passo
};
// Plano de reescrita por tipo de bloco do grafo provado. Conv/Linear/
// Input/Output sao nativos (plano vazio = sem reescrita necessaria).
enum class BlockKind : std::uint8_t {
  input, conv, attention, linear, layer_norm, output, unknown
};
std::vector<RewriteStep> rewrite_plan(BlockKind);
// Conta blocos que exigem reescrita; fail-closed se o total nao for
// o grafo provado (106) ou houver kind desconhecido.
struct RewriteSummary {
  std::uint32_t native_blocks = 0;
  std::uint32_t rewritten_blocks = 0;  // attention + layer_norm
  bool matches_proven_graph = false;
};
RewriteSummary summarize_rewrites(const std::vector<BlockKind>& kinds);

// LayerNorm exato: y = (x-mean)/sqrt(var+eps)*gamma+beta, var com
// 1/N (biased, definicao padrao). Reducao em arvore pareada
// (deterministica, espelha wave/LDS do GCN; nao bit-identica a soma
// sequencial). gamma/beta podem ser nullptr (=1/=0). Retorna false
// em argumento invalido ou valor nao finito; nao escreve parcial.
bool layer_norm_rewrite(const float* x, const float* gamma,
                        const float* beta, std::size_t n, float eps,
                        float* y);
// Attention exato com online-softmax em tiles de chave: nunca
// materializa a matriz seq x seq (memoria GCN), resultado igual ao
// softmax(QK^T*scale)V ingenuo a menos de ordem de reducao.
// Q,K,V: [seq][d] row-major; out: [seq][d]. scale e do chamador
// (tipicamente 1/sqrt(d), mas o grafo nao declara: nao inventamos).
// Sem mascara causal/declarada: se o bloco real tiver mascara, ela
// entra como parametro futuro, nao como suposicao aqui.
bool attention_rewrite(const float* q, const float* k, const float* v,
                       std::size_t seq, std::size_t d, float scale,
                       std::size_t key_tile, float* out);

// ---- 3) Entradas cor + profundidade + movimento ----
// Desenho ligado ao grafo: um tensor de entrada f16 NCHW
// [1][6][1080][1920] (3 cor + 1 profundidade + 2 movimento) e a
// unica forma compativel com "inputs color/depth/motion 1080p +
// tensores f16 NCHW" evidenciados. MAS ordem dos canais e
// normalizacao nao estao declaradas (attrs vazios): o layout e
// parametro obrigatorio e pack_inputs recusa layout nao declarado.
enum class ChannelOrder : std::uint8_t {
  undeclared,       // fail-closed
  color_depth_motion,  // R,G,B,depth,mvx,mvy
  color_motion_depth,  // R,G,B,mvx,mvy,depth
};
enum class ColorRange : std::uint8_t {
  undeclared, unit,        // [0,1] passthrough
  signed_unit,             // [0,1] -> [-1,1]
};
enum class MotionUnits : std::uint8_t {
  undeclared, pixels,        // passthrough
  normalized_by_size,        // mvx/width, mvy/height
};
// Profundidade: somente passthrough. Converter linear<->inversa
// exige near/far declarados, que nao existem na evidencia.
struct InputLayout {
  ChannelOrder order = ChannelOrder::undeclared;
  ColorRange color = ColorRange::undeclared;
  MotionUnits motion = MotionUnits::undeclared;
  bool declared() const noexcept {
    return order != ChannelOrder::undeclared &&
           color != ColorRange::undeclared &&
           motion != MotionUnits::undeclared;
  }
};
struct FrameInputs {
  const float* color = nullptr;   // HWC, 3 canais, stride em floats
  const float* depth = nullptr;   // HW, 1 canal
  const float* motion = nullptr;  // HWC, 2 canais (mvx,mvy)
  std::size_t color_stride = 0, depth_stride = 0, motion_stride = 0;
  std::uint32_t width = 0, height = 0;
  std::uint64_t frame_index = 0;
  bool history_valid = false;  // 1o frame / corte de cena: sem historico
};
enum class InputError : std::uint8_t {
  none, null_argument, layout_undeclared, bad_dimensions,
  bad_stride, non_finite, out_of_range
};
const char* input_error_string(InputError) noexcept;
// Valida e empacota em NCHW f16 [6][H][W]. Exige exatamente
// 1920x1080 (entrada provada do grafo). Cor fora de [0,1] e erro
// (nao clamp silencioso: clamp esconderia fonte errada).
InputError pack_inputs(const FrameInputs& in, const InputLayout& layout,
                       std::uint16_t* out_nchw_f16);
// Estatisticas por canal para conferencia em log (sem payload).
struct ChannelStats { float min = 0, max = 0; double mean = 0; };
bool input_stats(const FrameInputs& in, ChannelStats out6[6]);

// ---- 5) Quantizacao com erro medido (sem inventar peso) ----
// Quantizador generico sobre dados do chamador; nenhum peso real
// neste repo. Testes usam fixtures sinteticas rotuladas e medem o
// erro de verdade. Esquemas candidatos para pesos f16 no GCN:
// int8 simetrico por canal (dequant = q*scale) e E4M3 (SFU-friendly,
// faixa dinamica). A escolha exige SNR medido >= limiar do chamador;
// sem limiar declarado, mantem f16 (fail-closed, nao otimiza no escuro).
enum class QuantScheme : std::uint8_t { keep_f16, int8_per_channel, e4m3 };
struct QuantError {
  double max_abs = 0, rmse = 0, snr_db = 0, cosine = 0;
  std::size_t count = 0;
};
// Mede erro de um esquema sobre `x` [channels][per_channel] sem
// reter os dados quantizados (streaming por canal).
bool measure_quant_error(const float* x, std::size_t channels,
                         std::size_t per_channel, QuantScheme scheme,
                         QuantError* out);
// Recomenda esquema somente com erro medido: devolve keep_f16 se o
// SNR medido ficar abaixo de min_snr_db (parametro do chamador).
QuantScheme recommend_scheme(const QuantError& measured,
                             QuantScheme candidate, double min_snr_db);
// Conversoes f16/E4M3 locais (sem depender de ceded_neural, que a
// frente do grafo esta alterando no PR #151).
float f16_to_f32_local(std::uint16_t) noexcept;
std::uint16_t f32_to_f16_local(float) noexcept;
float e4m3_to_f32_local(std::uint8_t) noexcept;
std::uint8_t f32_to_e4m3_local(float) noexcept;
}  // namespace pne::gcn8::host::dlszika
