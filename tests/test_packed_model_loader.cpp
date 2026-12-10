// Host tests for the packed-v1 model loader
// (platform/ps4/gcn8/host/packed_model_loader.*), mirroring
// tools/tests/test_validate_model_manifest.py plus strict-JSON and
// reference-layout cases. Synthetic fixtures only: no real model files.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "packed_model_loader.h"

using namespace pne::gcn8;
namespace fs = std::filesystem;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::fprintf(stderr, "CHECK failed %s:%d: %s\n", __FILE__,  \
                         __LINE__, #cond);                              \
            std::abort();                                               \
        }                                                               \
    } while (0)

namespace {

// sha256("0123456789abcdef")
const char* kPayload = "0123456789abcdef";
const char* kPayloadSha =
    "9f9f5111f7b27a781f1f1ddde5ebc2dd2b796bfc7365c9c28b548e564176929f";

struct Fixture {
    fs::path root;
    fs::path manifest_path;
    explicit Fixture(const char* name) {
        root = fs::temp_directory_path() / name;
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root / "model" / "stages");
        manifest_path = root / "manifest.json";
        write_stage(kPayload);
        write_manifest(manifest());
    }
    ~Fixture() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void write_stage(const std::string& bytes) {
        std::ofstream out(root / "model" / "stages" / "s00.bin",
                          std::ios::binary);
        out << bytes;
    }
    void write_manifest(const std::string& text) {
        std::ofstream out(manifest_path, std::ios::binary);
        out << text;
    }
    std::string manifest() const {
        return std::string(
                   "{\"format\":\"PNE-exported-DLSSNR-packed-v1\","
                   "\"totals\":{\"blockCount\":1},"
                   "\"stages\":[{\"id\":\"s00\",\"file\":\"stages/s00.bin\","
                   "\"packedByteLength\":16,\"sha256\":\"") +
               kPayloadSha +
               "\"}],"
               "\"tensors\":["
               "{\"name\":\"block0.layer0.layer\",\"block\":0,\"layer\":0,"
               "\"parameter\":\"layer\",\"stage\":\"s00\",\"stageOffset\":0,"
               "\"byteLength\":8},"
               "{\"name\":\"block0.layer1.layer\",\"block\":0,\"layer\":1,"
               "\"parameter\":\"layer\",\"stage\":\"s00\",\"stageOffset\":8,"
               "\"byteLength\":8}]}";
    }
    PackedModelError load(PackedModel* model,
                          const PackedModelOptions& options = {}) {
        std::string detail;
        const PackedModelError error = load_packed_model(
            manifest_path.string().c_str(), options, model, &detail);
        if (error != PackedModelError::none)
            std::fprintf(stderr, "  load error: %s (%s)\n",
                         packed_model_error_string(error), detail.c_str());
        return error;
    }
    // Rewrite the manifest with one exact replacement, expect failure.
    void expect_invalid(const std::string& from, const std::string& to,
                        PackedModelError expected,
                        const PackedModelOptions& options = {}) {
        std::string text = manifest();
        const std::size_t pos = text.find(from);
        CHECK(pos != std::string::npos);
        text.replace(pos, from.size(), to);
        write_manifest(text);
        PackedModel model;
        model.block_count = 999;  // must be cleared on failure
        CHECK(load(&model, options) == expected);
        CHECK(model.block_count == 0 && model.tensors.empty() &&
              model.stages.empty());
    }
};

void test_sha256_vectors() {
    CHECK(packed_model_sha256_hex(nullptr, 0) ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    const auto* abc = reinterpret_cast<const std::uint8_t*>("abc");
    CHECK(packed_model_sha256_hex(abc, 3) ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    // 56-byte FIPS vector: exercises the padding boundary.
    const char* msg =
        "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    CHECK(packed_model_sha256_hex(
              reinterpret_cast<const std::uint8_t*>(msg), 56) ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    CHECK(packed_model_sha256_hex(
              reinterpret_cast<const std::uint8_t*>(kPayload), 16) ==
          kPayloadSha);
}

void test_valid_load() {
    Fixture f("pne-packed-valid");
    PackedModel model;
    PackedModelOptions options;
    options.has_expected_blocks = true;
    options.expected_blocks = 1;
    options.has_expected_tensors = true;
    options.expected_tensors = 2;
    CHECK(f.load(&model, options) == PackedModelError::none);
    CHECK(model.block_count == 1);
    CHECK(model.stages.size() == 1 && model.tensors.size() == 2);
    CHECK(model.tensor_payload_bytes == 16);
    CHECK(model.stages[0].unreferenced_bytes == 0);
    const PackedTensor* tensor = model.find_tensor("block0.layer1.layer");
    CHECK(tensor != nullptr);
    std::size_t size = 0;
    const std::uint8_t* data = model.tensor_data(*tensor, &size);
    CHECK(data != nullptr && size == 8);
    CHECK(std::string(reinterpret_cast<const char*>(data), size) ==
          "89abcdef");
    CHECK(model.find_tensor("block0.layer2.layer") == nullptr);

    // Unknown extra fields are ignored, as in the Python validator,
    // and \u escapes decode before comparison.
    std::string text = f.manifest();
    text.replace(text.find("\"totals\""), 8,
                 "\"extra\":{\"nested\":[1,2.5,true,null]},\"totals\"");
    text.replace(text.find("\"parameter\":\"layer\""), 19,
                 "\"parameter\":\"lay\\u0065r\"");
    f.write_manifest(text);
    CHECK(f.load(&model) == PackedModelError::none);
}

void test_inventory() {
    Fixture f("pne-packed-inventory");
    const fs::path inventory = f.root / "inventory.json";
    {
        std::ofstream out(inventory);
        out << "{\"records\":[{\"name\":\"block0.layer0.layer\","
               "\"payload_bytes\":8},{\"name\":\"block0.layer1.layer\","
               "\"payload_bytes\":8}]}";
    }
    PackedModel model;
    PackedModelOptions options;
    options.inventory_path = inventory.string().c_str();
    // inventory_path must outlive the call: keep the string alive.
    const std::string inventory_str = inventory.string();
    options.inventory_path = inventory_str.c_str();
    CHECK(f.load(&model, options) == PackedModelError::none);
    CHECK(model.inventory_compared);

    {
        std::ofstream out(inventory);
        out << "{\"records\":[{\"name\":\"block0.layer0.layer\","
               "\"payload_bytes\":7},{\"name\":\"block0.layer1.layer\","
               "\"payload_bytes\":8}]}";
    }
    CHECK(f.load(&model, options) ==
          PackedModelError::inventory_mismatch);
    {
        std::ofstream out(inventory);
        out << "{\"records\":[{\"name\":\"block0.layer0.layer\","
               "\"payload_bytes\":8},{\"name\":\"block0.layer0.layer\","
               "\"payload_bytes\":8}]}";
    }
    CHECK(f.load(&model, options) == PackedModelError::inventory_parse);
    options.inventory_path = "/nonexistent/inventory.json";
    CHECK(f.load(&model, options) ==
          PackedModelError::inventory_unreadable);
}

void test_manifest_rejections() {
    Fixture f("pne-packed-manifest");
    PackedModel model;
    CHECK(load_packed_model(nullptr, {}, &model) ==
          PackedModelError::null_argument);
    CHECK(load_packed_model(f.manifest_path.string().c_str(), {},
                            nullptr) == PackedModelError::null_argument);
    CHECK(load_packed_model("/nonexistent/manifest.json", {}, &model) ==
          PackedModelError::manifest_unreadable);

    f.expect_invalid("PNE-exported-DLSSNR-packed-v1", "something-else",
                     PackedModelError::format_mismatch);
    f.expect_invalid("\"blockCount\":1", "\"blockCount\":0",
                     PackedModelError::invalid_totals);
    f.expect_invalid("\"blockCount\":1", "\"blockCount\":1.0",
                     PackedModelError::invalid_totals);
    f.expect_invalid("\"blockCount\":1", "\"blockCount\":true",
                     PackedModelError::invalid_totals);
    f.expect_invalid("\"blockCount\":1", "\"blockCount\":\"1\"",
                     PackedModelError::invalid_totals);
    f.expect_invalid("\"blockCount\":1", "\"blockCount\":-1",
                     PackedModelError::invalid_totals);
    f.expect_invalid("\"blockCount\":1",
                     "\"blockCount\":18446744073709551616",
                     PackedModelError::invalid_totals);
    // Missing block coverage (blockCount 2, only block0 tensors).
    f.expect_invalid("\"blockCount\":1", "\"blockCount\":2",
                     PackedModelError::missing_block);

    PackedModelOptions options;
    options.has_expected_blocks = true;
    options.expected_blocks = 71;
    f.expect_invalid("\"blockCount\":1", "\"blockCount\":1",
                     PackedModelError::block_count_mismatch, options);
    options = PackedModelOptions{};
    options.has_expected_tensors = true;
    options.expected_tensors = 153;
    f.expect_invalid("\"blockCount\":1", "\"blockCount\":1",
                     PackedModelError::tensor_count_mismatch, options);
}

void test_strict_json_rejections() {
    Fixture f("pne-packed-json");
    PackedModel model;
    auto expect_parse_error = [&](const std::string& text) {
        f.write_manifest(text);
        CHECK(f.load(&model) == PackedModelError::manifest_parse);
    };
    expect_parse_error(f.manifest() + " garbage");
    expect_parse_error(f.manifest() + ",");
    expect_parse_error("{\"format\":\"x\",\"format\":\"y\"}");
    expect_parse_error("{'format':'x'}");
    expect_parse_error("{\"format\":NaN}");
    expect_parse_error("{\"format\":\"a\tb\"}");  // raw control char
    expect_parse_error("{\"format\":\"\\ud800\"}");  // lone surrogate
    expect_parse_error("{\"format\":\"\\x41\"}");
    expect_parse_error("[1,2,3]");  // not an object
    expect_parse_error(std::string("\xef\xbb\xbf") + f.manifest());  // BOM
    std::string invalid_utf8 = f.manifest();
    invalid_utf8[2] = static_cast<char>(0xFF);
    expect_parse_error(invalid_utf8);
    std::string deep = "{\"a\":";
    for (int i = 0; i < 100; ++i) deep += "[";
    expect_parse_error(deep);
}

void test_stage_rejections() {
    Fixture f("pne-packed-stage");
    PackedModel model;

    f.expect_invalid("\"stages/s00.bin\"", "\"../../bad\"",
                     PackedModelError::unsafe_stage_path);
    f.expect_invalid("\"stages/s00.bin\"", "\"/etc/passwd\"",
                     PackedModelError::unsafe_stage_path);
    f.expect_invalid("\"stages/s00.bin\"", "\"stages\\\\s00.bin\"",
                     PackedModelError::unsafe_stage_path);
    f.expect_invalid("\"stages/s00.bin\"", "\"C:/s00.bin\"",
                     PackedModelError::unsafe_stage_path);
    f.expect_invalid("\"stages/s00.bin\"", "\"stages//s00.bin\"",
                     PackedModelError::unsafe_stage_path);
    f.expect_invalid("\"stages/s00.bin\"", "\"./stages/s00.bin\"",
                     PackedModelError::unsafe_stage_path);
    f.expect_invalid("\"stages/s00.bin\"", "\"stages/missing.bin\"",
                     PackedModelError::stage_missing_or_symlink);
    f.expect_invalid("\"packedByteLength\":16", "\"packedByteLength\":0",
                     PackedModelError::invalid_stage_size);
    f.expect_invalid("\"packedByteLength\":16", "\"packedByteLength\":15",
                     PackedModelError::stage_size_mismatch);
    f.expect_invalid("\"packedByteLength\":16", "\"packedByteLength\":17",
                     PackedModelError::stage_size_mismatch);
    f.expect_invalid(kPayloadSha, std::string(64, '0'),
                     PackedModelError::sha256_mismatch);
    f.expect_invalid(kPayloadSha,
                     "9F9F5111F7B27A781F1F1DDDE5EBC2DD2B796BFC7365C9C28B548E"
                     "564176929F",
                     PackedModelError::invalid_sha256);
    f.expect_invalid(kPayloadSha, "abcd",
                     PackedModelError::invalid_sha256);

    // Duplicate stage id.
    {
        std::string text = f.manifest();
        const std::string stage =
            "{\"id\":\"s00\",\"file\":\"stages/s00.bin\","
            "\"packedByteLength\":16,\"sha256\":\"" +
            std::string(kPayloadSha) + "\"}";
        text.replace(text.find(stage), stage.size(),
                     stage + "," + stage);
        f.write_manifest(text);
        CHECK(f.load(&model) == PackedModelError::duplicate_stage);
    }
    // Empty stages array.
    f.expect_invalid(
        "\"stages\":[{\"id\":\"s00\",\"file\":\"stages/s00.bin\","
        "\"packedByteLength\":16,\"sha256\":\"" +
            std::string(kPayloadSha) + "\"}]",
        "\"stages\":[]", PackedModelError::invalid_stages);

    // A weights.bin-like file (header/prefix bytes around the payload,
    // resource hash instead of the packed hash) must not load as a stage:
    // exact size rejects it before the hash is even consulted.
    f.write_manifest(f.manifest());
    f.write_stage(std::string(40, '\x01') + kPayload);
    CHECK(f.load(&model) == PackedModelError::stage_size_mismatch);
    // Same size, different bytes (e.g. hash of another file): SHA rejects.
    f.write_stage("0123456789abcdeX");
    CHECK(f.load(&model) == PackedModelError::sha256_mismatch);
    f.write_stage(kPayload);

    // Symlinked stage file is rejected even if it points inside model/.
    std::error_code ec;
    fs::remove(f.root / "model" / "stages" / "s00.bin", ec);
    fs::create_symlink(f.root / "model" / "stages" / "real.bin",
                       f.root / "model" / "stages" / "s00.bin", ec);
    CHECK(!ec);
    {
        std::ofstream out(f.root / "model" / "stages" / "real.bin",
                          std::ios::binary);
        out << kPayload;
    }
    CHECK(f.load(&model) == PackedModelError::stage_missing_or_symlink);
    fs::remove(f.root / "model" / "stages" / "s00.bin", ec);
    f.write_stage(kPayload);

    // Symlinked directory escaping model/ is rejected by resolution.
    const fs::path outside = f.root / "outside";
    fs::create_directories(outside);
    {
        std::ofstream out(outside / "s00.bin", std::ios::binary);
        out << kPayload;
    }
    fs::create_directory_symlink(outside, f.root / "model" / "link", ec);
    CHECK(!ec);
    f.expect_invalid("\"stages/s00.bin\"", "\"link/s00.bin\"",
                     PackedModelError::unsafe_stage_path);
}

void test_tensor_rejections() {
    Fixture f("pne-packed-tensor");
    PackedModel model;

    f.expect_invalid("\"name\":\"block0.layer1.layer\"",
                     "\"name\":\"block0.layer0.layer\"",
                     PackedModelError::duplicate_tensor);
    f.expect_invalid("\"name\":\"block0.layer1.layer\"",
                     "\"name\":\"block0.layer1\"",
                     PackedModelError::invalid_tensor_name);
    f.expect_invalid("\"name\":\"block0.layer1.layer\"",
                     "\"name\":\"block0.layer1.layer.extra\"",
                     PackedModelError::invalid_tensor_name);
    f.expect_invalid("\"name\":\"block0.layer1.layer\"",
                     "\"name\":\"Block0.layer1.layer\"",
                     PackedModelError::invalid_tensor_name);
    f.expect_invalid("\"block\":0,\"layer\":1", "\"block\":1,\"layer\":1",
                     PackedModelError::tensor_metadata_mismatch);
    f.expect_invalid("\"block\":0,\"layer\":1", "\"block\":0,\"layer\":2",
                     PackedModelError::tensor_metadata_mismatch);
    f.expect_invalid("\"parameter\":\"layer\",\"stage\":\"s00\","
                     "\"stageOffset\":8",
                     "\"parameter\":\"weight\",\"stage\":\"s00\","
                     "\"stageOffset\":8",
                     PackedModelError::tensor_metadata_mismatch);
    f.expect_invalid("\"stage\":\"s00\",\"stageOffset\":8",
                     "\"stage\":\"nope\",\"stageOffset\":8",
                     PackedModelError::unknown_stage);
    f.expect_invalid("\"stageOffset\":8,\"byteLength\":8",
                     "\"stageOffset\":15,\"byteLength\":8",
                     PackedModelError::slice_out_of_bounds);
    f.expect_invalid("\"stageOffset\":8,\"byteLength\":8",
                     "\"stageOffset\":8,\"byteLength\":0",
                     PackedModelError::slice_out_of_bounds);
    f.expect_invalid(
        "\"stageOffset\":8,\"byteLength\":8",
        "\"stageOffset\":18446744073709551615,\"byteLength\":8",
        PackedModelError::slice_out_of_bounds);
    f.expect_invalid("\"stageOffset\":8,\"byteLength\":8",
                     "\"stageOffset\":7,\"byteLength\":8",
                     PackedModelError::overlapping_slice);
    // Gap: rejected by default (full coverage), allowed only on opt-out.
    f.expect_invalid("\"stageOffset\":8,\"byteLength\":8",
                     "\"stageOffset\":9,\"byteLength\":7",
                     PackedModelError::unreferenced_bytes);
    {
        std::string text = f.manifest();
        const std::string from = "\"stageOffset\":8,\"byteLength\":8";
        text.replace(text.find(from), from.size(),
                     "\"stageOffset\":9,\"byteLength\":7");
        f.write_manifest(text);
        PackedModelOptions options;
        options.require_full_coverage = false;
        CHECK(f.load(&model, options) == PackedModelError::none);
        CHECK(model.stages[0].unreferenced_bytes == 1);
    }
    // Trailing unreferenced bytes are also a gap.
    f.expect_invalid("\"stageOffset\":8,\"byteLength\":8",
                     "\"stageOffset\":8,\"byteLength\":7",
                     PackedModelError::unreferenced_bytes);
    // Empty tensors array.
    {
        std::string text = f.manifest();
        const std::size_t begin = text.find("\"tensors\":[");
        text.replace(begin, text.size() - begin - 1, "\"tensors\":[]");
        f.write_manifest(text);
        CHECK(f.load(&model) == PackedModelError::invalid_tensors);
    }
}

void test_reference_layout() {
    const auto sizes = packed_reference_layout_sizes();
    CHECK(sizes.size() == 153);
    std::uint64_t total = 0;
    std::map<std::string, std::uint64_t> by_name(sizes.begin(),
                                                 sizes.end());
    for (const auto& entry : sizes) total += entry.second;
    // The audited packed stage size: slices exactly cover it.
    CHECK(total == 147683778ull);
    CHECK(by_name["block0.layer0.layer"] == 21696);
    CHECK(by_name["block31.layer3.layer"] == 2);
    CHECK(by_name["block70.layer0.blend_scale"] == 2);

    // The small synthetic manifest is not the reference layout.
    Fixture small("pne-packed-ref-small");
    PackedModel model;
    PackedModelOptions options;
    options.check_reference_layout = true;
    CHECK(small.load(&model, options) ==
          PackedModelError::reference_layout_mismatch);
}

// Full-size synthetic packed-v1 export built from the reference layout
// table: 71 blocks, 153 tensors, one stage, exact coverage. Proves the
// loader accepts the shape of the real export without the real files.
void test_reference_sized_export() {
    Fixture f("pne-packed-ref-full");
    const auto sizes = packed_reference_layout_sizes();
    std::uint64_t total = 0;
    for (const auto& entry : sizes) total += entry.second;

    std::vector<std::uint8_t> payload(static_cast<std::size_t>(total), 0);
    for (std::size_t i = 0; i < payload.size(); i += 4096)
        payload[i] = static_cast<std::uint8_t>(i >> 12);
    {
        std::ofstream out(f.root / "model" / "stages" / "s00.bin",
                          std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }
    const std::string sha =
        packed_model_sha256_hex(payload.data(), payload.size());
    payload.clear();
    payload.shrink_to_fit();

    // corrupt: first tensor +1 byte, last -1, offsets shifted, so size,
    // hash and coverage still pass and only the reference layout fails.
    auto build_manifest = [&](bool corrupt) {
        std::string text =
            "{\"format\":\"PNE-exported-DLSSNR-packed-v1\","
            "\"totals\":{\"blockCount\":71},"
            "\"stages\":[{\"id\":\"s00\",\"file\":\"stages/s00.bin\","
            "\"packedByteLength\":" +
            std::to_string(total) + ",\"sha256\":\"" + sha + "\"}],"
            "\"tensors\":[";
        std::uint64_t offset = 0;
        for (std::size_t i = 0; i < sizes.size(); ++i) {
            const std::string& name = sizes[i].first;
            std::uint64_t length = sizes[i].second;
            if (corrupt && i == 0) length += 1;
            if (corrupt && i == sizes.size() - 1) length -= 1;
            const std::size_t dot1 = name.find('.');
            const std::size_t dot2 = name.find('.', dot1 + 1);
            const std::string block = name.substr(5, dot1 - 5);
            const std::string layer =
                name.substr(dot1 + 6, dot2 - dot1 - 6);
            const std::string parameter = name.substr(dot2 + 1);
            if (i != 0) text += ",";
            text += "{\"name\":\"" + name + "\",\"block\":" + block +
                    ",\"layer\":" + layer + ",\"parameter\":\"" +
                    parameter + "\",\"stage\":\"s00\",\"stageOffset\":" +
                    std::to_string(offset) + ",\"byteLength\":" +
                    std::to_string(length) + "}";
            offset += length;
        }
        text += "]}";
        return text;
    };

    PackedModel model;
    PackedModelOptions options;
    options.has_expected_blocks = true;
    options.expected_blocks = 71;
    options.has_expected_tensors = true;
    options.expected_tensors = 153;
    options.check_reference_layout = true;

    f.write_manifest(build_manifest(false));
    CHECK(f.load(&model, options) == PackedModelError::none);
    CHECK(model.block_count == 71 && model.tensors.size() == 153);
    CHECK(model.tensor_payload_bytes == 147683778ull);
    CHECK(model.stages[0].unreferenced_bytes == 0);
    CHECK(model.reference_layout_checked);
    CHECK(model.reference_consumed_records == 145);
    CHECK(model.reference_unread_names.size() == 8);
    CHECK(model.reference_unread_names.front() == "block31.layer3.layer");
    CHECK(model.reference_unread_names.back() == "block38.layer3.layer");
    // Reference-sized but generic load: not the audited export,
    // and forging the flag does not help (stage SHA-256 of the
    // synthetic bytes is not the pinned one).
    CHECK(!model.audited_export_verified);
    CHECK(!packed_model_verify_audited_export(model));
    model.audited_export_verified = true;
    CHECK(!packed_model_verify_audited_export(model));
    model = PackedModel{};
    CHECK(!packed_model_verify_audited_export(model));

    f.write_manifest(build_manifest(true));
    CHECK(f.load(&model, options) ==
          PackedModelError::reference_layout_mismatch);
}

void test_audited_profile() {
    // Pinned identity of the audited export vs the known PC file.
    CHECK(kAuditedDlssnrBlockCount == 71);
    CHECK(kAuditedDlssnrTensorCount == 153);
    CHECK(kAuditedDlssnrStageBytes == 147683778ull);
    CHECK(std::string(kAuditedDlssnrStageSha256) ==
          "37a293b5b781b9351a8b4b5fbeb2ff68fbd8a84891378950812ff3b99d161116");
    CHECK(kKnownWeightsBinBytes == 147695410ull);
    CHECK(std::string(kKnownWeightsBinSha256) ==
          "836f445d06ecd2e59bb9f17b84b91c143396fd76ccda1c9dc7fe81d5edd548f4");
    CHECK(kKnownWeightsBinBytes - kAuditedDlssnrStageBytes ==
          5512ull + 153ull * 40ull);
    const PackedModelOptions audited =
        audited_dlssnr_packed_model_options();
    CHECK(audited.require_audited_dlssnr_export);
    CHECK(audited.check_reference_layout && audited.require_full_coverage);
    CHECK(audited.expected_blocks == 71 && audited.expected_tensors == 153);

    // A self-consistent synthetic export must not pass as audited,
    // and clearing the implied fields must not weaken the profile.
    Fixture f("pne-packed-audited");
    PackedModel model;
    CHECK(f.load(&model, audited) ==
          PackedModelError::block_count_mismatch);
    PackedModelOptions weakened;
    weakened.require_audited_dlssnr_export = true;
    weakened.require_full_coverage = false;
    CHECK(f.load(&model, weakened) ==
          PackedModelError::block_count_mismatch);

    // weights.bin identity declared as the stage: rejected by pin,
    // before any file read of that size is attempted.
    std::string text = f.manifest();
    const std::string from_blocks = "\"blockCount\":1";
    text.replace(text.find(from_blocks), from_blocks.size(),
                 "\"blockCount\":71");
    const std::string from_size = "\"packedByteLength\":16";
    text.replace(text.find(from_size), from_size.size(),
                 "\"packedByteLength\":" +
                     std::to_string(kKnownWeightsBinBytes));
    text.replace(text.find(kPayloadSha), std::string(kPayloadSha).size(),
                 kKnownWeightsBinSha256);
    f.write_manifest(text);
    CHECK(f.load(&model, audited) ==
          PackedModelError::audited_export_mismatch);
    CHECK(model.stages.empty() && model.tensors.empty());
}

}  // namespace

int main() {
    test_sha256_vectors();
    test_valid_load();
    test_inventory();
    test_manifest_rejections();
    test_strict_json_rejections();
    test_stage_rejections();
    test_tensor_rejections();
    test_reference_layout();
    test_reference_sized_export();
    test_audited_profile();
    std::printf("packed_model_loader: all checks passed\n");
    return 0;
}
