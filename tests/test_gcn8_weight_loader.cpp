// Host tests for the manifest/weights.bin weight loader.
//
// Self-contained synthetic fixtures: the real model (~147 MB) is not in
// this repository, so nothing here claims validation against the real
// DLSS-NR 310.8.3 manifest/packed stage (71 blocks / 153 tensors /
// 147,683,778-byte packed stage, docs/DLSSNR_310_8_3_LAYOUT_AUDIT.md).
// The synthetic manifest/weights.bin follow the same documented field
// layout the parser implements (5512-byte weights.bin header block,
// 19 header entries, payload = weight tensors concatenated in manifest
// order at their declared offsets).
//
// Build (CMake only builds this target outside PNE_HOST_TEST mode):
//   g++ -std=c++17 -DPNE_HOST_TEST -I. -Iplatform/ps4/gcn8/ps4
//       -Iplatform/ps4/gcn8/host tests/test_gcn8_weight_loader.cpp
//       platform/ps4/gcn8/ps4/weight_parser.cpp
//       platform/ps4/gcn8/ps4/weight_loader.cpp -o /tmp/test_weight_loader

#include "platform/ps4/gcn8/ps4/weight_loader.h"
#include "platform/ps4/gcn8/ps4/block_graph.h"
#include "platform/ps4/gcn8/ps4/compute_pipeline.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

using namespace pne::gcn8;
namespace fs = std::filesystem;

static int g_failures = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << ": " \
                      << #cond << std::endl;                            \
            ++g_failures;                                               \
        }                                                               \
    } while (0)

static bool write_file(const fs::path& path, const std::string& data) {
    std::ofstream out(path, std::ios::binary);
    out << data;
    return out.good();
}
static bool write_file(const fs::path& path, const std::vector<uint8_t>& data) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()),
              static_cast<std::streamsize>(data.size()));
    return out.good();
}

static std::string synthetic_manifest(bool include_total = true,
                                      bool include_max = true) {
    std::string json = R"JSON({
  "version_major": 310, "version_minor": 8, "version_patch": 3,
  "model_name": "DLSS-NR", "source_commit": "9d08f41",
  "weights_sha256": [11, 22, 33, 44],
)JSON";
    if (include_total) json += "  \"total_weights_size\": 18,\n";
    if (include_max) {
        json += "  \"max_intermediate_size\": 4096,\n"
                "  \"max_dispatch_threads\": 256,\n";
    }
    json += R"JSON(
  "tensors": [
    {"name": "input_color", "offset": 0, "size": 0, "dtype": "float16",
     "layout": "nchw", "shape": [1, 3, 4, 5], "block_id": -1,
     "is_input": true, "is_output": false, "is_weight": false,
     "is_intermediate": false},
    {"name": "block0.layer0.layer", "offset": 0, "size": 8,
     "dtype": "float16", "layout": "nchw", "shape": [4], "block_id": 0,
     "is_input": false, "is_output": false, "is_weight": true,
     "is_intermediate": false},
    {"name": "block0.layer1.layer", "offset": 8, "size": 4,
     "dtype": "float16", "layout": "nchw", "shape": [2, 2], "block_id": 0,
     "is_input": false, "is_output": false, "is_weight": true,
     "is_intermediate": false},
    {"name": "block1.layer0.layer", "offset": 12, "size": 6,
     "dtype": "float32", "layout": "nchw", "shape": [3, 1, 2],
     "block_id": 1, "is_input": false, "is_output": false,
     "is_weight": true, "is_intermediate": false}
  ],
  "blocks": [
    {"name": "block0", "op_type": "Input", "block_id": 0,
     "inputs": [], "outputs": ["block0_out"]},
    {"name": "block1", "op_type": "Conv", "block_id": 1,
     "inputs": ["block0_out"], "outputs": ["block1_out"]}
  ],
  "topo_order": [2, 0, 1]
}
)JSON";
    return json;
}

// 5512-byte header block (magic/version/19 entries) + 18-byte payload.
static std::vector<uint8_t> synthetic_weights_bin() {
    std::vector<uint8_t> data(5512 + 18, 0);
    auto put32 = [&data](size_t pos, uint32_t v) {
        std::memcpy(data.data() + pos, &v, 4);
    };
    put32(0, 0x08cda732u);  // magic
    put32(4, 0);            // version
    put32(8, 19);           // entry_count
    size_t pos = 16;
    for (int i = 0; i < 19; ++i) {
        const std::string name =
            i == 0 ? "block0.layer0.layer" : "entry" + std::to_string(i);
        std::memcpy(data.data() + pos, name.data(), name.size());
        pos += name.size() + 1;  // name + null terminator
        put32(pos, i == 0 ? 8u : 1u);      // size
        put32(pos + 4, i == 0 ? 8u : 1u);  // size2
        put32(pos + 8, 0x54e8u);           // flags
        data[pos + 12] = 1;                // dtype
        data[pos + 13] = 2;                // layout
        pos += 24;
    }
    for (int i = 0; i < 18; ++i) data[5512 + i] = static_cast<uint8_t>(i);
    return data;
}

int main() {
    const fs::path dir = fs::temp_directory_path() / "nr_weight_loader_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const fs::path manifest_path = dir / "manifest.json";
    const fs::path weights_path = dir / "weights.bin";
    CHECK(write_file(manifest_path, synthetic_manifest()));
    const std::vector<uint8_t> weights_bin = synthetic_weights_bin();
    CHECK(write_file(weights_path, weights_bin));
    const uint8_t* payload = weights_bin.data() + 5512;

    // Error strings (every enumerator).
    CHECK(std::strcmp(weight_load_error_string(WeightLoadError::none), "none") == 0);
    CHECK(std::strcmp(weight_load_error_string(WeightLoadError::invalid_magic), "invalid magic") == 0);
    CHECK(std::strcmp(weight_load_error_string(WeightLoadError::file_not_found), "file not found") == 0);
    CHECK(std::strcmp(weight_load_error_string(WeightLoadError::parse_error), "parse error") == 0);

    // Manifest parsing, incl. regressions: string fields used to return
    // the JSON key itself, false booleans read as true when a later
    // "true" existed, block_id -1 became 1, topo_order repeated [0].
    ParsedManifest manifest = {};
    CHECK(parse_manifest_file(manifest_path.string().c_str(), &manifest) ==
          WeightLoadError::none);
    CHECK(manifest.info.version_major == 310);
    CHECK(std::strcmp(manifest.info.model_name, "DLSS-NR") == 0);
    CHECK(std::strcmp(manifest.info.source_commit, "9d08f41") == 0);
    CHECK(manifest.info.weights_sha256[0] == 11);
    CHECK(manifest.info.weights_sha256[3] == 44);
    CHECK(manifest.info.total_weights_size == 18);
    CHECK(manifest.tensor_count == 4);
    CHECK(manifest.block_count == 2);
    CHECK(manifest.topo_count == 3);
    CHECK(manifest.topo_order[0] == 2 && manifest.topo_order[1] == 0 &&
          manifest.topo_order[2] == 1);

    const ManifestTensor* input = find_tensor_by_name(&manifest, "input_color");
    CHECK(input != nullptr);
    CHECK(input && !input->is_weight && input->is_input);
    CHECK(input && input->block_id == -1);
    CHECK(input && input->shape_rank == 4);
    const ManifestTensor* w0 = find_tensor_by_name(&manifest, "block0.layer0.layer");
    CHECK(w0 != nullptr);
    CHECK(w0 && w0->is_weight && w0->size == 8 && w0->offset == 0);
    CHECK(w0 && std::strcmp(w0->dtype, "float16") == 0);
    CHECK(find_tensor_by_name(&manifest, "nonexistent") == nullptr);
    CHECK(find_tensor_by_name(nullptr, "x") == nullptr);
    const ManifestBlock* b1 = find_block_by_id(&manifest, 1);
    CHECK(b1 != nullptr);
    CHECK(b1 && std::strcmp(b1->op_type, "Conv") == 0);
    CHECK(b1 && b1->input_count == 1 &&
          std::strcmp(b1->input_names[0], "block0_out") == 0);
    CHECK(b1 && b1->output_count == 1);

    // Synthetic manifest must not pass real-model validation.
    CHECK(validate_manifest(&manifest) == WeightLoadError::invalid_header);
    CHECK(validate_manifest(nullptr) == WeightLoadError::null_argument);

    // Missing total_weights_size: parse_error, not a null deref.
    {
        const fs::path p = dir / "manifest_no_total.json";
        CHECK(write_file(p, synthetic_manifest(false, true)));
        ParsedManifest m = {};
        CHECK(parse_manifest_file(p.string().c_str(), &m) ==
              WeightLoadError::parse_error);
        free_parsed_manifest(&m);
    }
    // Missing optional max_* fields: parse succeeds with zeros.
    {
        const fs::path p = dir / "manifest_no_max.json";
        CHECK(write_file(p, synthetic_manifest(true, false)));
        ParsedManifest m = {};
        CHECK(parse_manifest_file(p.string().c_str(), &m) ==
              WeightLoadError::none);
        CHECK(m.info.max_intermediate_size == 0);
        free_parsed_manifest(&m);
    }
    CHECK(parse_manifest_file(nullptr, &manifest) ==
          WeightLoadError::null_argument);
    CHECK(parse_manifest_file("/nonexistent/manifest.json", &manifest) ==
          WeightLoadError::file_not_found);

    // weights.bin header: typed overload, exactly 19 entries.
    {
        std::vector<std::pair<std::string, WeightsBinEntry>> entries;
        CHECK(parse_weights_bin_header(weights_bin.data(), weights_bin.size(),
                                       &entries) == WeightLoadError::none);
        CHECK(entries.size() == 19);
        CHECK(entries[0].first == "block0.layer0.layer");
        CHECK(entries[0].second.size == 8);
        CHECK(parse_weights_bin_header(nullptr, weights_bin.size(), &entries) ==
              WeightLoadError::null_argument);
        CHECK(parse_weights_bin_header(weights_bin.data(), 100, &entries) ==
              WeightLoadError::null_argument);
        std::vector<uint8_t> bad = weights_bin;
        bad[0] ^= 0xFF;
        CHECK(parse_weights_bin_header(bad.data(), bad.size(), &entries) ==
              WeightLoadError::invalid_magic);
        // Header declares 19 entries but the block is otherwise zeroed.
        std::vector<uint8_t> empty_entries(5512, 0);
        std::memcpy(empty_entries.data(), weights_bin.data(), 16);
        CHECK(parse_weights_bin_header(empty_entries.data(),
                                       empty_entries.size(), &entries) ==
              WeightLoadError::tensor_index_corrupt);
    }

    // validate_weights_file: regression for fclose-before-fread.
    CHECK(validate_weights_file(weights_path.string().c_str(), &manifest) ==
          WeightLoadError::none);
    {
        const fs::path p = dir / "weights_truncated.bin";
        CHECK(write_file(p, std::vector<uint8_t>(
                                weights_bin.begin(), weights_bin.end() - 1)));
        CHECK(validate_weights_file(p.string().c_str(), &manifest) ==
              WeightLoadError::size_mismatch);
    }
    CHECK(validate_weights_file(nullptr, &manifest) ==
          WeightLoadError::null_argument);

    // Tensor extraction by name/index, fail-closed cases.
    {
        uint8_t out[16] = {};
        size_t copied = 0;
        CHECK(extract_tensor_by_name(&manifest, payload, 18,
                                     "block0.layer1.layer", out, sizeof(out),
                                     &copied) == WeightLoadError::none);
        CHECK(copied == 4 && out[0] == 8 && out[3] == 11);
        CHECK(extract_tensor_by_name(&manifest, payload, 18, "input_color",
                                     out, sizeof(out), nullptr) ==
              WeightLoadError::parse_error);
        CHECK(extract_tensor_by_name(&manifest, payload, 18, "nope", out,
                                     sizeof(out), nullptr) ==
              WeightLoadError::parse_error);
        CHECK(extract_tensor_by_name(&manifest, payload, 18,
                                     "block0.layer0.layer", out, 4, nullptr) ==
              WeightLoadError::buffer_too_small);
        CHECK(extract_tensor_by_name(&manifest, payload, 10,
                                     "block1.layer0.layer", out, sizeof(out),
                                     nullptr) ==
              WeightLoadError::payload_truncated);

        const ManifestTensor* by_index = nullptr;
        CHECK(extract_tensor_by_weight_index(&manifest, payload, 18, 2, out,
                                             sizeof(out), &by_index,
                                             &copied) == WeightLoadError::none);
        CHECK(by_index && std::strcmp(by_index->name, "block1.layer0.layer") == 0);
        CHECK(copied == 6 && out[0] == 12 && out[5] == 17);
        CHECK(extract_tensor_by_weight_index(&manifest, payload, 18, 3, out,
                                             sizeof(out), nullptr, nullptr) ==
              WeightLoadError::parse_error);
    }
    // Declared offset disagreeing with sequential layout: refuse.
    {
        ParsedManifest mutated = manifest;  // shallow: arrays shared
        ManifestTensor saved = mutated.tensors[1];
        mutated.tensors[1].offset = 4;
        uint8_t out[16] = {};
        CHECK(extract_tensor_by_name(&mutated, payload, 18,
                                     "block0.layer0.layer", out, sizeof(out),
                                     nullptr) ==
              WeightLoadError::tensor_index_corrupt);
        mutated.tensors[1] = saved;
    }

    // Dimensions: rank 1/3/4; rank 3 must not read shape[3].
    {
        uint32_t c = 9, h = 9, w = 9, elements = 9;
        get_tensor_dimensions_from_manifest(w0, &c, &h, &w, &elements);
        CHECK(c == 4 && h == 1 && w == 1 && elements == 4);
        const ManifestTensor* w2 = find_tensor_by_name(&manifest, "block1.layer0.layer");
        CHECK(w2 && w2->shape_rank == 3);
        get_tensor_dimensions_from_manifest(w2, &c, &h, &w, &elements);
        CHECK(c == 3 && h == 1 && w == 2 && elements == 6);
        get_tensor_dimensions_from_manifest(input, &c, &h, &w, &elements);
        CHECK(c == 3 && h == 4 && w == 5 && elements == 60);
        get_tensor_dimensions_from_manifest(nullptr, &c, &h, &w, &elements);
        CHECK(c == 0 && elements == 0);
        get_tensor_dimensions_from_manifest(w0, nullptr, &h, &w, &elements);
    }

    // Tensor info extraction.
    {
        TensorInfo infos[8] = {};
        uint32_t count = 0;
        CHECK(extract_tensor_info(&manifest, infos, &count) ==
              WeightLoadError::none);
        CHECK(count == 3);
        CHECK(std::strcmp(infos[0].name, "block0.layer0.layer") == 0);
        CHECK(infos[0].format == TensorFormat::FP16);
        CHECK(infos[0].element_count == 4);
        CHECK(infos[0].is_weight && !infos[0].is_consumed);
    }

    // Conversion: same-format copies; FP16<->FP32 fails closed.
    {
        const uint8_t src[4] = {1, 2, 3, 4};
        uint8_t dst[4] = {};
        CHECK(convert_tensor_data(src, 4, TensorFormat::FP16, dst, 4,
                                  TensorFormat::FP16) == WeightLoadError::none);
        CHECK(std::memcmp(src, dst, 4) == 0);
        uint8_t dst_big[8] = {};
        CHECK(convert_tensor_data(src, 4, TensorFormat::FP16, dst_big, 8,
                                  TensorFormat::FP32) ==
              WeightLoadError::conversion_failed);
        CHECK(convert_tensor_data(src, 3, TensorFormat::FP16, dst, 4,
                                  TensorFormat::FP16) ==
              WeightLoadError::size_mismatch);
        CHECK(convert_tensor_data(src, 4, TensorFormat::UNKNOWN, dst, 4,
                                  TensorFormat::FP16) ==
              WeightLoadError::format_unknown);
        CHECK(convert_tensor_data(nullptr, 4, TensorFormat::FP16, dst, 4,
                                  TensorFormat::FP16) ==
              WeightLoadError::null_argument);
    }

    // Integrity bounds, including offset overflow.
    CHECK(verify_tensor_integrity(w0, weights_bin.data(), weights_bin.size()) ==
          WeightLoadError::none);
    {
        ManifestTensor huge = *w0;
        huge.offset = ~0ULL - 4;
        CHECK(verify_tensor_integrity(&huge, weights_bin.data(),
                                      weights_bin.size()) ==
              WeightLoadError::payload_truncated);
    }

    // Block/model loading into weight buffers.
    {
        uint8_t buf0[16] = {}, buf1[16] = {};
        BufferAllocation alloc0{}, alloc1{};
        alloc0.cpu_address = buf0; alloc0.size = sizeof(buf0); alloc0.valid = true;
        alloc1.cpu_address = buf1; alloc1.size = sizeof(buf1); alloc1.valid = true;
        const BufferAllocation* buffers[8] = {&alloc0, &alloc1, nullptr, nullptr,
                                              nullptr, nullptr, nullptr, nullptr};
        CHECK(load_block_weights_from_manifest(0, &manifest, weights_bin.data(),
                                               weights_bin.size(), buffers) ==
              WeightLoadError::none);
        CHECK(buf0[0] == 0 && buf0[7] == 7);
        CHECK(buf1[0] == 8 && buf1[3] == 11);
        // Needed buffer missing: fail, do not skip silently.
        const BufferAllocation* missing[8] = {&alloc0, nullptr, nullptr, nullptr,
                                              nullptr, nullptr, nullptr, nullptr};
        CHECK(load_block_weights_from_manifest(0, &manifest, weights_bin.data(),
                                               weights_bin.size(), missing) ==
              WeightLoadError::weight_buffer_null);

        NeuralBlockGraph graph = {};
        graph.node_count = 3;
        graph.nodes[0].block_id = 0;
        graph.nodes[1].block_id = 1;
        graph.nodes[2].block_id = 0;  // duplicate node, loaded once
        WeightLoadConfig config = {};
        config.manifest = &manifest;
        config.weights_data = weights_bin.data();
        config.weights_size = weights_bin.size();
        config.block_graph = &graph;
        for (int i = 0; i < 8; ++i) config.weight_buffers[i] = buffers[i];
        const WeightLoadResult result = load_weights_from_manifest(&config);
        CHECK(result.success);
        CHECK(result.weights_loaded == 3);
        CHECK(result.blocks_with_weights == 2);
        CHECK(result.bytes_copied == 18);

        CHECK(load_node_weights(1, &manifest, weights_bin.data(),
                                weights_bin.size(), buffers, &graph) ==
              WeightLoadError::none);
        CHECK(load_node_weights(99, &manifest, weights_bin.data(),
                                weights_bin.size(), buffers, &graph) ==
              WeightLoadError::parse_error);
    }
    // More weight tensors in a block than buffers: fail, no wrap-overwrite.
    {
        ManifestTensor tensors[9] = {};
        for (int i = 0; i < 9; ++i) {
            std::snprintf(tensors[i].name, sizeof(tensors[i].name),
                          "block5.layer%d.layer", i);
            tensors[i].offset = static_cast<uint64_t>(i);
            tensors[i].size = 1;
            tensors[i].block_id = 5;
            tensors[i].is_weight = true;
        }
        ParsedManifest m = {};
        m.tensors = tensors;
        m.tensor_count = 9;
        m.info.total_weights_size = 9;
        std::vector<uint8_t> data(5512 + 9, 0xAB);
        uint8_t storage[8] = {};
        BufferAllocation allocs[8] = {};
        const BufferAllocation* buffers[8];
        for (int i = 0; i < 8; ++i) {
            allocs[i].cpu_address = &storage[i];
            allocs[i].size = 1;
            allocs[i].valid = true;
            buffers[i] = &allocs[i];
        }
        CHECK(load_block_weights_from_manifest(5, &m, data.data(), data.size(),
                                               buffers) ==
              WeightLoadError::buffer_too_small);
    }

    // Whole-directory load.
    {
        ParsedManifest m = {};
        uint8_t* data = nullptr;
        size_t size = 0;
        CHECK(load_model_from_directory(dir.string().c_str(), &m, &data, &size) ==
              WeightLoadError::none);
        CHECK(data != nullptr && size == weights_bin.size());
        CHECK(validate_weights_file(weights_path.string().c_str(), &m) ==
              WeightLoadError::none);
        std::free(data);
        free_parsed_manifest(&m);
    }

    free_parsed_manifest(&manifest);
    fs::remove_all(dir, ec);

    if (g_failures != 0) {
        std::cerr << g_failures << " weight loader check(s) FAILED" << std::endl;
        return 1;
    }
    std::cout << "ALL WEIGHT LOADER TESTS PASSED" << std::endl;
    return 0;
}
