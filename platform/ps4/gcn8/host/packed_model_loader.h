#ifndef PNE_GCN8_PACKED_MODEL_LOADER_H
#define PNE_GCN8_PACKED_MODEL_LOADER_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace pne::gcn8 {

// Fail-closed loader for the audited DLSS-NR model container
// "PNE-exported-DLSSNR-packed-v1" (docs/DLSSNR_310_8_3_LAYOUT_AUDIT.md).
//
// This mirrors tools/validate_model_manifest.py, the Python validator
// that was run against the real export: an external manifest.json with
// format/totals/stages[]/tensors[], stage files under <manifest-dir>/model/,
// each stage a raw packed payload (no in-file header or index: the 153
// tensor slices exactly cover the 147,683,778-byte stage), located purely
// by stageOffset/byteLength. Container/slice integrity only; this does
// not infer tensor shapes or prove semantic compatibility or inference.
//
// Deliberate divergences from the Python defaults, all stricter:
// - require_full_coverage defaults to true here (Python: opt-in flag),
//   because the audited export has zero unreferenced bytes; a gap means
//   the file is not that export. Callers may opt out explicitly.
// - Duplicate JSON object keys, lone \u surrogates, non-ASCII digits in
//   tensor names, integers above uint64 and JSON nesting deeper than 64
//   are rejected (Python tolerates or arbitrary-precision-parses them).
//
// The legacy loader in platform/ps4/gcn8/ps4/weight_parser.cpp expects a
// different, invented manifest/weights.bin format (105 blocks, 5,512-byte
// header) and must NOT be fed a packed-v1 export, nor this loader a
// models/test/weights.bin: that file is 147,695,410 bytes with a resource
// SHA-256, not the packed stage (147,683,778 bytes, its own SHA-256), so
// it fails the exact-size / SHA-256 checks below, as it should.

inline constexpr const char* kPackedModelFormat =
    "PNE-exported-DLSSNR-packed-v1";

// Audited DLSS-NR 310.8.3 export identity
// (docs/DLSSNR_310_8_3_LAYOUT_AUDIT.md). A generic packed-v1 load only
// proves a manifest is self-consistent; production neural work must
// use audited_dlssnr_packed_model_options() so a different (or
// synthetic) export cannot pass by declaring its own size/SHA-256.
inline constexpr std::uint64_t kAuditedDlssnrBlockCount = 71;
inline constexpr std::uint64_t kAuditedDlssnrTensorCount = 153;
inline constexpr std::uint64_t kAuditedDlssnrStageBytes = 147683778ull;
inline constexpr const char* kAuditedDlssnrStageSha256 =
    "37a293b5b781b9351a8b4b5fbeb2ff68fbd8a84891378950812ff3b99d161116";
// Known file on the owner's PC (models/test/weights.bin, inventoried
// 2026-12-09): this is the source resource, NOT the packed stage.
// Its size/SHA-256 must never satisfy the audited profile:
// 147695410 - 147683778 = 11632 = 5512 (legacy header) + 153*40
// (hypothesised per-record metadata; unproven, see
// docs/NEURAL_EVIDENCE_GATES.md).
inline constexpr std::uint64_t kKnownWeightsBinBytes = 147695410ull;
inline constexpr const char* kKnownWeightsBinSha256 =
    "836f445d06ecd2e59bb9f17b84b91c143396fd76ccda1c9dc7fe81d5edd548f4";

enum class PackedModelError : std::uint8_t {
    none,
    null_argument,
    manifest_unreadable,
    manifest_parse,
    format_mismatch,
    invalid_totals,
    block_count_mismatch,
    tensor_count_mismatch,
    invalid_stages,
    duplicate_stage,
    unsafe_stage_path,
    stage_missing_or_symlink,
    invalid_stage_size,
    invalid_sha256,
    stage_size_mismatch,
    sha256_mismatch,
    invalid_tensors,
    invalid_tensor_name,
    duplicate_tensor,
    tensor_metadata_mismatch,
    unknown_stage,
    slice_out_of_bounds,
    missing_block,
    overlapping_slice,
    unreferenced_bytes,
    inventory_unreadable,
    inventory_parse,
    inventory_mismatch,
    reference_layout_mismatch,
    audited_export_mismatch,
    io_error,
};

const char* packed_model_error_string(PackedModelError error) noexcept;

// Lowercase hex SHA-256 of a byte buffer (data may be null only when
// size is 0). Exposed so callers/tests can pin the implementation.
std::string packed_model_sha256_hex(const std::uint8_t* data,
                                    std::size_t size);

struct PackedStage {
    std::string id;
    std::string file;  // manifest-relative path under model/
    std::uint64_t packed_byte_length = 0;
    std::string sha256;  // verified against data before success
    std::uint64_t unreferenced_bytes = 0;
    std::vector<std::uint8_t> data;
};

struct PackedTensor {
    std::string name;       // block<B>.layer<L>.<parameter>
    std::uint64_t block = 0;
    std::uint64_t layer = 0;
    std::string parameter;
    std::string stage;      // stage id
    std::uint64_t stage_offset = 0;
    std::uint64_t byte_length = 0;
};

struct PackedModel {
    std::uint64_t block_count = 0;
    std::vector<PackedStage> stages;
    std::vector<PackedTensor> tensors;
    std::uint64_t tensor_payload_bytes = 0;
    bool inventory_compared = false;
    bool reference_layout_checked = false;
    // Set only by a successful load under the audited profile.
    // A generic self-consistent load leaves this false; see
    // packed_model_verify_audited_export() for re-validation.
    bool audited_export_verified = false;
    std::uint64_t reference_consumed_records = 0;
    std::vector<std::string> reference_unread_names;

    const PackedTensor* find_tensor(const std::string& name) const noexcept;
    // Pointer into the owning stage's verified bytes, or nullptr.
    // Bounds are re-checked; *out_size (if given) gets byte_length.
    const std::uint8_t* tensor_data(const PackedTensor& tensor,
                                    std::size_t* out_size) const noexcept;
};

struct PackedModelOptions {
    bool has_expected_blocks = false;
    std::uint64_t expected_blocks = 0;
    bool has_expected_tensors = false;
    std::uint64_t expected_tensors = 0;
    bool require_full_coverage = true;
    bool check_reference_layout = false;
    // Pin to the audited 310.8.3 export: 71 blocks, 153 tensors,
    // reference layout, full coverage, exactly one stage of
    // kAuditedDlssnrStageBytes with kAuditedDlssnrStageSha256.
    // Implies the checks above regardless of the other fields.
    bool require_audited_dlssnr_export = false;
    // Optional source-inventory JSON (records[] name/payload_bytes),
    // compared exactly against the manifest tensors, as in Python.
    const char* inventory_path = nullptr;
};

// Strict options for the audited export; the only profile neural
// dispatch may be built on. Still container identity only: it does
// not prove tensor semantics, upsample math, or PS4 execution.
PackedModelOptions audited_dlssnr_packed_model_options();

// Re-validate, at the point of use, that a loaded model is the
// audited export: audited-profile flag, 71/153 counts, reference
// layout (145 consumed + 8 unread), full coverage, and the one
// stage's size/SHA-256 recomputed from the in-memory bytes (so a
// generic load, a forged flag, or post-load mutation fails).
// Container identity only: still no tensor semantics, upsample
// math, PS4 loading path, or GPU execution is proven by this.
bool packed_model_verify_audited_export(const PackedModel& model);

// Load and fully validate a packed-v1 manifest and its stage files.
// On any failure *out is cleared (no partial model) and, when
// error_detail is given, it receives a human-readable reason.
PackedModelError load_packed_model(
    const char* manifest_path, const PackedModelOptions& options,
    PackedModel* out, std::string* error_detail = nullptr);

// Expected record byte lengths from the reference graph layout, ported
// from validate_model_manifest.py:reference_layout_sizes() (153 records,
// 71 blocks). Used only when check_reference_layout is set.
std::vector<std::pair<std::string, std::uint64_t>>
packed_reference_layout_sizes();

}  // namespace pne::gcn8

#endif  // PNE_GCN8_PACKED_MODEL_LOADER_H
