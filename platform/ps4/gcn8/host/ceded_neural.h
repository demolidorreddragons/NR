#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>
// DLSZIKA — neural cedido por Deniz, rota sem NVIDIA (alvo PS4 Pro).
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
inline constexpr std::uint64_t kCededBlockCount = 67;
inline constexpr std::uint64_t kCededTensorCount = 157;
inline constexpr std::uint64_t kCededWeightsBytes = 147695410ull;
inline constexpr const char* kCededWeightsSha256 =
    "836f445d06ecd2e59bb9f17b84b91c143396fd76ccda1c9dc7fe81d5edd548f4";
struct CededTensor {
  std::string name;
  std::uint64_t block_id = 0;
  std::string dtype;
  std::string layout;
  std::vector<std::uint64_t> shape;
  std::uint64_t offset = 0;
  std::uint64_t size = 0;
  bool is_input = false, is_intermediate = false;
  bool is_output = false, is_weight = false;
};
struct CededBlock {
  std::uint64_t id = 0;
  // Visoes tipadas dos campos declarados, quando presentes;
  // vazias quando o manifesto nao os declara.
  std::string op;  // "op" ou "type", o que estiver declarado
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
};
enum class CededError : std::uint8_t {
  none, null_argument, unreadable, parse, unknown_field,
  profile_mismatch, invalid_block, invalid_graph, invalid_tensor,
  duplicate_tensor, slice_out_of_bounds, overlapping_weight,
  weights_mismatch
};
const char* ceded_error_string(CededError) noexcept;
// weights_path pode ser nullptr (so manifesto). require_ceded_profile
// exige 67 blocos / 157 tensores e, com weights, tamanho+SHA
// evidenciados; o weights_sha256 declarado tambem tem de conferir.
// Fail-closed: chaves top-level/de tensor fora do schema real,
// topo_order que nao e permutacao dos ids de bloco, tensor com
// block_id inexistente e flags inconsistentes sao recusados.
CededError load_ceded_model(const char* manifest_path,
                            const char* weights_path,
                            bool require_ceded_profile,
                            CededModel* out,
                            std::string* detail = nullptr);
enum class CededBlocker : std::uint32_t {
  none = 0, op_type_per_block = 1, graph_order = 2, activation = 4,
  pre_post_process = 8, weight_internal_order = 16,
  transition_scale_location = 32
};
// Ate a discovery emitir blocks[]/topo_order[] reais, nenhum destes
// esta provado; ver docs/DLSZIKA.md.
std::uint32_t ceded_semantics_blockers() noexcept;
bool ceded_semantics_complete() noexcept;  // false hoje, honesto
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
