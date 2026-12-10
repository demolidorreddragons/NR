#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <utility>
#include <vector>

namespace pne::gcn8 {

// Forward declarations only: including block_graph.h/compute_pipeline.h
// here was circular (block_graph.h includes this header) and pulled PS4
// SDK headers into every consumer. Complete types are needed only by
// weight_parser.cpp, which includes those headers itself.
struct BufferAllocation;
struct NeuralBlockGraph;

// DLSS-NR 310.8.3 manifest format (from actual manifest.json)
// This matches the actual model manifest structure from models/test/manifest.json

// Manifest header info
struct ManifestInfo {
    uint32_t version_major;
    uint32_t version_minor;
    uint32_t version_patch;
    char model_name[64];
    char source_commit[64];
    uint64_t weights_sha256[4];  // 4x uint64 = 256 bits
    uint64_t total_weights_size;
    uint64_t max_intermediate_size;
    uint32_t max_dispatch_threads;
};

// Tensor entry from manifest (matches manifest.json structure)
struct ManifestTensor {
    char name[128];
    uint64_t offset;
    uint64_t size;
    char dtype[32];      // "float16"
    char layout[32];     // "nchw"
    uint32_t shape[4];
    uint32_t shape_rank; // number of dimensions (1-4)
    int32_t block_id;
    bool is_input;
    bool is_output;
    bool is_weight;
    bool is_intermediate;
};

// Block definition from manifest
struct ManifestBlock {
    char name[64];
    char op_type[32];    // "Conv", "Attention", "Linear", "LayerNorm", "Input", "Output"
    int32_t block_id;
    char input_names[16][128];  // max 16 inputs
    uint32_t input_count;
    char output_names[16][128]; // max 16 outputs
    uint32_t output_count;
};

// Topological order entry
struct ManifestTopoEntry {
    int32_t node_id;
};

// Parsed manifest structure
struct ParsedManifest {
    ManifestInfo info;
    ManifestTensor* tensors;
    uint32_t tensor_count;
    ManifestBlock* blocks;
    uint32_t block_count;
    int32_t* topo_order;
    uint32_t topo_count;
};

// NOTE: no PackedStageHeader/TensorIndexEntry container is declared
// here. The audited packed stage (docs/DLSSNR_310_8_3_LAYOUT_AUDIT.md)
// is 147,683,778 raw payload bytes whose 153 tensor slices exactly
// cover the file with zero unreferenced bytes, i.e. it carries no
// in-file header or index table. The earlier invented container
// structs/loader were removed rather than validated against a format
// that does not exist; tensor location comes from the manifest.
// The fail-closed packed-v1 loader is
// platform/ps4/gcn8/host/packed_model_loader.h (mirror of
// tools/validate_model_manifest.py). The ParsedManifest/weights.bin
// declarations below are the legacy, incompatible format (105 blocks,
// invented 5,512-byte header) still referenced by neural_inference /
// block_graph; do not feed either loader the other's files.

// weights.bin header entry (after name) - 24 bytes
struct WeightsBinEntry {
    uint32_t size;           // Tensor size in bytes
    uint32_t size2;          // Duplicate of size?
    uint32_t flags;          // Flags (0x54e8 for first entry)
    uint8_t dtype;           // Data type
    uint8_t layout;          // Layout
    uint16_t shape_info;     // Shape info
    uint16_t pad;            // Padding
    uint32_t reserved2;      // Reserved
};

// Weight loading configuration
struct WeightLoadConfig {
    const ParsedManifest* manifest = nullptr;
    const uint8_t* weights_data = nullptr;  // Raw weights.bin data
    size_t weights_size = 0;
    const BufferAllocation* weight_buffers[8] = {nullptr};  // Bindings 3-10
    const NeuralBlockGraph* block_graph = nullptr;
    bool verify_sha256 = true;
};

// Weight loading result
struct WeightLoadResult {
    bool success = false;
    uint32_t weights_loaded = 0;
    uint64_t bytes_copied = 0;
    char error_message[256] = {0};
    uint32_t blocks_with_weights = 0;
};

// Tensor format info
enum class TensorFormat {
    FP32,        // 4 bytes per element
    FP16,        // 2 bytes per element
    E4M3,        // 1 byte per element (FP8 E4M3)
    INT32,       // 4 bytes per element
    UINT8,       // 1 byte per element
    UNKNOWN
};

struct TensorInfo {
    char name[128];
    uint32_t block_id;
    uint32_t layer_id;
    char parameter_name[64];
    TensorFormat format = TensorFormat::UNKNOWN;
    uint32_t element_count = 0;
    uint32_t channels = 0;
    uint32_t height = 0;
    uint32_t width = 0;
    bool is_weight = false;
    bool is_consumed = false;
};

// Error codes
enum class WeightLoadError {
    none,
    invalid_header,
    invalid_magic,
    version_mismatch,
    size_mismatch,
    sha256_mismatch,
    tensor_index_corrupt,
    payload_truncated,
    buffer_too_small,
    weight_buffer_null,
    format_unknown,
    conversion_failed,
    null_argument,
    file_not_found,
    parse_error
};

const char* weight_load_error_string(WeightLoadError error) noexcept;

// Parse manifest.json from file
WeightLoadError parse_manifest_file(
    const char* manifest_path,
    ParsedManifest* out_manifest
) noexcept;

// Free parsed manifest memory
void free_parsed_manifest(ParsedManifest* manifest) noexcept;

// Validate manifest structure
WeightLoadError validate_manifest(
    const ParsedManifest* manifest
) noexcept;

// Extract tensor info from manifest
WeightLoadError extract_tensor_info(
    const ParsedManifest* manifest,
    TensorInfo* out_tensors,
    uint32_t* out_count
) noexcept;

// Load weights from manifest and weights.bin into weight buffers
WeightLoadResult load_weights_from_manifest(
    const WeightLoadConfig* config
) noexcept;

// Load weights for a specific execution node
WeightLoadError load_node_weights(
    int32_t node_id,
    const ParsedManifest* manifest,
    const uint8_t* weights_data,
    size_t weights_size,
    const BufferAllocation* const weight_buffers[8],
    const NeuralBlockGraph* block_graph
) noexcept;

// Find tensor by name in manifest
const ManifestTensor* find_tensor_by_name(
    const ParsedManifest* manifest,
    const char* name
) noexcept;

// Find block by ID in manifest
const ManifestBlock* find_block_by_id(
    const ParsedManifest* manifest,
    int32_t block_id
) noexcept;

// Get tensor dimensions from manifest tensor
void get_tensor_dimensions_from_manifest(
    const ManifestTensor* tensor,
    uint32_t* out_channels,
    uint32_t* out_height,
    uint32_t* out_width,
    uint32_t* out_element_count
) noexcept;

// Host-side utility: Load manifest and weights from model directory
WeightLoadError load_model_from_directory(
    const char* model_dir,
    ParsedManifest* out_manifest,
    uint8_t** out_weights_data,
    size_t* out_weights_size
) noexcept;

// Host-side utility: Validate weights.bin against manifest
WeightLoadError validate_weights_file(
    const char* weights_path,
    const ParsedManifest* manifest
) noexcept;

// Convert tensor data between formats (host-side for validation)
WeightLoadError convert_tensor_data(
    const uint8_t* src,
    size_t src_size,
    TensorFormat src_format,
    uint8_t* dst,
    size_t dst_size,
    TensorFormat dst_format
) noexcept;

// Verify tensor data integrity
WeightLoadError verify_tensor_integrity(
    const ManifestTensor* tensor,
    const uint8_t* weights_data,
    size_t weights_size
) noexcept;

// Parse weights.bin header (19-entry format). The output type matches
// the definition in weight_parser.cpp exactly; the previous void*
// declaration was a divergent overload with no definition.
WeightLoadError parse_weights_bin_header(
    const uint8_t* data,
    size_t data_size,
    std::vector<std::pair<std::string, WeightsBinEntry>>* out_entries
) noexcept;

// Extract tensor from payload using manifest sequential layout
WeightLoadError extract_tensor_from_payload(
    const ParsedManifest* manifest,
    const uint8_t* payload,
    size_t payload_size,
    const ManifestTensor* tensor,
    uint8_t* out_buffer,
    size_t out_buffer_size
) noexcept;

// Extract tensor by name from payload
WeightLoadError extract_tensor_by_name(
    const ParsedManifest* manifest,
    const uint8_t* payload,
    size_t payload_size,
    const char* tensor_name,
    uint8_t* out_buffer,
    size_t out_buffer_size,
    size_t* out_copied_size
) noexcept;

// Load all weights for a specific block into weight buffers
WeightLoadError load_block_weights_from_manifest(
    int32_t block_id,
    const ParsedManifest* manifest,
    const uint8_t* weights_data,
    size_t weights_size,
    const BufferAllocation* const weight_buffers[8]
) noexcept;

// Extract tensor by index in weight-tensor sequence (0-152)
WeightLoadError extract_tensor_by_weight_index(
    const ParsedManifest* manifest,
    const uint8_t* payload,
    size_t payload_size,
    uint32_t weight_index,
    uint8_t* out_buffer,
    size_t out_buffer_size,
    const ManifestTensor** out_tensor,
    size_t* out_copied_size
) noexcept;

} // namespace pne::gcn8