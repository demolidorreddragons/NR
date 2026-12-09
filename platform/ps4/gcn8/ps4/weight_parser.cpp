#include "weight_loader.h"

// Complete types for the graph/buffer dependent loaders below.
// weight_loader.h only forward-declares them (circular-include break).
#include "block_graph.h"
#include "compute_pipeline.h"

#include <cstdint>
#include <limits>
#include <new>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace pne::gcn8 {

// ============================================================================
// weights.bin format parser (19-entry header format)
// ============================================================================

namespace {

// weights.bin layout: a fixed-size header block, then the packed payload.
constexpr size_t kWeightsBinHeaderSize = 5512;
constexpr uint32_t kWeightsBinMagic = 0x08cda732;
constexpr uint32_t kWeightsBinVersion = 0;
constexpr uint32_t kWeightsBinEntryCount = 19;
constexpr size_t kWeightsBinMainHeaderSize = 16;  // 4 x uint32_t
constexpr size_t kWeightsBinEntrySize = 24;       // metadata after each name

constexpr uint32_t kWeightBufferCount = 8;  // bindings 3-10
constexpr size_t kPathBufferSize = 512;
constexpr size_t kMaxManifestFileSize = 1024 * 1024;
constexpr int kSha256WordCount = 4;       // 4 x uint64_t = 256 bits
constexpr int kMaxShapeRank = 4;
constexpr uint32_t kMaxTensorInfoOutput = 200;
constexpr size_t kLayerSuffixLength = 6;  // ".layer"

// Expected DLSS-NR manifest identity (validate_manifest).
constexpr uint32_t kExpectedVersionMajor = 310;
constexpr uint32_t kExpectedVersionMinor = 8;
constexpr uint32_t kExpectedVersionPatch = 3;
constexpr uint32_t kExpectedTensorCount = 153;
constexpr uint32_t kExpectedBlockCount = 105;
constexpr uint32_t kExpectedTopoCount = 106;
constexpr uint64_t kExpectedTotalWeightsSize = 147689898;

// weights.bin main header, followed by kWeightsBinEntryCount entries of
// name (null-terminated) + kWeightsBinEntrySize bytes of metadata
// (WeightsBinEntry, declared in weight_loader.h).
struct WeightsBinHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t entry_count;
    uint32_t reserved;
};

size_t skip_null_bytes(const uint8_t* data, size_t pos, size_t end) noexcept {
    while (pos < end && data[pos] == 0) {
        ++pos;
    }
    return pos;
}

// Packed payload offset of the first weight tensor matching `match`:
// tensors are concatenated in manifest weight-tensor order, no padding.
// Returns false when no weight tensor matches (callers must fail
// closed instead of copying from the end-of-weights offset). The
// running offset saturates on overflow so bounds checks reject it.
template <typename Match>
bool packed_offset_until(const ParsedManifest* manifest, Match match,
                         size_t* out_offset) noexcept {
    size_t packed_offset = 0;
    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        const ManifestTensor* t = &manifest->tensors[i];
        if (!t->is_weight) continue;
        if (match(t)) {
            *out_offset = packed_offset;
            return true;
        }
        if (t->size > std::numeric_limits<size_t>::max() - packed_offset) {
            packed_offset = std::numeric_limits<size_t>::max();
        } else {
            packed_offset += static_cast<size_t>(t->size);
        }
    }
    return false;
}

WeightLoadError copy_packed_tensor(const uint8_t* payload, size_t payload_size,
                                   const ManifestTensor* tensor,
                                   size_t packed_offset, uint8_t* out_buffer,
                                   size_t out_buffer_size) noexcept {
    // Cross-check the manifest-declared offset against the sequential
    // packed layout; disagreement means the layout assumption does not
    // hold for this manifest, so refuse rather than copy wrong bytes.
    if (tensor->offset != packed_offset) {
        return WeightLoadError::tensor_index_corrupt;
    }
    if (tensor->size > payload_size ||
        packed_offset > payload_size - static_cast<size_t>(tensor->size)) {
        return WeightLoadError::payload_truncated;
    }
    if (tensor->size > out_buffer_size) {
        return WeightLoadError::buffer_too_small;
    }
    std::memcpy(out_buffer, payload + packed_offset,
                static_cast<size_t>(tensor->size));
    return WeightLoadError::none;
}

// Validate the weights.bin header block and report the payload size.
WeightLoadError validate_weights_payload(size_t weights_size,
                                         const ParsedManifest* manifest,
                                         size_t* out_payload_size) noexcept {
    if (!manifest) {
        return WeightLoadError::null_argument;
    }
    if (weights_size < kWeightsBinHeaderSize) {
        return WeightLoadError::invalid_header;
    }
    const size_t payload_size = weights_size - kWeightsBinHeaderSize;
    if (payload_size != manifest->info.total_weights_size) {
        return WeightLoadError::size_mismatch;
    }
    if (out_payload_size) *out_payload_size = payload_size;
    return WeightLoadError::none;
}

// Size of an open file, rewound to the start. False on seek/tell
// failure (previously ftell()==-1 became a huge size_t).
bool file_size_and_rewind(FILE* f, size_t* out_size) noexcept {
    if (std::fseek(f, 0, SEEK_END) != 0) return false;
    const long end = std::ftell(f);
    if (end < 0) return false;
    if (std::fseek(f, 0, SEEK_SET) != 0) return false;
    *out_size = static_cast<size_t>(end);
    return true;
}

// First unsigned integer at or after `ptr` in the JSON text. Null-safe;
// saturates on overflow so downstream size checks fail closed.
uint64_t extract_json_int(const char* ptr) noexcept {
    if (!ptr) return 0;
    while (*ptr && (*ptr < '0' || *ptr > '9')) ++ptr;
    uint64_t val = 0;
    while (*ptr >= '0' && *ptr <= '9') {
        const uint64_t digit = static_cast<uint64_t>(*ptr - '0');
        if (val > (std::numeric_limits<uint64_t>::max() - digit) / 10) {
            val = std::numeric_limits<uint64_t>::max();
        } else {
            val = val * 10 + digit;
        }
        ++ptr;
    }
    return val;
}

// Signed variant for block_id fields: a leading '-' is honored instead
// of being skipped (which turned -1 into 1).
int32_t extract_json_int_signed(const char* ptr) noexcept {
    if (!ptr) return 0;
    const char* colon = std::strchr(ptr, ':');
    if (colon) ptr = colon + 1;
    while (*ptr == ' ' || *ptr == '\t' || *ptr == '\n' || *ptr == '\r') ++ptr;
    const bool negative = (*ptr == '-');
    const uint64_t magnitude = extract_json_int(ptr);
    if (magnitude > static_cast<uint64_t>(
                        std::numeric_limits<int32_t>::max()) + (negative ? 1 : 0)) {
        return negative ? std::numeric_limits<int32_t>::min()
                        : std::numeric_limits<int32_t>::max();
    }
    return negative ? -static_cast<int32_t>(magnitude)
                    : static_cast<int32_t>(magnitude);
}

// Quoted string value of the JSON field at `ptr` ("key": "value"),
// truncated to fit `out`. Previously this returned the key itself,
// because the first quote found was the key's opening quote.
bool extract_json_string(const char* ptr, char* out, size_t out_size) noexcept {
    if (!ptr || !out || out_size == 0) return false;
    const char* colon = std::strchr(ptr, ':');
    if (!colon) return false;
    ptr = std::strchr(colon, '"');
    if (!ptr) return false;
    ++ptr;  // Skip opening quote
    const char* end = std::strchr(ptr, '"');
    if (!end) return false;
    size_t len = static_cast<size_t>(end - ptr);
    if (len >= out_size) len = out_size - 1;
    std::memcpy(out, ptr, len);
    out[len] = '\0';
    return true;
}

// Boolean value of the JSON field at `ptr`. Previously any later
// "true" anywhere in the file made a false field read as true.
bool json_bool_field(const char* ptr) noexcept {
    if (!ptr) return false;
    const char* colon = std::strchr(ptr, ':');
    if (!colon) return false;
    ptr = colon + 1;
    while (*ptr == ' ' || *ptr == '\t' || *ptr == '\n' || *ptr == '\r') ++ptr;
    return std::strncmp(ptr, "true", 4) == 0;
}

// Top-level '{...}' objects in a JSON array body (after the '[').
// Bracket depth is tracked too: nested arrays (tensor "shape", block
// "inputs") contain ']' that must not end the count early.
uint32_t count_json_objects(const char* p) noexcept {
    if (!p) return 0;
    uint32_t count = 0;
    int brace_depth = 0;
    int bracket_depth = 0;
    while (*p) {
        if (*p == '{') {
            if (brace_depth == 0 && bracket_depth == 0) ++count;
            ++brace_depth;
        } else if (*p == '}') {
            if (brace_depth == 0) break;
            --brace_depth;
        } else if (*p == '[') {
            ++bracket_depth;
        } else if (*p == ']') {
            if (brace_depth == 0 && bracket_depth == 0) break;
            if (bracket_depth > 0) --bracket_depth;
        }
        ++p;
    }
    return count;
}

// Quoted names of a JSON string array field (block inputs/outputs).
template <size_t Count, size_t Width>
void parse_json_string_list(const char* field_ptr, char (&names)[Count][Width],
                            uint32_t* out_count) noexcept {
    if (!field_ptr || !out_count) return;
    const char* s = std::strchr(field_ptr, '[');
    if (!s) return;
    ++s;
    for (size_t i = 0; i < Count; ++i) {
        // Stop at the array end instead of bleeding into later fields.
        while (*s && *s != '"' && *s != ']') ++s;
        if (!*s || *s != '"') break;
        ++s;
        const char* e = std::strchr(s, '"');
        if (!e) break;
        const size_t len = static_cast<size_t>(e - s);
        if (len < Width) {
            std::memcpy(names[i], s, len);
            names[i][len] = '\0';
            ++*out_count;
        }
        s = e + 1;
    }
}

// First occurrence of `key` inside [begin, end), or nullptr. Field
// searches are bounded to their JSON object so a missing field cannot
// silently pick up the next object's value.
const char* json_field_in(const char* begin, const char* end,
                          const char* key) noexcept {
    if (!begin || !end || !key) return nullptr;
    const size_t key_len = std::strlen(key);
    for (const char* p = begin; p + key_len <= end; ++p) {
        if (std::strncmp(p, key, key_len) == 0) return p;
    }
    return nullptr;
}

template <typename T>
void free_and_null(T*& ptr) noexcept {
    if (ptr) {
        std::free(ptr);
        ptr = nullptr;
    }
}

bool tensor_format_element_size(TensorFormat format, size_t* out) noexcept {
    switch (format) {
        case TensorFormat::FP32: *out = 4; return true;
        case TensorFormat::FP16: *out = 2; return true;
        case TensorFormat::E4M3: *out = 1; return true;
        case TensorFormat::INT32: *out = 4; return true;
        case TensorFormat::UINT8: *out = 1; return true;
        default: return false;
    }
}

}  // namespace

// Parse weights.bin header and validate
WeightLoadError parse_weights_bin_header(
    const uint8_t* data,
    size_t data_size,
    std::vector<std::pair<std::string, WeightsBinEntry>>* out_entries
) noexcept {
    if (!data || data_size < kWeightsBinHeaderSize || !out_entries) {
        return WeightLoadError::null_argument;
    }

    // Read main header (memcpy: `data` alignment is not guaranteed).
    WeightsBinHeader header;
    std::memcpy(&header, data, sizeof(header));

    // Validate magic
    if (header.magic != kWeightsBinMagic) {
        return WeightLoadError::invalid_magic;
    }

    // Validate version
    if (header.version != kWeightsBinVersion) {
        return WeightLoadError::version_mismatch;
    }

    // Validate entry count
    if (header.entry_count != kWeightsBinEntryCount) {
        return WeightLoadError::invalid_header;
    }

    // Parse entries
    size_t pos = kWeightsBinMainHeaderSize;
    out_entries->clear();
    try {
        out_entries->reserve(header.entry_count);
    } catch (const std::bad_alloc&) {
        return WeightLoadError::buffer_too_small;
    }

    for (uint32_t i = 0; i < header.entry_count; ++i) {
        pos = skip_null_bytes(data, pos, kWeightsBinHeaderSize);
        if (pos >= kWeightsBinHeaderSize) {
            // Fewer entries than the header declares: corrupt, not a
            // short-but-successful parse.
            return WeightLoadError::tensor_index_corrupt;
        }

        // Find end of name (null terminator)
        const size_t name_start = pos;
        while (pos < kWeightsBinHeaderSize && data[pos] != 0) {
            ++pos;
        }

        if (pos == name_start || pos >= kWeightsBinHeaderSize) {
            // Empty or unterminated name
            return WeightLoadError::tensor_index_corrupt;
        }

        std::string name;
        try {
            name.assign(reinterpret_cast<const char*>(data + name_start),
                        pos - name_start);
        } catch (const std::bad_alloc&) {
            return WeightLoadError::buffer_too_small;
        }

        // Skip null terminator and any padding nulls
        ++pos;
        pos = skip_null_bytes(data, pos, kWeightsBinHeaderSize);

        if (pos + kWeightsBinEntrySize > kWeightsBinHeaderSize) {
            return WeightLoadError::tensor_index_corrupt;
        }

        WeightsBinEntry entry;
        std::memcpy(&entry.size, data + pos, 4);
        std::memcpy(&entry.size2, data + pos + 4, 4);
        std::memcpy(&entry.flags, data + pos + 8, 4);
        entry.dtype = data[pos + 12];
        entry.layout = data[pos + 13];
        std::memcpy(&entry.shape_info, data + pos + 14, 2);
        std::memcpy(&entry.pad, data + pos + 16, 2);
        std::memcpy(&entry.reserved2, data + pos + 20, 4);

        try {
            out_entries->emplace_back(std::move(name), entry);
        } catch (const std::bad_alloc&) {
            return WeightLoadError::buffer_too_small;
        }
        pos += kWeightsBinEntrySize;
    }

    return WeightLoadError::none;
}

// ============================================================================
// Manifest-based tensor extraction (PACKED/SEQUENTIAL layout)
// ============================================================================

// Extract tensor data from payload using PACKED sequential layout
// The payload contains tensors concatenated in manifest weight-tensor order (no padding)
WeightLoadError extract_tensor_from_payload(
    const ParsedManifest* manifest,
    const uint8_t* payload,
    size_t payload_size,
    const ManifestTensor* tensor,
    uint8_t* out_buffer,
    size_t out_buffer_size
) noexcept {
    if (!manifest || !payload || !tensor || !out_buffer ||
        (manifest->tensor_count > 0 && !manifest->tensors)) {
        return WeightLoadError::null_argument;
    }
    if (!tensor->is_weight) {
        // The packed payload holds weight tensors only.
        return WeightLoadError::parse_error;
    }

    size_t packed_offset = 0;
    if (!packed_offset_until(manifest,
                             [tensor](const ManifestTensor* t) {
                                 return std::strcmp(t->name, tensor->name) == 0;
                             },
                             &packed_offset)) {
        return WeightLoadError::parse_error;
    }
    return copy_packed_tensor(payload, payload_size, tensor, packed_offset,
                              out_buffer, out_buffer_size);
}

// Extract tensor by name using packed sequential layout
WeightLoadError extract_tensor_by_name(
    const ParsedManifest* manifest,
    const uint8_t* payload,
    size_t payload_size,
    const char* tensor_name,
    uint8_t* out_buffer,
    size_t out_buffer_size,
    size_t* out_copied_size
) noexcept {
    if (!manifest || !payload || !tensor_name || !out_buffer) {
        return WeightLoadError::null_argument;
    }

    const ManifestTensor* tensor = find_tensor_by_name(manifest, tensor_name);
    if (!tensor) {
        return WeightLoadError::parse_error;
    }

    WeightLoadError err = extract_tensor_from_payload(manifest, payload, payload_size, tensor, out_buffer, out_buffer_size);
    if (err == WeightLoadError::none && out_copied_size) {
        *out_copied_size = static_cast<size_t>(tensor->size);
    }
    return err;
}

// Extract tensor by index in weight-tensor sequence
WeightLoadError extract_tensor_by_weight_index(
    const ParsedManifest* manifest,
    const uint8_t* payload,
    size_t payload_size,
    uint32_t weight_index,
    uint8_t* out_buffer,
    size_t out_buffer_size,
    const ManifestTensor** out_tensor,
    size_t* out_copied_size
) noexcept {
    if (!manifest || !payload || !out_buffer ||
        (manifest->tensor_count > 0 && !manifest->tensors)) {
        return WeightLoadError::null_argument;
    }

    // Find the weight_index-th weight tensor
    uint32_t wi = 0;
    const ManifestTensor* tensor = nullptr;
    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        if (manifest->tensors[i].is_weight) {
            if (wi == weight_index) {
                tensor = &manifest->tensors[i];
                break;
            }
            ++wi;
        }
    }

    if (!tensor) {
        return WeightLoadError::parse_error;
    }

    size_t packed_offset = 0;
    if (!packed_offset_until(
            manifest, [tensor](const ManifestTensor* t) { return t == tensor; },
            &packed_offset)) {
        return WeightLoadError::parse_error;
    }
    const WeightLoadError err = copy_packed_tensor(
        payload, payload_size, tensor, packed_offset, out_buffer,
        out_buffer_size);
    if (err != WeightLoadError::none) {
        return err;
    }

    if (out_tensor) *out_tensor = tensor;
    if (out_copied_size) *out_copied_size = static_cast<size_t>(tensor->size);

    return WeightLoadError::none;
}

// ============================================================================
// Weight loading for neural inference
// ============================================================================

// Load all weights for a specific block into weight buffers
WeightLoadError load_block_weights_from_manifest(
    int32_t block_id,
    const ParsedManifest* manifest,
    const uint8_t* weights_data,
    size_t weights_size,
    const BufferAllocation* const weight_buffers[8]
) noexcept {
    if (!manifest || !weights_data || !weight_buffers ||
        (manifest->tensor_count > 0 && !manifest->tensors)) {
        return WeightLoadError::null_argument;
    }

    size_t payload_size = 0;
    const WeightLoadError payload_err =
        validate_weights_payload(weights_size, manifest, &payload_size);
    if (payload_err != WeightLoadError::none) {
        return payload_err;
    }
    const uint8_t* payload = weights_data + kWeightsBinHeaderSize;

    // One weight tensor per weight buffer (bindings 3-10), in manifest
    // order. Fail closed instead of the previous behavior: wrapping
    // round-robin over earlier tensors and silently skipping invalid
    // buffers both reported success with weights missing/overwritten.
    uint32_t buffer_idx = 0;
    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        const ManifestTensor* tensor = &manifest->tensors[i];
        if (!tensor->is_weight || tensor->block_id != block_id) {
            continue;
        }
        if (buffer_idx >= kWeightBufferCount) {
            return WeightLoadError::buffer_too_small;
        }
        const BufferAllocation* buffer = weight_buffers[buffer_idx];
        if (!buffer || !buffer->valid || !buffer->cpu_address) {
            return WeightLoadError::weight_buffer_null;
        }

        WeightLoadError err = extract_tensor_from_payload(
            manifest, payload, payload_size, tensor,
            static_cast<uint8_t*>(buffer->cpu_address), buffer->size);
        if (err != WeightLoadError::none) {
            return err;
        }

        ++buffer_idx;
    }

    return WeightLoadError::none;
}

// Load all weights from manifest into weight buffers (full model load)
WeightLoadResult load_weights_from_manifest(
    const WeightLoadConfig* config
) noexcept {
    WeightLoadResult result = {};

    if (!config || !config->manifest || !config->weights_data ||
        !config->block_graph ||
        (config->manifest->tensor_count > 0 && !config->manifest->tensors)) {
        std::snprintf(result.error_message, sizeof(result.error_message), "Invalid config");
        return result;
    }
    const ParsedManifest* manifest = config->manifest;
    const NeuralBlockGraph* graph = config->block_graph;
    if (graph->node_count == 0 ||
        graph->node_count > NeuralBlockGraph::kMaxNodes) {
        std::snprintf(result.error_message, sizeof(result.error_message),
                      "Block graph has no valid nodes");
        return result;
    }

    const WeightLoadError payload_err = validate_weights_payload(
        config->weights_size, manifest, nullptr);
    if (payload_err == WeightLoadError::invalid_header) {
        std::snprintf(result.error_message, sizeof(result.error_message), "Weights data too small");
        return result;
    }
    if (payload_err != WeightLoadError::none) {
        std::snprintf(result.error_message, sizeof(result.error_message), "Payload size mismatch");
        return result;
    }

    // The manifest weight tensors must exactly account for the payload;
    // otherwise sequential extraction offsets cannot be trusted.
    uint64_t weight_bytes = 0;
    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        const ManifestTensor* t = &manifest->tensors[i];
        if (!t->is_weight) continue;
        if (t->size > std::numeric_limits<uint64_t>::max() - weight_bytes) {
            std::snprintf(result.error_message, sizeof(result.error_message),
                          "Weight size overflow");
            return result;
        }
        weight_bytes += t->size;
    }
    if (weight_bytes != manifest->info.total_weights_size) {
        std::snprintf(result.error_message, sizeof(result.error_message),
                      "Manifest weights do not cover payload");
        return result;
    }

    // Load each distinct block_id present in the graph's execution
    // nodes once. (The previous code iterated a nonexistent
    // NeuralBlockGraph::blocks/kNumBlocks and did not compile.)
    // Buffers are validated per tensor in load_block_weights_from_manifest,
    // so unused bindings may legitimately be null.
    for (uint32_t node_idx = 0; node_idx < graph->node_count; ++node_idx) {
        const int32_t block_id = graph->nodes[node_idx].block_id;
        bool seen = false;
        for (uint32_t prev = 0; prev < node_idx; ++prev) {
            if (graph->nodes[prev].block_id == block_id) {
                seen = true;
                break;
            }
        }
        if (seen) continue;

        uint32_t block_weights = 0;
        for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
            const ManifestTensor* t = &manifest->tensors[i];
            if (t->is_weight && t->block_id == block_id) ++block_weights;
        }
        if (block_weights == 0) continue;

        const WeightLoadError block_err = load_block_weights_from_manifest(
            block_id, manifest, config->weights_data, config->weights_size,
            config->weight_buffers);
        if (block_err != WeightLoadError::none) {
            std::snprintf(result.error_message, sizeof(result.error_message),
                "Block %d weight load failed: %s", block_id,
                weight_load_error_string(block_err));
            return result;
        }
        result.blocks_with_weights++;
        result.weights_loaded += block_weights;
    }

    // Every manifest weight tensor must belong to a loaded block.
    uint32_t manifest_weights = 0;
    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        if (manifest->tensors[i].is_weight) ++manifest_weights;
    }
    if (result.weights_loaded != manifest_weights) {
        std::snprintf(result.error_message, sizeof(result.error_message),
                      "Manifest weights outside block graph");
        return result;
    }

    result.bytes_copied = weight_bytes;
    result.success = true;
    return result;
}

// Load weights for a specific execution node
WeightLoadError load_node_weights(
    int32_t node_id,
    const ParsedManifest* manifest,
    const uint8_t* weights_data,
    size_t weights_size,
    const BufferAllocation* const weight_buffers[8],
    const NeuralBlockGraph* block_graph
) noexcept {
    if (!manifest || !weights_data || !weight_buffers || !block_graph) {
        return WeightLoadError::null_argument;
    }

    const WeightLoadError payload_err =
        validate_weights_payload(weights_size, manifest, nullptr);
    if (payload_err != WeightLoadError::none) {
        return payload_err;
    }

    // Find the block for this node
    if (block_graph->node_count > NeuralBlockGraph::kMaxNodes ||
        node_id < 0 || node_id >= static_cast<int32_t>(block_graph->node_count)) {
        return WeightLoadError::parse_error;
    }

    const BlockExecutionContext* node = &block_graph->nodes[node_id];
    const int32_t block_id = node->block_id;

    // Load weights for this block
    return load_block_weights_from_manifest(block_id, manifest, weights_data, weights_size, weight_buffers);
}

// ============================================================================
// Host-side utilities
// ============================================================================

// Load model from directory (manifest.json + weights.bin)
WeightLoadError load_model_from_directory(
    const char* model_dir,
    ParsedManifest* out_manifest,
    uint8_t** out_weights_data,
    size_t* out_weights_size
) noexcept {
    if (!model_dir || !out_manifest || !out_weights_data || !out_weights_size) {
        return WeightLoadError::null_argument;
    }
    *out_weights_data = nullptr;
    *out_weights_size = 0;

    // Load manifest (refuse truncated paths instead of opening a
    // different file than the caller named).
    char manifest_path[kPathBufferSize];
    if (std::snprintf(manifest_path, sizeof(manifest_path),
                      "%s/manifest.json", model_dir) >=
        static_cast<int>(sizeof(manifest_path))) {
        return WeightLoadError::parse_error;
    }

    WeightLoadError err = parse_manifest_file(manifest_path, out_manifest);
    if (err != WeightLoadError::none) {
        return err;
    }

    // Load weights.bin
    char weights_path[kPathBufferSize];
    if (std::snprintf(weights_path, sizeof(weights_path), "%s/weights.bin",
                      model_dir) >= static_cast<int>(sizeof(weights_path))) {
        free_parsed_manifest(out_manifest);
        return WeightLoadError::parse_error;
    }

    FILE* f = std::fopen(weights_path, "rb");
    if (!f) {
        free_parsed_manifest(out_manifest);
        return WeightLoadError::file_not_found;
    }

    size_t file_size = 0;
    if (!file_size_and_rewind(f, &file_size) || file_size == 0) {
        std::fclose(f);
        free_parsed_manifest(out_manifest);
        return WeightLoadError::payload_truncated;
    }

    *out_weights_data = static_cast<uint8_t*>(std::malloc(file_size));
    if (!*out_weights_data) {
        std::fclose(f);
        free_parsed_manifest(out_manifest);
        return WeightLoadError::buffer_too_small;
    }

    const size_t read_size = std::fread(*out_weights_data, 1, file_size, f);
    std::fclose(f);

    if (read_size != file_size) {
        std::free(*out_weights_data);
        *out_weights_data = nullptr;
        free_parsed_manifest(out_manifest);
        return WeightLoadError::payload_truncated;
    }

    *out_weights_size = file_size;
    return WeightLoadError::none;
}

// Validate weights.bin against manifest
WeightLoadError validate_weights_file(
    const char* weights_path,
    const ParsedManifest* manifest
) noexcept {
    if (!weights_path || !manifest ||
        (manifest->tensor_count > 0 && !manifest->tensors)) {
        return WeightLoadError::null_argument;
    }
    if (manifest->info.total_weights_size == 0 ||
        manifest->info.total_weights_size >
            std::numeric_limits<size_t>::max() - kWeightsBinHeaderSize) {
        return WeightLoadError::size_mismatch;
    }

    FILE* f = std::fopen(weights_path, "rb");
    if (!f) {
        return WeightLoadError::file_not_found;
    }

    size_t file_size = 0;
    if (!file_size_and_rewind(f, &file_size)) {
        std::fclose(f);
        return WeightLoadError::payload_truncated;
    }

    // Minimum size: header block + payload (manifest total_weights_size).
    // Trailing bytes beyond that are tolerated, as before.
    const size_t expected_min_size = kWeightsBinHeaderSize +
        static_cast<size_t>(manifest->info.total_weights_size);
    if (file_size < expected_min_size) {
        std::fclose(f);
        return WeightLoadError::size_mismatch;
    }

    // Read the header block. The file stays open until every read is
    // done: previously it was fclose()d here and the payload fread
    // below then used the closed FILE* (use-after-close).
    std::vector<uint8_t> header_data;
    try {
        header_data.resize(kWeightsBinHeaderSize);
    } catch (const std::bad_alloc&) {
        std::fclose(f);
        return WeightLoadError::buffer_too_small;
    }
    const size_t read_size =
        std::fread(header_data.data(), 1, kWeightsBinHeaderSize, f);
    if (read_size != kWeightsBinHeaderSize) {
        std::fclose(f);
        return WeightLoadError::payload_truncated;
    }

    // Parse and validate header
    std::vector<std::pair<std::string, WeightsBinEntry>> entries;
    WeightLoadError err = parse_weights_bin_header(
        header_data.data(), kWeightsBinHeaderSize, &entries);
    if (err != WeightLoadError::none) {
        std::fclose(f);
        return err;
    }
    if (entries.size() != kWeightsBinEntryCount) {
        std::fclose(f);
        return WeightLoadError::tensor_index_corrupt;
    }

    // Verify first entry matches first weight tensor, and that every
    // weight tensor's declared offset matches the sequential packed
    // layout and together they exactly cover the payload. This is
    // arithmetic over the manifest; it does not need the whole
    // (~147 MB) payload in RAM as the previous version allocated.
    const ManifestTensor* first_tensor = nullptr;
    uint64_t packed_offset = 0;
    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        const ManifestTensor* t = &manifest->tensors[i];
        if (!t->is_weight) continue;
        if (!first_tensor) first_tensor = t;
        if (t->offset != packed_offset ||
            t->size > manifest->info.total_weights_size - packed_offset) {
            std::fclose(f);
            return WeightLoadError::tensor_index_corrupt;
        }
        packed_offset += t->size;
    }
    if (!first_tensor || packed_offset != manifest->info.total_weights_size) {
        std::fclose(f);
        return WeightLoadError::size_mismatch;
    }
    if (entries[0].first != first_tensor->name) {
        std::fclose(f);
        return WeightLoadError::tensor_index_corrupt;
    }
    if (entries[0].second.size != first_tensor->size) {
        std::fclose(f);
        return WeightLoadError::size_mismatch;
    }

    // Prove the payload tail is readable (position is currently at the
    // payload start, right after the header block).
    if (std::fseek(f, static_cast<long>(expected_min_size - 1), SEEK_SET) != 0 ||
        std::fgetc(f) == EOF) {
        std::fclose(f);
        return WeightLoadError::payload_truncated;
    }

    std::fclose(f);
    return WeightLoadError::none;
}

// ============================================================================
// Manifest parsing (JSON)
// ============================================================================

WeightLoadError parse_manifest_file(
    const char* manifest_path,
    ParsedManifest* out_manifest
) noexcept {
    if (!manifest_path || !out_manifest) {
        return WeightLoadError::null_argument;
    }
    // Parse into a local and publish only on success, so an error
    // (e.g. missing file) never destroys a manifest the caller is
    // still holding. Callers must free any previous parse first
    // (free_parsed_manifest) before reusing the same output.
    ParsedManifest parsed = {};

    FILE* f = std::fopen(manifest_path, "rb");
    if (!f) {
        return WeightLoadError::file_not_found;
    }

    size_t file_size = 0;
    if (!file_size_and_rewind(f, &file_size) || file_size == 0 ||
        file_size > kMaxManifestFileSize) {
        std::fclose(f);
        return WeightLoadError::parse_error;
    }

    std::vector<char> buffer;
    try {
        buffer.resize(file_size + 1);
    } catch (const std::bad_alloc&) {
        std::fclose(f);
        return WeightLoadError::buffer_too_small;
    }
    const size_t read_size = std::fread(buffer.data(), 1, file_size, f);
    std::fclose(f);

    if (read_size != file_size) {
        return WeightLoadError::parse_error;
    }

    buffer[file_size] = '\0';

    // Manual JSON extraction (no JSON library dependency). Every
    // field pointer is checked before use: previously a missing
    // total_weights_size/max_* field passed nullptr into the integer
    // extractor and crashed.
    const char* json = buffer.data();

    const char* ver_major = std::strstr(json, "\"version_major\"");
    const char* ver_minor = std::strstr(json, "\"version_minor\"");
    const char* ver_patch = std::strstr(json, "\"version_patch\"");
    const char* model_name = std::strstr(json, "\"model_name\"");
    const char* source_commit = std::strstr(json, "\"source_commit\"");
    const char* weights_sha = std::strstr(json, "\"weights_sha256\"");
    const char* total_weights = std::strstr(json, "\"total_weights_size\"");
    const char* max_intermediate = std::strstr(json, "\"max_intermediate_size\"");
    const char* max_dispatch = std::strstr(json, "\"max_dispatch_threads\"");

    if (!ver_major || !ver_minor || !ver_patch || !model_name ||
        !source_commit || !total_weights) {
        return WeightLoadError::parse_error;
    }

    parsed.info.version_major =
        static_cast<uint32_t>(extract_json_int(ver_major));
    parsed.info.version_minor =
        static_cast<uint32_t>(extract_json_int(ver_minor));
    parsed.info.version_patch =
        static_cast<uint32_t>(extract_json_int(ver_patch));
    if (!extract_json_string(model_name, parsed.info.model_name,
                             sizeof(parsed.info.model_name)) ||
        !extract_json_string(source_commit, parsed.info.source_commit,
                             sizeof(parsed.info.source_commit))) {
        return WeightLoadError::parse_error;
    }

    // Parse weights_sha256 array (optional; bounded to its brackets).
    if (weights_sha) {
        const char* p = std::strchr(weights_sha, '[');
        const char* array_end = p ? std::strchr(p, ']') : nullptr;
        if (!p || !array_end) return WeightLoadError::parse_error;
        ++p;
        for (int i = 0; i < kSha256WordCount; ++i) {
            while (p < array_end && (*p < '0' || *p > '9')) ++p;
            if (p >= array_end) return WeightLoadError::parse_error;
            parsed.info.weights_sha256[i] = extract_json_int(p);
            while (p < array_end && *p >= '0' && *p <= '9') ++p;
        }
    }

    parsed.info.total_weights_size = extract_json_int(total_weights);
    parsed.info.max_intermediate_size =
        max_intermediate ? extract_json_int(max_intermediate) : 0;
    parsed.info.max_dispatch_threads =
        max_dispatch ? static_cast<uint32_t>(extract_json_int(max_dispatch)) : 0;

    // Parse tensors array - find "tensors": [
    const char* tensors_start = std::strstr(json, "\"tensors\"");
    if (!tensors_start) return WeightLoadError::parse_error;
    tensors_start = std::strchr(tensors_start, '[');
    if (!tensors_start) return WeightLoadError::parse_error;
    ++tensors_start;

    const uint32_t tensor_count = count_json_objects(tensors_start);
    if (tensor_count == 0) return WeightLoadError::parse_error;

    parsed.tensors = static_cast<ManifestTensor*>(
        std::calloc(tensor_count, sizeof(ManifestTensor)));
    if (!parsed.tensors) return WeightLoadError::buffer_too_small;
    parsed.tensor_count = tensor_count;

    // Parse each tensor; field searches are bounded to the object so a
    // missing field cannot borrow the next tensor's value. (Assumes no
    // '}' inside strings, true for the documented manifest names.)
    const char* p = tensors_start;
    for (uint32_t i = 0; i < tensor_count; ++i) {
        ManifestTensor* t = &parsed.tensors[i];

        p = std::strchr(p, '{');
        if (!p) {
            free_parsed_manifest(&parsed);
            return WeightLoadError::parse_error;
        }
        ++p;
        const char* obj_end = std::strchr(p, '}');
        if (!obj_end) {
            free_parsed_manifest(&parsed);
            return WeightLoadError::parse_error;
        }

        const char* name_ptr = json_field_in(p, obj_end, "\"name\"");
        const char* offset_ptr = json_field_in(p, obj_end, "\"offset\"");
        const char* size_ptr = json_field_in(p, obj_end, "\"size\"");
        const char* dtype_ptr = json_field_in(p, obj_end, "\"dtype\"");
        const char* layout_ptr = json_field_in(p, obj_end, "\"layout\"");
        const char* shape_ptr = json_field_in(p, obj_end, "\"shape\"");
        const char* block_ptr = json_field_in(p, obj_end, "\"block_id\"");
        const char* is_input_ptr = json_field_in(p, obj_end, "\"is_input\"");
        const char* is_output_ptr = json_field_in(p, obj_end, "\"is_output\"");
        const char* is_weight_ptr = json_field_in(p, obj_end, "\"is_weight\"");
        const char* is_intermediate_ptr =
            json_field_in(p, obj_end, "\"is_intermediate\"");

        if (!name_ptr ||
            !extract_json_string(name_ptr, t->name, sizeof(t->name)) ||
            t->name[0] == '\0') {
            free_parsed_manifest(&parsed);
            return WeightLoadError::parse_error;
        }
        if (offset_ptr) t->offset = extract_json_int(offset_ptr);
        if (size_ptr) t->size = extract_json_int(size_ptr);
        if (dtype_ptr) {
            extract_json_string(dtype_ptr, t->dtype, sizeof(t->dtype));
        }
        if (layout_ptr) {
            extract_json_string(layout_ptr, t->layout, sizeof(t->layout));
        }
        if (block_ptr) t->block_id = extract_json_int_signed(block_ptr);
        if (is_input_ptr) t->is_input = json_bool_field(is_input_ptr);
        if (is_output_ptr) t->is_output = json_bool_field(is_output_ptr);
        if (is_weight_ptr) t->is_weight = json_bool_field(is_weight_ptr);
        if (is_intermediate_ptr) {
            t->is_intermediate = json_bool_field(is_intermediate_ptr);
        }

        // Parse shape array, bounded by its ']': previously the scan
        // for ',' crossed into following fields and invented dims.
        if (shape_ptr) {
            const char* s = std::strchr(shape_ptr, '[');
            const char* shape_end = s ? std::strchr(s, ']') : nullptr;
            if (s && shape_end && shape_end <= obj_end) {
                ++s;
                while (s < shape_end && t->shape_rank < kMaxShapeRank) {
                    while (s < shape_end && (*s < '0' || *s > '9')) ++s;
                    if (s >= shape_end) break;
                    const uint64_t dim = extract_json_int(s);
                    if (dim > std::numeric_limits<uint32_t>::max()) {
                        free_parsed_manifest(&parsed);
                        return WeightLoadError::parse_error;
                    }
                    t->shape[t->shape_rank++] = static_cast<uint32_t>(dim);
                    while (s < shape_end && *s >= '0' && *s <= '9') ++s;
                }
                // More dims than the struct holds: refuse, don't truncate.
                while (s < shape_end && (*s < '0' || *s > '9')) ++s;
                if (s < shape_end) {
                    free_parsed_manifest(&parsed);
                    return WeightLoadError::parse_error;
                }
            }
        }

        p = obj_end + 1;
    }

    // Parse blocks array
    const char* blocks_start = std::strstr(json, "\"blocks\"");
    if (!blocks_start) {
        free_parsed_manifest(&parsed);
        return WeightLoadError::parse_error;
    }
    blocks_start = std::strchr(blocks_start, '[');
    if (!blocks_start) {
        free_parsed_manifest(&parsed);
        return WeightLoadError::parse_error;
    }
    ++blocks_start;

    const uint32_t block_count = count_json_objects(blocks_start);
    if (block_count == 0) {
        free_parsed_manifest(&parsed);
        return WeightLoadError::parse_error;
    }

    parsed.blocks = static_cast<ManifestBlock*>(
        std::calloc(block_count, sizeof(ManifestBlock)));
    if (!parsed.blocks) {
        free_parsed_manifest(&parsed);
        return WeightLoadError::buffer_too_small;
    }
    parsed.block_count = block_count;

    p = blocks_start;
    for (uint32_t i = 0; i < block_count; ++i) {
        ManifestBlock* b = &parsed.blocks[i];

        p = std::strchr(p, '{');
        if (!p) {
            free_parsed_manifest(&parsed);
            return WeightLoadError::parse_error;
        }
        ++p;
        const char* obj_end = std::strchr(p, '}');
        if (!obj_end) {
            free_parsed_manifest(&parsed);
            return WeightLoadError::parse_error;
        }

        const char* name_ptr = json_field_in(p, obj_end, "\"name\"");
        const char* op_ptr = json_field_in(p, obj_end, "\"op_type\"");
        const char* id_ptr = json_field_in(p, obj_end, "\"block_id\"");
        const char* inputs_ptr = json_field_in(p, obj_end, "\"inputs\"");
        const char* outputs_ptr = json_field_in(p, obj_end, "\"outputs\"");

        if (name_ptr) extract_json_string(name_ptr, b->name, sizeof(b->name));
        if (op_ptr) extract_json_string(op_ptr, b->op_type, sizeof(b->op_type));
        if (id_ptr) b->block_id = extract_json_int_signed(id_ptr);
        if (inputs_ptr) {
            parse_json_string_list(inputs_ptr, b->input_names,
                                   &b->input_count);
        }
        if (outputs_ptr) {
            parse_json_string_list(outputs_ptr, b->output_names,
                                   &b->output_count);
        }

        p = obj_end + 1;
    }

    // Parse topo_order array
    const char* topo_start = std::strstr(json, "\"topo_order\"");
    if (!topo_start) {
        free_parsed_manifest(&parsed);
        return WeightLoadError::parse_error;
    }
    topo_start = std::strchr(topo_start, '[');
    if (!topo_start) {
        free_parsed_manifest(&parsed);
        return WeightLoadError::parse_error;
    }
    ++topo_start;
    const char* topo_end = std::strchr(topo_start, ']');
    if (!topo_end) {
        free_parsed_manifest(&parsed);
        return WeightLoadError::parse_error;
    }

    uint32_t topo_count = 0;
    for (const char* q = topo_start; q < topo_end;) {
        if (*q >= '0' && *q <= '9') {
            ++topo_count;
            while (q < topo_end && *q >= '0' && *q <= '9') ++q;
        } else {
            ++q;
        }
    }
    if (topo_count == 0) {
        free_parsed_manifest(&parsed);
        return WeightLoadError::parse_error;
    }

    parsed.topo_order = static_cast<int32_t*>(
        std::calloc(topo_count, sizeof(int32_t)));
    if (!parsed.topo_order) {
        free_parsed_manifest(&parsed);
        return WeightLoadError::buffer_too_small;
    }
    parsed.topo_count = topo_count;

    p = topo_start;
    for (uint32_t i = 0; i < topo_count; ++i) {
        while (p < topo_end && (*p < '0' || *p > '9')) ++p;
        if (p >= topo_end) {
            free_parsed_manifest(&parsed);
            return WeightLoadError::parse_error;
        }
        const uint64_t node = extract_json_int(p);
        if (node > static_cast<uint64_t>(
                       std::numeric_limits<int32_t>::max())) {
            free_parsed_manifest(&parsed);
            return WeightLoadError::parse_error;
        }
        parsed.topo_order[i] = static_cast<int32_t>(node);
        // Advance past this number; previously every entry repeated
        // the first topo id.
        while (p < topo_end && *p >= '0' && *p <= '9') ++p;
    }

    *out_manifest = parsed;
    return WeightLoadError::none;
}

void free_parsed_manifest(ParsedManifest* manifest) noexcept {
    if (!manifest) return;
    free_and_null(manifest->tensors);
    free_and_null(manifest->blocks);
    free_and_null(manifest->topo_order);
    manifest->tensor_count = 0;
    manifest->block_count = 0;
    manifest->topo_count = 0;
}

WeightLoadError validate_manifest(const ParsedManifest* manifest) noexcept {
    if (!manifest) return WeightLoadError::null_argument;
    if ((manifest->tensor_count > 0 && !manifest->tensors) ||
        (manifest->block_count > 0 && !manifest->blocks) ||
        (manifest->topo_count > 0 && !manifest->topo_order)) {
        return WeightLoadError::invalid_header;
    }

    if (manifest->info.version_major != kExpectedVersionMajor ||
        manifest->info.version_minor != kExpectedVersionMinor ||
        manifest->info.version_patch != kExpectedVersionPatch) {
        return WeightLoadError::version_mismatch;
    }

    if (std::strcmp(manifest->info.model_name, "DLSS-NR") != 0) {
        return WeightLoadError::invalid_header;
    }

    if (manifest->tensor_count != kExpectedTensorCount) {
        return WeightLoadError::invalid_header;
    }

    if (manifest->block_count != kExpectedBlockCount) {
        return WeightLoadError::invalid_header;
    }

    if (manifest->topo_count != kExpectedTopoCount) {
        return WeightLoadError::invalid_header;
    }

    if (manifest->info.total_weights_size != kExpectedTotalWeightsSize) {
        return WeightLoadError::size_mismatch;
    }

    return WeightLoadError::none;
}

WeightLoadError extract_tensor_info(
    const ParsedManifest* manifest,
    TensorInfo* out_tensors,
    uint32_t* out_count
) noexcept {
    if (!manifest || !out_tensors || !out_count ||
        (manifest->tensor_count > 0 && !manifest->tensors)) {
        return WeightLoadError::null_argument;
    }
    *out_count = 0;

    uint32_t count = 0;
    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        const ManifestTensor* t = &manifest->tensors[i];
        if (!t->is_weight) continue;

        if (count >= kMaxTensorInfoOutput) break;

        if (t->block_id < 0) return WeightLoadError::parse_error;
        TensorInfo* out = &out_tensors[count];
        *out = TensorInfo{};
        std::strncpy(out->name, t->name, sizeof(out->name) - 1);
        out->name[sizeof(out->name) - 1] = '\0';
        out->block_id = static_cast<uint32_t>(t->block_id);

        // Extract layer from name
        const char* layer_str = std::strstr(t->name, ".layer");
        out->layer_id = layer_str
                            ? static_cast<uint32_t>(
                                  std::atoi(layer_str + kLayerSuffixLength))
                            : 0;

        // Extract parameter name
        const char* param_start = std::strrchr(t->name, '.');
        if (param_start) {
            std::strncpy(out->parameter_name, param_start + 1, sizeof(out->parameter_name) - 1);
            out->parameter_name[sizeof(out->parameter_name) - 1] = '\0';
        }

        // Infer format
        if (std::strcmp(t->dtype, "float16") == 0) {
            out->format = TensorFormat::FP16;
        } else if (std::strcmp(t->dtype, "float32") == 0) {
            out->format = TensorFormat::FP32;
        } else {
            out->format = TensorFormat::UNKNOWN;
        }

        // Dimensions (also sets element_count)
        get_tensor_dimensions_from_manifest(t, &out->channels, &out->height, &out->width, &out->element_count);

        out->is_weight = true;
        // Not every record is consumed (audit: 8 ViT layer3 records are
        // unread metadata); consumption is a graph property this
        // extractor cannot prove, so do not claim it.
        out->is_consumed = false;

        ++count;
    }

    *out_count = count;
    return WeightLoadError::none;
}

const ManifestTensor* find_tensor_by_name(
    const ParsedManifest* manifest,
    const char* name
) noexcept {
    if (!manifest || !name || !manifest->tensors) return nullptr;
    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        if (std::strcmp(manifest->tensors[i].name, name) == 0) {
            return &manifest->tensors[i];
        }
    }
    return nullptr;
}

const ManifestBlock* find_block_by_id(
    const ParsedManifest* manifest,
    int32_t block_id
) noexcept {
    if (!manifest || !manifest->blocks) return nullptr;
    for (uint32_t i = 0; i < manifest->block_count; ++i) {
        if (manifest->blocks[i].block_id == block_id) {
            return &manifest->blocks[i];
        }
    }
    return nullptr;
}

void get_tensor_dimensions_from_manifest(
    const ManifestTensor* tensor,
    uint32_t* out_channels,
    uint32_t* out_height,
    uint32_t* out_width,
    uint32_t* out_element_count
) noexcept {
    if (!out_channels || !out_height || !out_width || !out_element_count) {
        return;
    }
    *out_channels = 0;
    *out_height = 0;
    *out_width = 0;
    *out_element_count = 0;
    if (!tensor) return;

    uint64_t elements = 1;
    for (uint32_t d = 0; d < tensor->shape_rank && d < kMaxShapeRank; ++d) {
        if (tensor->shape[d] != 0 &&
            elements > std::numeric_limits<uint32_t>::max() / tensor->shape[d]) {
            return;  // Element count not representable: report zeros.
        }
        elements *= tensor->shape[d];
    }

    // 1D weights: [elements]. 3D: [C, H, W] (cpu_reference convention).
    // 4D activations: [N, C, H, W]. Rank 3 previously fell into the 4D
    // branch and read shape[3], which a rank-3 tensor does not have.
    switch (tensor->shape_rank) {
        case 1:
            *out_channels = tensor->shape[0];
            *out_height = 1;
            *out_width = 1;
            break;
        case 2:
            *out_channels = tensor->shape[0];
            *out_height = tensor->shape[1];
            *out_width = 1;
            break;
        case 3:
            *out_channels = tensor->shape[0];
            *out_height = tensor->shape[1];
            *out_width = tensor->shape[2];
            break;
        case 4:
            *out_channels = tensor->shape[1];
            *out_height = tensor->shape[2];
            *out_width = tensor->shape[3];
            break;
        default:
            return;
    }
    *out_element_count = static_cast<uint32_t>(elements);
}

WeightLoadError convert_tensor_data(
    const uint8_t* src,
    size_t src_size,
    TensorFormat src_format,
    uint8_t* dst,
    size_t dst_size,
    TensorFormat dst_format
) noexcept {
    if (!src || !dst) return WeightLoadError::null_argument;

    size_t src_elem_size = 0, dst_elem_size = 0;
    if (!tensor_format_element_size(src_format, &src_elem_size) ||
        !tensor_format_element_size(dst_format, &dst_elem_size)) {
        return WeightLoadError::format_unknown;
    }

    if (src_size % src_elem_size != 0) {
        return WeightLoadError::size_mismatch;
    }
    const size_t elem_count = src_size / src_elem_size;
    if (elem_count > std::numeric_limits<size_t>::max() / dst_elem_size ||
        dst_size < elem_count * dst_elem_size) {
        return WeightLoadError::buffer_too_small;
    }

    // Same format - direct copy
    if (src_format == dst_format) {
        std::memcpy(dst, src, src_size);
        return WeightLoadError::none;
    }

    // FP16 <-> FP32 conversion
    if ((src_format == TensorFormat::FP16 && dst_format == TensorFormat::FP32) ||
        (src_format == TensorFormat::FP32 && dst_format == TensorFormat::FP16)) {
        // No FP16<->FP32 conversion yet: fail rather than copy raw bytes.
        return WeightLoadError::conversion_failed;
    }

    return WeightLoadError::conversion_failed;
}

WeightLoadError verify_tensor_integrity(
    const ManifestTensor* tensor,
    const uint8_t* weights_data,
    size_t weights_size
) noexcept {
    if (!tensor || !weights_data) return WeightLoadError::null_argument;

    // Overflow-checked: header + offset + size must not wrap.
    if (tensor->offset > std::numeric_limits<size_t>::max() ||
        tensor->size > std::numeric_limits<size_t>::max() ||
        kWeightsBinHeaderSize > weights_size ||
        static_cast<size_t>(tensor->offset) >
            weights_size - kWeightsBinHeaderSize ||
        static_cast<size_t>(tensor->size) >
            weights_size - kWeightsBinHeaderSize -
                static_cast<size_t>(tensor->offset)) {
        return WeightLoadError::payload_truncated;
    }

    // Could add CRC32 check here
    return WeightLoadError::none;
}

} // namespace pne::gcn8