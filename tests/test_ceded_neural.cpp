#include "ceded_neural.h"
#include "packed_model_loader.h"

#include <algorithm>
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
                     std::uint64_t total_weights_size = 8,
                     const std::string& sha = std::string(64, 'a'),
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
         ",\"weights_sha256\":\"" +
         sha + "\"" + extra_top + "}";
}
const char* kBlocks =
    "[{\"name\":\"input_block\",\"op_type\":\"Input\","
    "\"block_id\":0,\"inputs\":[],\"outputs\":[\"input_color\"],"
    "\"attrs\":[]},"
    "{\"name\":\"block0\",\"op_type\":\"Conv\",\"block_id\":2,"
    "\"inputs\":[\"block0.layer0.layer\"],"
    "\"outputs\":[\"block0.layer0.layer\"],\"attrs\":[]},"
    "{\"name\":\"output_block\",\"op_type\":\"Output\","
    "\"block_id\":5,\"inputs\":[\"block0\"],"
    "\"outputs\":[\"output_color\"],\"attrs\":[]}]";
const char* kTensors =
    "[{\"block_id\":0,\"dtype\":\"float16\",\"is_input\":false,"
    "\"is_intermediate\":false,\"is_output\":false,\"is_weight\":true,"
    "\"layout\":\"nchw\",\"name\":\"w0\",\"offset\":0,"
    "\"shape\":[2,2],\"size\":8},"
    "{\"block_id\":-1,\"dtype\":\"float16\",\"is_input\":true,"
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

  write_manifest(manifest(kBlocks, "[0,2,5]", kTensors));
  CHECK(load(false) == CededError::none);
  CHECK(m.model_name == "synthetic" && m.source_commit == "deadbeef");
  CHECK(m.version_major == 1 && m.version_minor == 2 &&
        m.version_patch == 3);
  CHECK(m.total_weights_size == 8 && m.max_dispatch_threads == 256 &&
        m.max_intermediate_size == 4096);
  CHECK(m.blocks.size() == 3 && m.tensors.size() == 2 &&
        m.weights_bytes == 64);
  CHECK(m.topo_order.size() == 3 && m.topo_order[0] == 0 &&
        m.topo_order[2] == 5);
  // Declared block fields preserved verbatim, typed views filled.
  CHECK(m.blocks[0].id == 0 && m.blocks[0].op == "Input" &&
        m.blocks[0].name == "input_block" &&
        m.blocks[0].attrs_count == 0);
  CHECK(m.blocks[1].op == "Conv" &&
        m.blocks[1].inputs[0] == "block0.layer0.layer");
  CHECK(m.tensors[1].block_id == -1);
  CHECK(m.weight_stream_extent == 8 && m.weight_slices_fit_file);
  CededGraphPlan plan;
  CHECK(ceded_graph_plan(m, &plan) && plan.blocks == 3 &&
        plan.conv == 1 && plan.input == 1 && plan.output == 1 &&
        !plan.dispatch_allowed);
  CHECK(load(true) == CededError::profile_mismatch);
  CHECK(!ceded_semantics_complete() && ceded_semantics_blockers() != 0);
  // Exact dispatch blockers (0.22 audit): wiring the executor
  // to the ceded graph would invent each of these; the
  // app-generation gate reads the same canonical list.
  CHECK(ceded_dispatch_blocker_names() ==
        std::vector<std::string>({
            "activation_wiring_undeclared",
            "activation_shapes_undeclared",
            "attrs_empty_106_of_106",
            "weight_internal_order_unproven",
            "record_framing_payload_unproven",
            "pre_post_process_undeclared",
            "boundary_vectors_unpinned",
        }));

  // Old invented schema (version/block_count/total_size) refuses.
  write_manifest(
      "{\"model_name\":\"nr\",\"version\":\"1.0\",\"block_count\":2,"
      "\"total_size\":16,\"tensors\":[]}");
  CHECK(load(false) == CededError::unknown_field);

  // topo_order must permute the block ids exactly.
  write_manifest(manifest(kBlocks, "[0,0,5]", kTensors));
  CHECK(load(false) == CededError::invalid_graph);
  write_manifest(manifest(kBlocks, "[0,2,9]", kTensors));
  CHECK(load(false) == CededError::invalid_graph);
  write_manifest(manifest(kBlocks, "[0,2]", kTensors));
  CHECK(load(false) == CededError::invalid_graph);

  // Duplicate / id-less blocks refuse.
  write_manifest(manifest("[{\"block_id\":0},{\"block_id\":0}]", "[0,0]", kTensors));
  CHECK(load(false) == CededError::invalid_block);
  write_manifest(manifest("[{\"op_type\":\"Conv\"}]", "[0]", kTensors));
  CHECK(load(false) == CededError::invalid_block);

  // Tensor block_id out of signed range refuses.
  write_manifest(manifest(
      kBlocks, "[0,2,5]",
      "[{\"block_id\":-2,\"dtype\":\"float16\",\"is_input\":true,"
      "\"is_intermediate\":false,\"is_output\":false,"
      "\"is_weight\":false,\"layout\":\"nchw\",\"name\":\"x\","
      "\"offset\":0,\"shape\":[1],\"size\":2}]"));
  CHECK(load(false) == CededError::invalid_tensor);

  // Inconsistent flags refuse (weight + activation; no role).
  write_manifest(manifest(
      kBlocks, "[0,2,5]",
      "[{\"block_id\":0,\"dtype\":\"float16\",\"is_input\":true,"
      "\"is_intermediate\":false,\"is_output\":false,"
      "\"is_weight\":true,\"layout\":\"nchw\",\"name\":\"x\","
      "\"offset\":0,\"shape\":[2,2],\"size\":8}]"));
  CHECK(load(false) == CededError::invalid_tensor);
  write_manifest(manifest(
      kBlocks, "[0,2,5]",
      "[{\"block_id\":0,\"dtype\":\"float16\",\"is_input\":false,"
      "\"is_intermediate\":false,\"is_output\":false,"
      "\"is_weight\":false,\"layout\":\"nchw\",\"name\":\"x\","
      "\"offset\":0,\"shape\":[1],\"size\":2}]"));
  CHECK(load(false) == CededError::invalid_tensor);

  // Payload sum != total_weights_size refuses; total larger
  // than the weights file refuses too.
  write_manifest(manifest(kBlocks, "[0,2,5]", kTensors, 4));
  CHECK(load(false) == CededError::slice_out_of_bounds);
  write_manifest(manifest(kBlocks, "[0,2,5]", kTensors, 128));
  CHECK(load(false) == CededError::slice_out_of_bounds);

  // Unknown tensor key and bad weights_sha256 refuse.
  write_manifest(manifest(
      kBlocks, "[0,2,5]",
      "[{\"block_id\":0,\"dtype\":\"float16\",\"is_input\":true,"
      "\"is_intermediate\":false,\"is_output\":false,"
      "\"is_weight\":false,\"layout\":\"nchw\",\"name\":\"x\","
      "\"offset\":0,\"shape\":[1],\"size\":2,\"scale\":0.5}]"));
  CHECK(load(false) == CededError::unknown_field);
  write_manifest(manifest(kBlocks, "[0,2,5]", kTensors, 16, "xyz"));
  CHECK(load(false) == CededError::parse);

  // Manifest-only load (no weights file) works.
  write_manifest(manifest(kBlocks, "[0,2,5]", kTensors));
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
  {  // CPU reference kernels, synthetic math only
    float in2[4] = {1, 2, 3, 4}, w2[4] = {1, 0, 0, 1}, b2[2] = {10, 20};
    float o2[2] = {};
    CHECK(ceded_linear_reference(in2, w2, b2, 1, 2, 2, o2));
    // rows=1 uses first row only via in_c=2: [1,2] -> [11,22]
    CHECK(o2[0] == 11 && o2[1] == 22);
    float ln[2] = {};
    CHECK(ceded_layernorm_reference(in2, nullptr, nullptr, 1, 2,
                                    1e-5f, ln));
    CHECK(std::fabs(ln[0] + 1) < 1e-3 && std::fabs(ln[1] - 1) < 1e-3);
    float att[2] = {};
    float q[2] = {1, 0}, kk[2] = {1, 0}, vv[2] = {5, 7};
    CHECK(ceded_attention_reference(q, kk, vv, 1, 2, 0.5f, att));
    CHECK(!ceded_attention_reference(q, kk, vv, 1, 2, NAN, att));
    {  // scale is applied: seq=2, scale 0 -> uniform average.
      // q/k/v/out are all [seq][c] = [2][2]: q and out need
      // 4 floats each (the old 2-float fixtures read/wrote out
      // of bounds; ASan stack-buffer-overflow).
      float q2[4] = {10, 0, 10, 0}, k2[4] = {1, 0, 0, 1},
            v2[4] = {2, 4, 6, 8}, o2[4] = {};
      CHECK(ceded_attention_reference(q2, k2, v2, 2, 2, 0.0f, o2));
      CHECK(o2[0] == 4 && o2[1] == 6 && o2[2] == 4 && o2[3] == 6);
    }
    CHECK(att[0] == 5 && att[1] == 7);
    float cin[4] = {1, 2, 3, 4}, cw[1] = {1}, cout[4] = {};
    CHECK(ceded_conv2d_reference(cin, cw, nullptr, 1, 2, 2, 1, 1, 1,
                                 1, 0, cout));
    CHECK(cout[0] == 1 && cout[3] == 4);
    CHECK(!ceded_linear_reference(nullptr, w2, b2, 1, 2, 2, o2));
  }

  {  // Wiring: resolve only declared names, blockers per op.
    CededModel wm;
    wm.tensors = {
        {"input_color", -1, "float16", "nchw", {1,3,2,2}, 0, 0, true, false, false, false},
        {"block0.layer0.layer", 0, "float16", "nchw", {8}, 0, 16, false, false, false, true},
        {"output_color", 71, "float16", "nchw", {1,3,4,4}, 0, 0, false, false, true, false}};
    wm.blocks = {
        {0, "input_block", "Input", 0, {}, {"input_color"}, {}},
        {1, "block0", "Conv", 0, {"block0.layer0.layer"}, {"block0.layer0.layer"}, {}},
        {2, "output_block", "Output", 0, {"block0"}, {"output_color"}, {}}};
    wm.topo_order = {0, 1, 2};
    CededWiring wiring;
    CHECK(ceded_wiring_plan(wm, &wiring));
    CHECK(wiring.nodes.size() == 3 && !wiring.dispatch_allowed);
    CHECK(wiring.weight_refs == 1 && wiring.input_refs == 1 &&
          wiring.output_refs == 1);
    CHECK(wiring.resolved_refs == 5 && wiring.unresolved_refs == 0);
    CHECK(wiring.block_refs == 1);  // output_block <- "block0"
    CHECK(wiring.nodes[1].weight_bytes == 16 &&
          wiring.nodes[1].weight_tensors.size() == 1);
    using B = CededWiringBlocker;
    CHECK(wiring.nodes[1].blockers & (std::uint32_t)B::attrs_empty);
    CHECK(wiring.nodes[1].blockers & (std::uint32_t)B::kernel_geometry);
    CHECK(wiring.nodes[1].blockers & (std::uint32_t)B::activation_source);
    CHECK(!(wiring.nodes[2].blockers &
            (std::uint32_t)B::unresolved_reference));
    CHECK(ceded_wiring_log_line(wiring) ==
          "dlszika_wiring blocks=3 resolved=5 unresolved=0 "
          "weight_refs=1 block_refs=1 dispatch=0");
    wm.blocks[2].inputs = {"no_such_block"};
    CHECK(ceded_wiring_plan(wm, &wiring));
    CHECK(wiring.unresolved_refs == 1 && wiring.block_refs == 0);
    CHECK(wiring.nodes[2].blockers &
          (std::uint32_t)B::unresolved_reference);
    wm.blocks[1].op = "Bogus";
    CHECK(!ceded_wiring_plan(wm, &wiring));  // unknown op fails
  }
  {  // Record-layout derivation: exact partition of all 153
     // reference records into named segments (reference coords).
    const auto sizes = pne::gcn8::packed_reference_layout_sizes();
    CHECK(sizes.size() == 153);
    std::uint64_t packed_total = 0;
    int transitions = 0;
    for (auto& kv : sizes) {
      packed_total += kv.second;
      CededRecordLayout l;
      CHECK(ceded_record_layout(kv.first, &l));
      CHECK(l.reference_size == kv.second);
      std::uint64_t at = 0;
      for (auto& s : l.segments) {
        CHECK(s.offset == at && s.size > 0);
        at += s.size;
      }
      CHECK(at == kv.second);  // contiguous, exact, no overlap
      if (l.transition) transitions++;
      if (l.channels) {  // size factorization, 1 B/matrix element
        const std::uint64_t c = l.channels;
        const auto* qkv = ceded_find_segment(l, "qkv");
        CHECK(qkv && qkv->size == 3 * c * c);       // c x 3c
        const auto* proj = ceded_find_segment(l, "projection");
        CHECK(proj && proj->size == c * c);         // c x c
        const auto* fskip = ceded_find_segment(l, "ffn_skip");
        CHECK(fskip && fskip->size == c * 2);       // c f16
      }
    }
    CHECK(transitions == 4);
    // Evidenced-total identities (pinned constants, arithmetic).
    CHECK(packed_total == 147683778ull);
    CHECK(147689898ull - packed_total == 153ull * 40ull);
    CHECK(kCededWeightsBytes - 147689898ull == 5512ull);
    // Transition records: projection + per-channel scale located.
    for (auto [owner, c] : {std::pair{48, 256}, {56, 128},
                            {62, 64}, {66, 32}}) {
      CededRecordLayout l;
      CHECK(ceded_record_layout(
          "block" + std::to_string(owner) + ".layer0.layer", &l));
      CHECK(l.transition && l.channels == (std::uint32_t)c);
      const auto* tp = ceded_find_segment(l, "transition_projection");
      const auto* ts = ceded_find_segment(l, "transition_scale");
      CHECK(tp && tp->size == 2ull * c * c);  // 2c->c, 1 B/elem
      CHECK(ts && ts->size == 2ull * c);      // c f16 scales
      CHECK(ts->offset > tp->offset + tp->size);
    }
    CededRecordLayout l48;
    CHECK(ceded_record_layout("block48.layer0.layer", &l48));
    CHECK(ceded_find_segment(l48, "transition_projection")->offset ==
          360448ull);
    CHECK(ceded_find_segment(l48, "transition_scale")->offset ==
          492032ull);
    // Downsample tails and blend_scale (post-process scalar).
    CededRecordLayout l4, lblend;
    CHECK(ceded_record_layout("block4.layer0.layer", &l4));
    CHECK(l4.downsample &&
          ceded_find_segment(l4, "downsample_tail")->size ==
              2ull * 32 * 32 + 16);
    CHECK(ceded_record_layout("block70.layer0.blend_scale", &lblend));
    CHECK(lblend.reference_size == 2 && lblend.segments.size() == 1);
    CededRecordLayout bogus;
    CHECK(!ceded_record_layout("block99.layer0.layer", &bogus));
    CHECK(!ceded_record_layout("input_color", &bogus));
  }
  {  // Derivation over a synthetic model shaped like the real
     // manifest (discovery 2026-12-12): lexicographic name
     // order, first offset 67, every gap 16 + len(next name),
     // every record reference+40, blend_scale owner mismatch
     // (declared block_id 0, name owner 70), extent = file+24.
    CededModel dm;
    dm.weights_bytes = kCededWeightsBytes;
    const auto ref_sizes =
        pne::gcn8::packed_reference_layout_sizes();
    std::vector<std::pair<std::string, std::uint64_t>> recs(
        ref_sizes.begin(), ref_sizes.end());
    std::sort(recs.begin(), recs.end());
    std::uint64_t off = 67;
    for (auto& kv : recs) {
      CededRecordLayout l;
      CHECK(ceded_record_layout(kv.first, &l));
      CededTensor t;
      t.name = kv.first;
      t.block_id = l.param == "blend_scale" ? 0 : l.owner;
      t.dtype = "float16";
      t.layout = "nchw";
      t.shape = {(kv.second + 40) / 2};
      t.offset = 0;  // set by the framing pass below
      t.size = kv.second + 40;
      t.is_weight = true;
      dm.tensors.push_back(t);
    }
    // Offsets with the exact framing gap per name.
    for (std::size_t i = 0; i < dm.tensors.size(); i++) {
      if (i) off += 16 + dm.tensors[i].name.size();
      dm.tensors[i].offset = off;
      off += dm.tensors[i].size;
    }
    CHECK(off == 147695434ull);  // evidenced extent, file + 24
    dm.blocks = {
        {0, "input_block", "Input", 0, {}, {"input_color"}, {}},
        {104, "block70", "Conv", 0, {}, {}, {}},
        {105, "output_block", "Output", 0, {"block70"},
         {"output_color"}, {}}};
    dm.tensors.push_back({"input_color", -1, "float16", "nchw",
                          {1, 3, 1080, 1920}, 0, 0, true, false,
                          false, false});
    dm.tensors.push_back({"output_color", 71, "float16", "nchw",
                          {1, 3, 2160, 3840}, 0, 0, false, false,
                          true, false});
    CededDerivation d;
    CHECK(ceded_derive(dm, &d));
    CHECK(d.weight_tensors == 153 && d.reference_matched == 153);
    CHECK(d.delta_plus40 == 153 && d.delta_zero == 0 &&
          d.delta_other == 0 && d.owner_mismatch == 1);
    CHECK(d.transition_records == 4 && d.blend_scale_records == 1);
    CHECK(d.first_offset == 67 && !d.slices_contiguous &&
          d.slice_gaps == 152 && d.max_gap == 42);
    CHECK(d.lexicographic_order && d.framing_gap_matches == 152 &&
          d.framing_gaps_total == 152);
    CHECK(d.stream_extent == 147695434ull &&
          d.extent_minus_file_valid && d.extent_minus_file == 24);
    CHECK(d.block_refs_resolved == 1 && d.unresolved_refs == 0);
    CHECK(!d.dispatch_allowed && d.blockers != 0);
    CHECK(d.blockers &
          (std::uint32_t)CededDerivedBlocker::record_header_position);
    CHECK(ceded_derivation_log_line(d) ==
          "dlszika_derive weights=153 ref=153 plus40=153 other=0 "
          "contiguous=0 first_offset=67 framing=152/152 lex=1 "
          "block_refs=1 unresolved=0 dispatch=0");
    // Broken framing / wrong delta / owner mismatch is reported.
    dm.tensors[10].offset += 8;
    dm.tensors[1].size += 2;
    dm.tensors[2].block_id = 99;
    CHECK(ceded_derive(dm, &d));
    CHECK(d.framing_gap_matches < 152);
    CHECK(d.delta_other == 1 && d.owner_mismatch == 2);
    CHECK(!ceded_derive(dm, nullptr));
  }
  {  // Per-channel transition scale: equivalence with scalar form
     // when all scales equal; distinct scales act per channel.
    std::uint16_t in2[4] = {f32_to_f16(1), f32_to_f16(2),
                            f32_to_f16(3), f32_to_f16(4)};
    std::uint16_t w2[8] = {f32_to_f16(1), 0, 0, 0,
                           0, f32_to_f16(1), 0, 0};
    std::uint16_t sk2[8];
    for (auto& v : sk2) v = f32_to_f16(2);
    std::uint16_t sc_same[2] = {f32_to_f16(0.5f), f32_to_f16(0.5f)};
    std::uint8_t o_scalar[8] = {}, o_pc[8] = {};
    CHECK(ceded_transition_reference(in2, w2, sk2, f32_to_f16(0.5f),
                                     1, 1, 2, o_scalar));
    CHECK(ceded_transition_reference_per_channel(in2, w2, sk2,
                                                 sc_same, 1, 1, 2,
                                                 o_pc));
    for (int i = 0; i < 8; i++) CHECK(o_scalar[i] == o_pc[i]);
    // gemm = [1,2]; skip 2 * scale [0.5, 1.5] = [1,3] -> [2,5]
    std::uint16_t sc_diff[2] = {f32_to_f16(0.5f), f32_to_f16(1.5f)};
    CHECK(ceded_transition_reference_per_channel(in2, w2, sk2,
                                                 sc_diff, 1, 1, 2,
                                                 o_pc));
    for (int i = 0; i < 4; i++) {
      CHECK(e4m3_to_f32(o_pc[i * 2]) == 2.0f);
      CHECK(e4m3_to_f32(o_pc[i * 2 + 1]) == 5.0f);
    }
    CHECK(!ceded_transition_reference_per_channel(
        in2, w2, sk2, nullptr, 1, 1, 2, o_pc));
  }
  {  // Transition geometry, pinned-graph conditional: exact
     // 1920x1080 capture-plan dims (docs/REFERENCE_DUMP_ROUTE.md).
    CededTransitionGeometry g;
    CHECK(ceded_transition_geometry(1920, 1080, &g));
    CHECK(g.stages[0].block == 48 && g.stages[0].channels == 256 &&
          g.stages[0].skip_source_block == 22 &&
          g.stages[0].in_w == 60 && g.stages[0].in_h == 36 &&
          g.stages[0].out_w == 120 && g.stages[0].out_h == 72);
    CHECK(g.stages[1].block == 56 && g.stages[1].channels == 128 &&
          g.stages[1].skip_source_block == 14 &&
          g.stages[1].in_w == 120 && g.stages[1].out_w == 240);
    CHECK(g.stages[2].block == 62 && g.stages[2].channels == 64 &&
          g.stages[2].skip_source_block == 8 &&
          g.stages[2].in_w == 240 && g.stages[2].out_w == 480);
    CHECK(g.stages[3].block == 66 && g.stages[3].channels == 32 &&
          g.stages[3].skip_source_block == 4 &&
          g.stages[3].in_w == 480 && g.stages[3].in_h == 288 &&
          g.stages[3].out_w == 960 && g.stages[3].out_h == 576);
    CHECK(!ceded_transition_geometry(0, 1080, &g));
    CHECK(!ceded_transition_geometry(1920, 1080, nullptr));
    // FFN segment split keeps the exact partition.
    CededRecordLayout l48b;
    CHECK(ceded_record_layout("block48.layer0.layer", &l48b));
    const auto* fa = ceded_find_segment(l48b, "ffn_weights_a");
    const auto* fb = ceded_find_segment(l48b, "ffn_weights_b");
    CHECK(fa && fb && fa->offset == 0 &&
          fb->offset == fa->size &&
          ceded_find_segment(l48b, "transition_projection")->offset ==
              fa->size + fb->size);
  }
  {  // Profile gate: exact evidenced graph, not just counts.
     // Synthetic manifest shaped like the discovery graph
     // (op counts, attrs empty, topo 0..105, node 104 named
     // block70 -> output_block, IO shapes, lex framing with
     // first offset 67 and reference+40 records). It is not
     // the ceded manifest; it proves the gate mechanics.
    auto profile_manifest = [&](const std::string& mutate) {
      std::string ops[106];
      ops[0] = "Input";
      ops[104] = "Conv";
      ops[105] = "Output";
      int conv = 63, attention = 16, linear = 16, layernorm = 8;
      for (int i = 1; i < 104; i++) {
        if (conv) { ops[i] = "Conv"; conv--; }
        else if (attention) { ops[i] = "Attention"; attention--; }
        else if (linear) { ops[i] = "Linear"; linear--; }
        else { ops[i] = "LayerNorm"; layernorm--; }
      }
      if (mutate == "op") ops[90] = "Conv";  // was Linear
      std::string text = "{\"blocks\":[";
      for (int i = 0; i < 106; i++) {
        if (i) text += ",";
        std::string name = i == 0    ? "input_block"
                           : i == 104 ? "block70"
                           : i == 105 ? "output_block"
                                      : "node" + std::to_string(i);
        std::string inputs = i == 105 ? "[\"block70\"]" : "[]";
        std::string outputs =
            i == 0 ? "[\"input_color\"]"
                   : i == 105 ? "[\"output_color\"]" : "[]";
        std::string attrs =
            mutate == "attrs" && i == 3 ? "[1]" : "[]";
        text += "{\"name\":\"" + name + "\",\"op_type\":\"" +
                ops[i] + "\",\"block_id\":" + std::to_string(i) +
                ",\"inputs\":" + inputs +
                ",\"outputs\":" + outputs +
                ",\"attrs\":" + attrs + "}";
      }
      text += "],\"max_dispatch_threads\":1024"
              ",\"max_intermediate_size\":67108864"
              ",\"model_name\":\"DLSS-NR\""
              ",\"source_commit\":\"9d08f41\",\"tensors\":[";
      const auto ref_sizes =
          pne::gcn8::packed_reference_layout_sizes();
      std::vector<std::pair<std::string, std::uint64_t>> recs(
          ref_sizes.begin(), ref_sizes.end());
      std::sort(recs.begin(), recs.end());
      std::uint64_t off = mutate == "framing" ? 68 : 67;
      bool first = true;
      for (auto& kv : recs) {
        CededRecordLayout l;
        CHECK(ceded_record_layout(kv.first, &l));
        if (!first) off += 16 + kv.first.size();
        first = false;
        const std::uint64_t size = kv.second + 40;
        text += "{\"block_id\":" +
                std::to_string(l.param == "blend_scale" ? 0
                                                        : l.owner) +
                ",\"dtype\":\"float16\",\"is_input\":false"
                ",\"is_intermediate\":false,\"is_output\":false"
                ",\"is_weight\":true,\"layout\":\"nchw\",\"name\":\"" +
                kv.first + "\",\"offset\":" + std::to_string(off) +
                ",\"shape\":[" + std::to_string(size / 2) +
                "],\"size\":" + std::to_string(size) + "},";
        off += size;
      }
      auto io = [&](const char* name, int block_id, bool is_input,
                    const char* shape, std::uint64_t size) {
        text += "{\"block_id\":" + std::to_string(block_id) +
                ",\"dtype\":\"float16\",\"is_input\":" +
                (is_input ? "true" : "false") +
                ",\"is_intermediate\":false,\"is_output\":" +
                (is_input ? "false" : "true") +
                ",\"is_weight\":false,\"layout\":\"nchw\",\"name\":\"" +
                name + "\",\"offset\":0,\"shape\":" + shape +
                ",\"size\":" + std::to_string(size) + "},";
      };
      io("input_color", -1, true, "[1,3,1080,1920]",
         3ull * 1080 * 1920 * 2);
      io("input_depth", -1, true,
         mutate == "io" ? "[1,2,1080,1920]" : "[1,1,1080,1920]",
         1080ull * 1920 * 2);
      io("input_motion_vectors", -1, true, "[1,2,1080,1920]",
         2ull * 1080 * 1920 * 2);
      io("output_color", 71, false, "[1,3,2160,3840]",
         3ull * 2160 * 3840 * 2);
      text.pop_back();  // trailing comma
      text += "],\"topo_order\":[";
      for (int i = 0; i < 106; i++) {
        if (i) text += ",";
        int v = i;
        if (mutate == "topo" && i == 1) v = 2;
        if (mutate == "topo" && i == 2) v = 1;
        text += std::to_string(v);
      }
      text += "],\"total_weights_size\":147689898"
              ",\"version_major\":310,\"version_minor\":8"
              ",\"version_patch\":3,\"weights_sha256\":\"" +
              std::string(kCededWeightsSha256) + "\"}";
      return text;
    };
    write_manifest(profile_manifest(""));
    CHECK(load_ceded_model(mp.string().c_str(), nullptr, true,
                           &m, &d) == CededError::none);
    CHECK(m.ceded_profile_verified);
    // Same counts/totals, one evidenced fact changed: the
    // profile must refuse every mutant.
    for (const char* mutate : {"op", "attrs", "io", "framing",
                               "topo"}) {
      write_manifest(profile_manifest(mutate));
      CHECK(load_ceded_model(mp.string().c_str(), nullptr, true,
                             &m, &d) ==
            CededError::profile_mismatch);
      CHECK(!m.ceded_profile_verified);
    }
  }
  {  // Derive extent is the maximum slice end, even when a
     // nested slice has the largest begin (hand-built model;
     // the loader itself refuses overlapping slices).
    CededModel nm;
    nm.weights_bytes = 1000;
    nm.tensors.push_back({"block0.layer0.layer", 0, "float16",
                          "nchw", {1}, 0, 1000, false, false,
                          false, true});
    nm.tensors.push_back({"block1.layer0.layer", 1, "float16",
                          "nchw", {1}, 900, 10, false, false,
                          false, true});
    CededDerivation nd;
    CHECK(ceded_derive(nm, &nd));
    CHECK(nd.stream_extent == 1000 && nd.extent_minus_file == 0);
  }
  printf("ceded_neural: %d checks PASSED transition48_cpu_us=%lld "
         "macs=%llu\n",
         checks, (long long)us, (unsigned long long)cost.macs);
  return 0;
}
