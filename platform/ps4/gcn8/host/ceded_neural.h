#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
// DLSZIKA — neural cedido por Deniz, rota sem NVIDIA (alvo PS4 Pro).
// Manifesto real evidenciado por discovery 2026-12-12:
// models/test/manifest.json, 67 blocos, 157 tensores, float16,
// NCHW, total_size 147675136; weights.bin 147695410 bytes.
// Isto NAO e o export packed-v1 auditado (71/153) e nao o substitui.
// Loader valida container/semantica declarada; nao prova ordem do
// grafo, tipo de operacao por bloco, ativacao nem pre/pos-processo.
namespace pne::gcn8::host {
inline constexpr std::uint64_t kCededBlockCount=67;
inline constexpr std::uint64_t kCededTensorCount=157;
inline constexpr std::uint64_t kCededTotalSize=147675136ull;
inline constexpr std::uint64_t kCededWeightsBytes=147695410ull;
inline constexpr const char* kCededWeightsSha256="836f445d06ecd2e59bb9f17b84b91c143396fd76ccda1c9dc7fe81d5edd548f4";
struct CededTensor{std::string name;std::uint64_t block_id=0;std::string dtype;std::string layout;std::vector<std::uint64_t> shape;std::uint64_t offset=0;std::uint64_t size=0;bool is_input=false,is_intermediate=false,is_output=false,is_weight=false;};
struct CededModel{std::string model_name,version;std::uint64_t block_count=0,total_size=0,weights_bytes=0;std::vector<CededTensor> tensors;bool ceded_profile_verified=false;};
enum class CededError:std::uint8_t{none,null_argument,unreadable,parse,profile_mismatch,invalid_tensor,duplicate_tensor,slice_out_of_bounds,overlapping_weight,weights_mismatch};
const char* ceded_error_string(CededError) noexcept;
// weights_path pode ser nullptr (so manifesto). require_ceded_profile
// exige 67/157/total e, com weights, tamanho+SHA conhecidos.
CededError load_ceded_model(const char* manifest_path,const char* weights_path,bool require_ceded_profile,CededModel* out,std::string* detail=nullptr);
enum class CededBlocker:std::uint32_t{none=0,op_type_per_block=1,graph_order=2,activation=4,pre_post_process=8,weight_internal_order=16,transition_scale_location=32};
std::uint32_t ceded_semantics_blockers() noexcept;
bool ceded_semantics_complete() noexcept; // false hoje, honesto
// Transicao evidenciada (docs/REFERENCE_DUMP_ROUTE.md, grafo pinado):
// GEMM 2c->c f16, nearest 2x, +skip*scale FMA f16, publica E4M3,
// token-major NHWC. Layout de peso [c][2c] e parametro do chamador,
// nao afirmacao sobre ordem interna do registro cedido.
float f16_to_f32(std::uint16_t) noexcept;
std::uint16_t f32_to_f16(float) noexcept;
float e4m3_to_f32(std::uint8_t) noexcept;
std::uint8_t f32_to_e4m3(float) noexcept;
bool ceded_transition_reference(const std::uint16_t* in,const std::uint16_t* weight,const std::uint16_t* skip,std::uint16_t scale,std::uint32_t h,std::uint32_t w,std::uint32_t c,std::uint8_t* out_e4m3) noexcept;
struct CededTransitionCost{std::uint64_t macs=0,output_elements=0,weight_bytes=0;};
CededTransitionCost ceded_transition_cost(std::uint32_t h,std::uint32_t w,std::uint32_t c) noexcept;
}
