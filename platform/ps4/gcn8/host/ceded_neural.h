#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>
// DLSZIKA — neural cedido por Deniz, rota DLSZIKA (alvo PS4 Pro).
// Schema real evidenciado pela discovery 2026-12-12
// (reference-dump-discovery.json, models/test/manifest.json,
// 82095 bytes): chaves top-level blocks, max_dispatch_threads,
// max_intermediate_size, model_name, source_commit, tensors,
// topo_order, total_weights_size, version_major/minor/patch,
// weights_sha256. 157 tensores, cada um com block_id, dtype,
// is_input/is_intermediate/is_output/is_weight, layout, name,
// offset, shape, size; dtype float16, layout nchw evidenciados.
// weights.bin: 147695410 bytes, SHA-256 abaixo (evidenciado).
// O valor de total_weights_size NAO foi emitido pela discovery:
// ele e lido do manifesto e conferido contra weights.bin quando
// presente (<= bytes do arquivo; slices de peso dentro dele).
// Nenhum total e inventado aqui. Isto NAO e o export packed-v1
// auditado (71/153) e nao o substitui. O conteudo de blocks[] e
// topo_order[] ainda nao foi emitido: o loader preserva os campos
// declarados sem inventar semantica, e so prova o que valida.
namespace pne::gcn8::host {
inline constexpr std::uint64_t kCededBlockCount = 106;
inline constexpr std::uint64_t kCededTensorCount = 157;
inline constexpr std::uint64_t kCededWeightsBytes = 147695410ull;
inline constexpr const char* kCededWeightsSha256 =
    "836f445d06ecd2e59bb9f17b84b91c143396fd76ccda1c9dc7fe81d5edd548f4";
struct CededTensor {
  std::string name;
  std::int64_t block_id = 0;  // -1 inputs, 71 output, else weight owner
  std::string dtype;
  std::string layout;
  std::vector<std::uint64_t> shape;
  std::uint64_t offset = 0;
  std::uint64_t size = 0;
  bool is_input = false, is_intermediate = false;
  bool is_output = false, is_weight = false;
};
struct CededBlock {
  std::uint64_t id = 0;  // "block_id" declarado
  std::string name;
  std::string op;  // "op_type" declarado: Input/Conv/Attention/
                   // Linear/LayerNorm/Output no grafo real
  std::uint64_t attrs_count = 0;  // attrs reais: [] em 106/106
  std::vector<std::string> inputs;   // nomes ou ids como texto
  std::vector<std::string> outputs;  // nomes ou ids como texto
  // Todos os campos declarados, verbatim em JSON compacto
  // (chave -> valor), incluindo attrs desconhecidos.
  std::map<std::string, std::string> fields;
};
struct CededModel {
  std::string model_name;
  std::string source_commit;
  std::string weights_sha256;
  std::uint64_t version_major = 0, version_minor = 0, version_patch = 0;
  std::uint64_t total_weights_size = 0;
  std::uint64_t max_dispatch_threads = 0;
  std::uint64_t max_intermediate_size = 0;
  std::uint64_t weights_bytes = 0;  // 0 quando weights nao lido
  std::vector<CededBlock> blocks;
  std::vector<std::uint64_t> topo_order;
  std::vector<CededTensor> tensors;
  bool ceded_profile_verified = false;
  // Extent of declared weight slices (offset+size max). Real
  // graph: 147695434, 24 bytes past weights.bin (147695410):
  // slice coordinate layout is NOT proven, dispatch stays gated.
  std::uint64_t weight_stream_extent = 0;
  bool weight_slices_fit_file = false;
};
enum class CededError : std::uint8_t {
  none, null_argument, unreadable, parse, unknown_field,
  profile_mismatch, invalid_block, invalid_graph, invalid_tensor,
  duplicate_tensor, slice_out_of_bounds, overlapping_weight,
  weights_mismatch
};
const char* ceded_error_string(CededError) noexcept;
// weights_path pode ser nullptr (so manifesto). require_ceded_profile
// exige o grafo real provado 2026-12-12, nao so as contagens:
// 106 blocos (Input/Conv64/Attention16/Linear16/LayerNorm8/
// Output, attrs vazios, topo 0..105, no 104 "block70" ->
// output_block), 157 tensores (153 pesos reference+40 no
// framing medido, 3 entradas e 1 saida com shapes evidenciadas),
// DLSS-NR 310.8.3, source_commit 9d08f41, total_weights_size
// 147689898 e, com weights, tamanho+SHA evidenciados.
// Fail-closed: chaves top-level/de tensor fora do schema real,
// topo_order que nao e permutacao dos ids de bloco, tensor com
// block_id inexistente e flags inconsistentes sao recusados.
CededError load_ceded_model(const char* manifest_path,
                            const char* weights_path,
                            bool require_ceded_profile,
                            CededModel* out,
                            std::string* detail = nullptr);
enum class CededBlocker : std::uint32_t {
  none = 0, activation = 4, pre_post_process = 8,
  weight_internal_order = 16, transition_scale_location = 32,
  weight_slice_layout = 64, activation_shapes = 128
};
// Op por bloco e ordem do grafo PROVADOS pela discovery
// 2026-12-12 (106 blocos, topo 0..105). Restam os acima:
// attrs vazios, shapes de peso flat, sem shapes de ativacao
// entre blocos; ver docs/DLSZIKA.md.
std::uint32_t ceded_semantics_blockers() noexcept;
bool ceded_semantics_complete() noexcept;  // false hoje, honesto
// Exact dispatch blockers, derived only from the evidenced
// manifest/weights/framing (docs/DLSZIKA.md, 0.22 audit): the
// manifest proves topo order, op per block, IO shapes, weight
// identity and framing arithmetic, but declares no activation
// wiring/shapes (inputs/outputs name weight tensors; 157 =
// 153 weights + 3 inputs + 1 output, zero intermediates),
// attrs are empty in 106/106 blocks, weight shapes are flat
// [(reference+40)/2] with intra-segment order/dtype unproven,
// the +40 B/record position and gap contents are unproven
// (extent = file+24), pre/post-process is undeclared, and no
// boundary vectors are pinned. Wiring the CPU executor
// (dlszika_executor) to this graph would invent those
// semantics, so dispatch stays gated and app (PKG) generation
// is blocked by tools/dlszika_dispatch_gate.py, which reads
// this canonical list. Empty only when semantics complete.
std::vector<std::string> ceded_dispatch_blocker_names();
// Transicao evidenciada (docs/REFERENCE_DUMP_ROUTE.md, grafo pinado):
// GEMM 2c->c f16, nearest 2x, +skip*scale FMA f16, publica E4M3,
// token-major NHWC. Layout de peso [c][2c] e parametro do chamador,
// nao afirmacao sobre ordem interna do registro cedido.
float f16_to_f32(std::uint16_t) noexcept;
std::uint16_t f32_to_f16(float) noexcept;
float e4m3_to_f32(std::uint8_t) noexcept;
std::uint8_t f32_to_e4m3(float) noexcept;
bool ceded_transition_reference(const std::uint16_t* in,
                                const std::uint16_t* weight,
                                const std::uint16_t* skip,
                                std::uint16_t scale, std::uint32_t h,
                                std::uint32_t w, std::uint32_t c,
                                std::uint8_t* out_e4m3) noexcept;
struct CededTransitionCost {
  std::uint64_t macs = 0, output_elements = 0, weight_bytes = 0;
};
CededTransitionCost ceded_transition_cost(std::uint32_t h,
                                          std::uint32_t w,
                                          std::uint32_t c) noexcept;
}  // namespace pne::gcn8::host

namespace pne::gcn8::host {
// CPU reference kernels for the declared ops. Parameterized by
// the caller: the ceded graph declares op names but no attrs,
// kernel shapes or activation wiring, so these prove kernel
// math only, never that a given block runs this exact form.
bool ceded_linear_reference(const float* in, const float* weight,
                            const float* bias, std::uint32_t rows,
                            std::uint32_t in_c, std::uint32_t out_c,
                            float* out) noexcept;
bool ceded_layernorm_reference(const float* in, const float* gamma,
                               const float* beta, std::uint32_t rows,
                               std::uint32_t c, float eps,
                               float* out) noexcept;
// Single-head scaled dot-product attention, row-major [seq][c].
// Scale is a required caller parameter: attrs are empty in the
// ceded graph, so no 1/sqrt(c) (or any) default is invented here.
bool ceded_attention_reference(const float* q, const float* k,
                               const float* v, std::uint32_t seq,
                               std::uint32_t c, float scale,
                               float* out) noexcept;
// Conv2d NCHW, weight [out_c][in_c][kh][kw], stride/pad explicit.
bool ceded_conv2d_reference(const float* in, const float* weight,
                            const float* bias, std::uint32_t in_c,
                            std::uint32_t h, std::uint32_t w,
                            std::uint32_t out_c, std::uint32_t kh,
                            std::uint32_t kw, std::uint32_t stride,
                            std::uint32_t pad, float* out) noexcept;
struct CededGraphPlan {
  std::uint64_t blocks = 0, conv = 0, attention = 0, linear = 0;
  std::uint64_t layernorm = 0, input = 0, output = 0;
  bool dispatch_allowed = false;  // gated until blockers clear
};
// Walk topo_order, count declared ops, fail on unknown op.
// This is the PS4 dispatch plan shape; dispatch_allowed stays
// false while ceded_semantics_blockers() != 0.
bool ceded_graph_plan(const CededModel& model, CededGraphPlan* out) noexcept;
// Wiring derivado SO do provado (discovery 2026-12-12): ordem
// topo, op por bloco e nomes inputs/outputs resolvem para os
// tensores declarados (153 pesos + 3 entradas + 1 saida; a
// unica referencia nao-tensor e a entrada "block70" do
// output_block). Wiring de ATIVACAO entre blocos nao e
// declarado: cada bloco lista os proprios pesos, nao a
// ativacao anterior. Por isso cada no carrega blockers
// exatos por op e dispatch segue gated.
enum class CededWiringBlocker : std::uint32_t {
  none = 0, attrs_empty = 1, activation_shape = 2,
  activation_source = 4, kernel_geometry = 8,
  weight_internal_order = 16, pre_post_process = 32,
  unresolved_reference = 64
};
struct CededWiringNode {
  std::uint64_t block_id = 0;
  std::string op;
  std::vector<std::size_t> weight_tensors;  // indices em tensors
  std::uint64_t weight_bytes = 0;
  std::uint32_t blockers = 0;
};
struct CededWiring {
  std::vector<CededWiringNode> nodes;  // em topo_order
  std::uint64_t resolved_refs = 0, unresolved_refs = 0;
  std::uint64_t weight_refs = 0, input_refs = 0, output_refs = 0;
  // References naming a declared block (real graph: the single
  // "block70" input of output_block) resolve as activation
  // edges, not as unresolved tensor references.
  std::uint64_t block_refs = 0;
  bool dispatch_allowed = false;
};
bool ceded_wiring_plan(const CededModel& model, CededWiring* out) noexcept;
// Linha de log estavel pro klog/teste, ex.:
// dlszika_wiring blocks=106 resolved=311 unresolved=0
// weight_refs=153 block_refs=1 dispatch=0
std::string ceded_wiring_log_line(const CededWiring& wiring);

// ---- Derivacao de layout de registro (2026-12-13) ----
// Evidencia encadeada, sem semantica inventada:
//  * o manifesto cedido declara source_commit 9d08f41, o mesmo
//    grafo de referencia pinado cujas formulas de layout casam
//    nome+tamanho dos 153 registros packed
//    (docs/DLSSNR_310_8_3_LAYOUT_AUDIT.md, 153/153);
//  * aritmetica dos totais evidenciados: total_weights_size
//    147689898 - payload packed 147683778 = 6120 = 153*40, e
//    weights.bin 147695410 - total = 5512;
//  * as formulas de tamanho ja no repo (packed_model_loader)
//    nomeiam os offsets internos (ffn_skip, qkv, relative,
//    scale, projection, attention_skip, transition_scale).
// Logo cada registro se particiona em segmentos nomeados em
// coordenadas de REFERENCIA (packed), com soma exata do tamanho
// de referencia. O que isso NAO prova: onde ficam os 40 bytes
// por registro no container cedido (prefixo/sufixo/intercalado),
// a ordem interna dentro de cada segmento, nem o dtype por
// segmento -- embora os tamanhos fatorem exatos como contagens
// de elementos de matriz a 1 byte/elemento (qkv=3c*c,
// projection=c*c, transition=2c*c) e vetores a 2 bytes/elemento
// (ffn_skip/attention_skip/transition_scale = c*2), o que a
// leitura f16 uniforme nao fatora (qkv daria 1.5c*c elementos).
// Dispatch segue gated; blockers refinados abaixo.
struct CededSegment {
  std::string name;
  std::uint64_t offset = 0;  // coordenadas de referencia
  std::uint64_t size = 0;
};
struct CededRecordLayout {
  std::string tensor_name;
  std::int64_t owner = -1;   // N em block<N>.layer<L>.<param>
  std::int64_t layer = -1;   // L
  std::string param;         // "layer" ou "blend_scale"
  std::uint64_t reference_size = 0;
  std::uint32_t channels = 0;  // grupo c do dono, 0 se nao se aplica
  bool transition = false;     // donos 48/56/62/66
  bool downsample = false;     // donos 4/8/14/22
  // Particao contigua e exata de [0, reference_size).
  std::vector<CededSegment> segments;
};
// false para nome fora dos 153 registros de referencia.
bool ceded_record_layout(const std::string& tensor_name,
                         CededRecordLayout* out);
// Segmento nomeado do layout, ou nullptr.
const CededSegment* ceded_find_segment(const CededRecordLayout& layout,
                                       const char* name) noexcept;
enum class CededDerivedBlocker : std::uint32_t {
  none = 0,
  // Posicao dos 40 B/registro no container cedido nao provada.
  record_header_position = 1,
  // Ordem/dtype dentro de cada segmento nao provados por payload.
  segment_internal_order = 2,
  // Fonte de ativacao entre nos nao declarada (so topo + nomes).
  activation_wiring = 4,
  // Funcao de ativacao/attrs nao declarados (attrs vazios).
  activation_function = 8,
  // Pre/pos-processamento nao declarado (blend_scale existe:
  // block70.layer0.blend_scale, 2 B = 1 f16; uso nao provado).
  pre_post_process = 16,
  // Dims espaciais por bloco nao declaradas (so entrada/saida).
  spatial_dims = 32
};
struct CededDerivation {
  std::uint64_t weight_tensors = 0;
  std::uint64_t reference_matched = 0;  // nome nos 153 de referencia
  std::uint64_t delta_zero = 0;         // size == referencia
  std::uint64_t delta_plus40 = 0;       // size == referencia + 40
  std::uint64_t delta_other = 0;
  std::uint64_t owner_mismatch = 0;  // block_id != N do nome
  std::uint64_t transition_records = 0;
  std::uint64_t blend_scale_records = 0;
  // Analise dos slices declarados (offsets do manifesto):
  std::uint64_t first_offset = 0;
  std::uint64_t slice_gaps = 0;   // gaps > 0 entre slices ordenados
  std::uint64_t max_gap = 0;
  bool slices_contiguous = false;  // sem gaps (ordem por offset)
  // Referencias inputs/outputs que nao sao tensor mas casam nome
  // de bloco declarado (ex.: "block70" do output_block, se o no
  // tiver esse nome): aresta de ativacao derivada, nao chute.
  std::uint64_t block_refs_resolved = 0;
  std::uint64_t unresolved_refs = 0;
  // Container framing, measured on the real manifest
  // (discovery 2026-12-12): weight slices in lexicographic
  // name order, first offset 67, and every inter-slice gap
  // exactly 16 + len(next tensor name) (152/152). That proves
  // the framing arithmetic only: gap contents, the position
  // of the +40 bytes inside each slice, and why the declared
  // extent ends 24 bytes past weights.bin stay unproven.
  bool lexicographic_order = false;
  std::uint64_t framing_gap_matches = 0;
  std::uint64_t framing_gaps_total = 0;
  std::uint64_t stream_extent = 0;
  // stream_extent - weights_bytes when weights were read
  // (real pair: +24); extent_minus_file_valid=false otherwise.
  std::int64_t extent_minus_file = 0;
  bool extent_minus_file_valid = false;
  std::uint32_t blockers = 0;
  bool dispatch_allowed = false;
};
bool ceded_derive(const CededModel& model, CededDerivation* out) noexcept;
// Linha de log estavel, ex.:
// dlszika_derive weights=153 ref=153 plus40=153 other=0
// contiguous=0 first_offset=67 framing=152/152 lex=1
// block_refs=1 unresolved=0 dispatch=0
std::string ceded_derivation_log_line(const CededDerivation& d);
// Transicao com scale POR CANAL: o segmento transition_scale tem
// c*2 bytes = c elementos f16, nao um escalar. Mesma matematica
// de ceded_transition_reference com scale[oc] no lugar do escalar;
// com todos os scales iguais, resultado identico (teste).
bool ceded_transition_reference_per_channel(
    const std::uint16_t* in, const std::uint16_t* weight,
    const std::uint16_t* skip, const std::uint16_t* scale_c,
    std::uint32_t h, std::uint32_t w, std::uint32_t c,
    std::uint8_t* out_e4m3) noexcept;
// Transition-stage geometry conditional on the pinned graph
// (source_commit 9d08f41; docs/REFERENCE_DUMP_ROUTE.md):
// Geometry::fromValid levels plus decoder stages 48/56/62/66
// with skip sources 22/14/8/4. This fixes spatial dims for
// the four transitions only; every other block's spatial
// dims and all activation wiring stay undeclared, so the
// spatial_dims blocker and dispatch gate remain.
struct CededTransitionStage {
  std::uint32_t block = 0, channels = 0, skip_source_block = 0;
  std::uint32_t in_w = 0, in_h = 0, out_w = 0, out_h = 0;
};
struct CededTransitionGeometry {
  std::uint32_t field_w = 0, field_h = 0;
  CededTransitionStage stages[4];
};
// false for sizes the pinned geometry itself refuses.
bool ceded_transition_geometry(std::uint32_t valid_w,
                               std::uint32_t valid_h,
                               CededTransitionGeometry* out) noexcept;
}  // namespace pne::gcn8::host
