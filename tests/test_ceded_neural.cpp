#include "ceded_neural.h"

#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using namespace pne::gcn8::host;
static int checks = 0;
#define CHECK(c)                                        \
  do {                                                  \
    checks++;                                           \
    if (!(c)) {                                         \
      printf("FAIL %d %s\n", __LINE__, #c);             \
      assert(c);                                        \
    }                                                   \
  } while (0)

namespace {
// Synthetic fixture in the REAL evidenced schema (discovery
// 2026-12-12): the 12 top-level keys and the 11 tensor keys.
// It is not the ceded manifest; block contents are invented
// here only to prove parsing/validation mechanics.
std::string manifest(const std::string& blocks,
                     const std::string& topo,
                     const std::string& tensors,
                     std::uint64_t total_weights_size = 16,
                     const std::string& sha =
                         "[12297829382473034410,12297829382473034410,"
                         "12297829382473034410,12297829382473034410]",
                     const std::string& extra_top = "") {
  return "{\"blocks\":" + blocks +
         ",\"max_dispatch_threads\":256"
         ",\"max_intermediate_size\":4096"
         ",\"model_name\":\"synthetic\""
         ",\"source_commit\":\"deadbeef\""
         ",\"tensors\":" +
         tensors + ",\"topo_order\":" + topo +
         ",\"total_weights_size\":" +
         std::to_string(total_weights_size) +
         ",\"version_major\":1,\"version_minor\":2,\"version_patch\":3"
         ",\"weights_sha256\":" + sha + extra_top + "}";
}
const char* kBlocks =
    "[{\"id\":0,\"op\":\"conv\",\"inputs\":[\"in\"],"
    "\"outputs\":[\"a0\"],\"attrs\":{\"stride\":1,\"act\":\"gelu\"}},"
    "{\"id\":5,\"type\":\"transition\",\"inputs\":[0],"
    "\"outputs\":[\"out\"]}]";
const char* kTensors =
    "[{\"block_id\":0,\"dtype\":\"float16\",\"is_input\":false,"
    "\"is_intermediate\":false,\"is_output\":false,\"is_weight\":true,"
    "\"layout\":\"nchw\",\"name\":\"w0\",\"offset\":0,"
    "\"shape\":[2,2],\"size\":8},"
    "{\"block_id\":5,\"dtype\":\"float16\",\"is_input\":true,"
    "\"is_intermediate\":true,\"is_output\":false,\"is_weight\":false,"
    "\"layout\":\"nchw\",\"name\":\"a0\",\"offset\":0,"
    "\"shape\":[1,4,2,2],\"size\":32}]";
}  // namespace

int main() {
  auto dir = std::filesystem::temp_directory_path() / "pne_ceded_test";
  std::filesystem::create_directories(dir);
  auto mp = dir / "manifest.json";
  auto wp = dir / "weights.bin";
  auto write_manifest = [&](const std::string& text) {
    std::ofstream f(mp);
    f << text;
  };
  {  // weights file larger than total_weights_size (header/padding)
    std::ofstream f(wp, std::ios::binary);
    char b[64] = {};
    f.write(b, 64);
  }
  CededModel m;
  std::string d;
  auto load = [&](bool profile) {
    return load_ceded_model(mp.string().c_str(), wp.string().c_str(),
                            profile, &m, &d);
  };

  write_manifest(manifest(kBlocks, "[5,0]", kTensors));
  CHECK(load(false) == CededError::none);
  CHECK(m.model_name == "synthetic" && m.source_commit == "deadbeef");
  CHECK(m.version_major == 1 && m.version_minor == 2 &&
        m.version_patch == 3);
  CHECK(m.total_weights_size == 16 && m.max_dispatch_threads == 256 &&
        m.max_intermediate_size == 4096);
  CHECK(m.blocks.size() == 2 && m.tensors.size() == 2 &&
        m.weights_bytes == 64);
  CHECK(m.topo_order.size() == 2 && m.topo_order[0] == 5 &&
        m.topo_order[1] == 0);
  // Declared block fields preserved verbatim, typed views filled.
  CHECK(m.blocks[0].id == 0 && m.blocks[0].op == "conv");
  CHECK(m.blocks[0].inputs.size() == 1 &&
        m.blocks[0].inputs[0] == "in");
  CHECK(m.blocks[0].fields.at("attrs") ==
        "{\"act\":\"gelu\",\"stride\":1}");
  CHECK(m.blocks[1].op == "transition" &&
        m.blocks[1].inputs[0] == "0");
  CHECK(load(true) == CededError::profile_mismatch);
  CHECK(!ceded_semantics_complete() && ceded_semantics_blockers() != 0);

  // Old invented schema (version/block_count/total_size) refuses.
  write_manifest(
      "{\"model_name\":\"nr\",\"version\":\"1.0\",\"block_count\":2,"
      "\"total_size\":16,\"tensors\":[]}");
  CHECK(load(false) == CededError::unknown_field);

  // topo_order must permute the block ids exactly.
  write_manifest(manifest(kBlocks, "[0,0]", kTensors));
  CHECK(load(false) == CededError::invalid_graph);
  write_manifest(manifest(kBlocks, "[0,9]", kTensors));
  CHECK(load(false) == CededError::invalid_graph);
  write_manifest(manifest(kBlocks, "[0]", kTensors));
  CHECK(load(false) == CededError::invalid_graph);

  // Duplicate / id-less blocks refuse.
  write_manifest(manifest("[{\"id\":0},{\"id\":0}]", "[0,0]", kTensors));
  CHECK(load(false) == CededError::invalid_block);
  write_manifest(manifest("[{\"op\":\"conv\"}]", "[0]", kTensors));
  CHECK(load(false) == CededError::invalid_block);

  // Tensor referencing a missing block refuses.
  write_manifest(manifest(
      kBlocks, "[0,5]",
      "[{\"block_id\":7,\"dtype\":\"float16\",\"is_input\":true,"
      "\"is_intermediate\":false,\"is_output\":false,"
      "\"is_weight\":false,\"layout\":\"nchw\",\"name\":\"x\","
      "\"offset\":0,\"shape\":[1],\"size\":2}]"));
  CHECK(load(false) == CededError::invalid_tensor);

  // Inconsistent flags refuse (weight + activation; no role).
  write_manifest(manifest(
      kBlocks, "[0,5]",
      "[{\"block_id\":0,\"dtype\":\"float16\",\"is_input\":true,"
      "\"is_intermediate\":false,\"is_output\":false,"
      "\"is_weight\":true,\"layout\":\"nchw\",\"name\":\"x\","
      "\"offset\":0,\"shape\":[2,2],\"size\":8}]"));
  CHECK(load(false) == CededError::invalid_tensor);
  write_manifest(manifest(
      kBlocks, "[0,5]",
      "[{\"block_id\":0,\"dtype\":\"float16\",\"is_input\":false,"
      "\"is_intermediate\":false,\"is_output\":false,"
      "\"is_weight\":false,\"layout\":\"nchw\",\"name\":\"x\","
      "\"offset\":0,\"shape\":[1],\"size\":2}]"));
  CHECK(load(false) == CededError::invalid_tensor);

  // Weight slice outside declared total_weights_size refuses;
  // total larger than the weights file refuses too.
  write_manifest(manifest(kBlocks, "[0,5]", kTensors, 4));
  CHECK(load(false) == CededError::slice_out_of_bounds);
  write_manifest(manifest(kBlocks, "[0,5]", kTensors, 128));
  CHECK(load(false) == CededError::weights_mismatch);

  // Unknown tensor key and bad weights_sha256 refuse.
  write_manifest(manifest(
      kBlocks, "[0,5]",
      "[{\"block_id\":0,\"dtype\":\"float16\",\"is_input\":true,"
      "\"is_intermediate\":false,\"is_output\":false,"
      "\"is_weight\":false,\"layout\":\"nchw\",\"name\":\"x\","
      "\"offset\":0,\"shape\":[1],\"size\":2,\"scale\":0.5}]"));
  CHECK(load(false) == CededError::unknown_field);
  write_manifest(manifest(kBlocks, "[0,5]", kTensors, 16, "\"xyz\""));
  CHECK(load(false) == CededError::parse);
  write_manifest(manifest(kBlocks, "[0,5]", kTensors, 16, "[0,0,0]"));
  CHECK(load(false) == CededError::parse);
  write_manifest(manifest(kBlocks, "[0,5]", kTensors, 16,
                          "[0,0,0,18446744073709551616]"));
  CHECK(load(false) == CededError::parse);
  // Real declared words (staging run 49037045959) decode
  // big-endian to the evidenced pin.
  write_manifest(manifest(
      kBlocks, "[0,5]", kTensors, 16,
      "[9470863707722273509,11221265459380296724,"
      "3717437229125737629,14411098613450361076]"));
  CHECK(load(false) == CededError::none);
  CHECK(m.weights_sha256 == kCededWeightsSha256);

  // Manifest-only load (no weights file) works.
  write_manifest(manifest(kBlocks, "[0,5]", kTensors));
  CHECK(load_ceded_model(mp.string().c_str(), nullptr, false, &m, &d) ==
        CededError::none);
  CHECK(m.weights_bytes == 0 && !m.ceded_profile_verified);

  // f16/e4m3
  CHECK(f16_to_f32(f32_to_f16(1.5f)) == 1.5f);
  CHECK(f16_to_f32(f32_to_f16(-0.25f)) == -0.25f);
  CHECK(e4m3_to_f32(f32_to_e4m3(1.0f)) == 1.0f);
  CHECK(e4m3_to_f32(f32_to_e4m3(448.0f)) == 448.0f);
  CHECK(std::isnan(e4m3_to_f32(0x7f)));
  // Transicao: h=w=1 c=1, in=[2,3], weight=[1,0] => gemm 2
  // skip=4 scale=0.5 => merged 4 em toda saida 2x2
  std::uint16_t in[2] = {f32_to_f16(2), f32_to_f16(3)};
  std::uint16_t wt[2] = {f32_to_f16(1), f32_to_f16(0)};
  std::uint16_t sk[4] = {f32_to_f16(4), f32_to_f16(4), f32_to_f16(4),
                         f32_to_f16(4)};
  std::uint8_t out[4] = {};
  CHECK(ceded_transition_reference(in, wt, sk, f32_to_f16(0.5f), 1, 1,
                                   1, out));
  for (auto v : out) CHECK(e4m3_to_f32(v) == 4.0f);
  CHECK(!ceded_transition_reference(nullptr, wt, sk, 0, 1, 1, 1, out));
  auto cost = ceded_transition_cost(36, 60, 256);
  CHECK(cost.macs == 36ull * 60 * 2 * 256 * 256);
  // Custo CPU host medido, bloco 48 geometria 1920x1080
  std::uint32_t H = 9, W = 15, C = 256;  // 1/16 da geometria 48
  std::vector<std::uint16_t> bin((size_t)H * W * 2 * C,
                                 f32_to_f16(0.01f)),
      bw((size_t)C * 2 * C, f32_to_f16(0.01f)),
      bs((size_t)4 * H * W * C, f32_to_f16(0.01f));
  std::vector<std::uint8_t> bout((size_t)4 * H * W * C);
  auto t0 = std::chrono::steady_clock::now();
  CHECK(ceded_transition_reference(bin.data(), bw.data(), bs.data(),
                                   f32_to_f16(1), H, W, C,
                                   bout.data()));
  auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - t0)
                .count();
  printf("ceded_neural: %d checks PASSED transition48_cpu_us=%lld "
         "macs=%llu\n",
         checks, (long long)us, (unsigned long long)cost.macs);
  return 0;
}
