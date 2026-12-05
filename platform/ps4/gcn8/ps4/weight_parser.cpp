#include "weight_loader.h"
#include <cstring>
#include <cstdio>
#include <cstdint>
#include <algorithm>
#include <vector>

namespace pne::gcn8 {

// ============================================================================
// weights.bin format parser (19-entry header format)
// ============================================================================

// weights.bin header structure (5512 bytes total)
struct WeightsBinHeader {
    uint32_t magic;           // 0x08cda732
    uint32_t version;         // 0
    uint32_t entry_count;     // 19 (number of header entries)
    uint32_t reserved;        // 0
    // Followed by 19 entries of: name (null-terminated) + 24 bytes metadata
};

// Weights bin header entry (after name)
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

// Parse weights.bin header and validate
WeightLoadError parse_weights_bin_header(
    const uint8_t* data,
    size_t data_size,
    std::vector<std::pair<std::string, WeightsBinEntry>>* out_entries
) noexcept {
    if (!data || data_size < 5512 || !out_entries) {
        return WeightLoadError::null_argument;
    }

    // Check minimum size
    if (data_size < 16) {
        return WeightLoadError::invalid_header;
    }

    // Read main header
    const WeightsBinHeader* header = reinterpret_cast<const WeightsBinHeader*>(data);

    // Validate magic
    if (header->magic != 0x08cda732) {
        return WeightLoadError::invalid_magic;
    }

    // Validate version
    if (header->version != 0) {
        return WeightLoadError::version_mismatch;
    }

    // Validate entry count
    if (header->entry_count != 19) {
        return WeightLoadError::invalid_header;
    }

    // Parse entries
    size_t pos = 16;
    out_entries->clear();
    out_entries->reserve(header->entry_count);

    for (uint32_t i = 0; i < header->entry_count; ++i) {
        if (pos >= 5512) {
            return WeightLoadError::payload_truncated;
        }

        // Skip null bytes
        while (pos < 5512 && data[pos] == 0) {
            ++pos;
        }

        if (pos >= 5512) {
            break;
        }

        // Find end of name (null terminator)
        size_t name_start = pos;
        while (pos < 5512 && data[pos] != 0) {
            ++pos;
        }

        if (pos == name_start) {
            // Empty name
            return WeightLoadError::tensor_index_corrupt;
        }

        std::string name(reinterpret_cast<const char*>(data + name_start), pos - name_start);

        // Skip null terminator
        ++pos;

        // Skip any padding nulls
        while (pos < 5512 && data[pos] == 0) {
            ++pos;
        }

        // Read 24-byte entry data
        if (pos + 24 > 5512) {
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

        out_entries->emplace_back(std::move(name), entry);
        pos += 24;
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
    if (!manifest || !payload || !tensor || !out_buffer) {
        return WeightLoadError::null_argument;
    }

    // Calculate packed offset (sequential in manifest weight-tensor order)
    size_t packed_offset = 0;
    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        const ManifestTensor* t = &manifest->tensors[i];
        if (!t->is_weight) continue;
        if (std::strcmp(t->name, tensor->name) == 0) {
            break;
        }
        packed_offset += static_cast<size_t>(t->size);
    }

    // Verify bounds
    if (packed_offset + tensor->size > payload_size) {
        return WeightLoadError::payload_truncated;
    }

    if (tensor->size > out_buffer_size) {
        return WeightLoadError::buffer_too_small;
    }

    // Copy tensor data from packed offset
    std::memcpy(out_buffer, payload + packed_offset, static_cast<size_t>(tensor->size));

    return WeightLoadError::none;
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
) noexcept {
    if (!manifest || !payload || !out_buffer) {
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

    // Calculate packed offset for this weight index
    size_t packed_offset = 0;
    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        const ManifestTensor* t = &manifest->tensors[i];
        if (!t->is_weight) continue;
        if (t == tensor) break;
        packed_offset += static_cast<size_t>(t->size);
    }

    // Verify bounds
    if (packed_offset + tensor->size > payload_size) {
        return WeightLoadError::payload_truncated;
    }

    if (tensor->size > out_buffer_size) {
        return WeightLoadError::buffer_too_small;
    }

    // Copy tensor data
    std::memcpy(out_buffer, payload + packed_offset, static_cast<size_t>(tensor->size));

    if (out_tensor) *out_tensor = tensor;
    if (out_copied_size) *out_copied_size = static_cast<size_t>(tensor->size);

    return WeightLoadError::none;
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
    if (!manifest || !payload || !out_buffer) {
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

    // Calculate packed offset for this weight index
    size_t packed_offset = 0;
    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        const ManifestTensor* t = &manifest->tensors[i];
        if (!t->is_weight) continue;
        if (t == tensor) break;
        packed_offset += static_cast<size_t>(t->size);
    }

    // Verify bounds
    if (packed_offset + tensor->size > payload_size) {
        return WeightLoadError::payload_truncated;
    }

    if (tensor->size > out_buffer_size) {
        return WeightLoadError::buffer_too_small;
    }

    // Copy tensor data
    std::memcpy(out_buffer, payload + packed_offset, static_cast<size_t>(tensor->size));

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
    const BufferAllocation* weight_buffers[8]
) noexcept {
    if (!manifest || !weights_data || !weight_buffers) {
        return WeightLoadError::null_argument;
    }

    // Validate header
    if (weights_size < 5512) {
        return WeightLoadError::invalid_header;
    }

    const uint8_t* payload = weights_data + 5512;
    size_t payload_size = weights_size - 5512;

    // Expected payload size from manifest
    if (payload_size != manifest->info.total_weights_size) {
        return WeightLoadError::size_mismatch;
    }

    // Iterate all weight tensors and load those belonging to this block
    // Map tensors to weight buffers (0-7 for bindings 3-10)
    uint32_t buffer_idx = 0;
    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        const ManifestTensor* tensor = &manifest->tensors[i];
        if (!tensor->is_weight || tensor->block_id != block_id) {
            continue;
        }

        // Simple round-robin assignment to weight buffers
        // Real implementation would use parameter name mapping
        if (buffer_idx >= 8) buffer_idx = 0;

        const BufferAllocation* buffer = weight_buffers[buffer_idx];
        if (!buffer || !buffer->valid) {
            ++buffer_idx;
            continue;
        }

        WeightLoadError err = extract_tensor_from_payload(
            manifest, payload, payload_size, tensor, buffer->cpu_address, buffer->size);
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

    if (!config || !config->manifest || !config->weights_data || !config->block_graph) {
        std::snprintf(result.error_message, sizeof(result.error_message), "Invalid config");
        return result;
    }

    // Validate header
    if (config->weights_size < 5512) {
        std::snprintf(result.error_message, sizeof(result.error_message), "Weights data too small");
        return result;
    }

    const uint8_t* payload = config->weights_data + 5512;
    size_t payload_size = config->weights_size - 5512;

    // Expected payload size from manifest
    if (payload_size != config->manifest->info.total_weights_size) {
        std::snprintf(result.error_message, sizeof(result.error_message), "Payload size mismatch");
        return result;
    }

    // Verify weight buffers are available
    for (int i = 0; i < 8; ++i) {
        if (!config->weight_buffers[i] || !config->weight_buffers[i]->valid) {
            std::snprintf(result.error_message, sizeof(result.error_message), "Weight buffer %d not valid", i);
            return result;
        }
    }

    // Load weights for each block
    for (uint32_t block_id = 0; block_id < NeuralBlockGraph::kNumBlocks; ++block_id) {
        const BlockExecutionContext& block = config->block_graph->blocks[block_id];
        if (block.weight_count > 0) {
            WeightLoadError block_err = load_block_weights_from_manifest(
                block_id, config->manifest, config->weights_data, config->weights_size, config->weight_buffers);
            if (block_err != WeightLoadError::none) {
                std::snprintf(result.error_message, sizeof(result.error_message),
                    "Block %u weight load failed: %s", block_id, weight_load_error_string(block_err));
                return result;
            }
            result.blocks_with_weights++;
            result.weights_loaded += block.weight_count;
        }
    }

    // Calculate total bytes copied
    for (uint32_t i = 0; i < config->manifest->tensor_count; ++i) {
        const ManifestTensor* t = &config->manifest->tensors[i];
        if (t->is_weight) {
            result.bytes_copied += t->size;
        }
    }

    result.success = true;
    return result;
}

// Load weights for a specific execution node
WeightLoadError load_node_weights(
    int32_t node_id,
    const ParsedManifest* manifest,
    const uint8_t* weights_data,
    size_t weights_size,
    const BufferAllocation* weight_buffers[8],
    const NeuralBlockGraph* block_graph
) noexcept {
    if (!manifest || !weights_data || !weight_buffers || !block_graph) {
        return WeightLoadError::null_argument;
    }

    // Validate header and get payload
    if (weights_size < 5512) {
        return WeightLoadError::invalid_header;
    }

    const uint8_t* payload = weights_data + 5512;
    size_t payload_size = weights_size - 5512;

    if (payload_size != manifest->info.total_weights_size) {
        return WeightLoadError::size_mismatch;
    }

    // Find the block for this node
    if (node_id < 0 || node_id >= static_cast<int32_t>(block_graph->node_count)) {
        return WeightLoadError::parse_error;
    }

    const BlockExecutionContext* node = &block_graph->nodes[node_id];
    int32_t block_id = node->block_id;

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

    // Load manifest
    char manifest_path[512];
    std::snprintf(manifest_path, sizeof(manifest_path), "%s/manifest.json", model_dir);

    WeightLoadError err = parse_manifest_file(manifest_path, out_manifest);
    if (err != WeightLoadError::none) {
        return err;
    }

    // Load weights.bin
    char weights_path[512];
    std::snprintf(weights_path, sizeof(weights_path), "%s/weights.bin", model_dir);

    FILE* f = std::fopen(weights_path, "rb");
    if (!f) {
        free_parsed_manifest(out_manifest);
        return WeightLoadError::file_not_found;
    }

    std::fseek(f, 0, SEEK_END);
    size_t file_size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);

    *out_weights_data = static_cast<uint8_t*>(std::malloc(file_size));
    if (!*out_weights_data) {
        std::fclose(f);
        free_parsed_manifest(out_manifest);
        return WeightLoadError::buffer_too_small;
    }

    size_t read_size = std::fread(*out_weights_data, 1, file_size, f);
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
    if (!weights_path || !manifest) {
        return WeightLoadError::null_argument;
    }

    FILE* f = std::fopen(weights_path, "rb");
    if (!f) {
        return WeightLoadError::file_not_found;
    }

    std::fseek(f, 0, SEEK_END);
    size_t file_size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);

    // Minimum size: header (5512) + payload (manifest total_weights_size)
    size_t expected_min_size = 5512 + manifest->info.total_weights_size;
    if (file_size < expected_min_size) {
        std::fclose(f);
        return WeightLoadError::size_mismatch;
    }

    // Read header only for validation
    std::vector<uint8_t> header_data(5512);
    size_t read_size = std::fread(header_data.data(), 1, 5512, f);
    std::fclose(f);

    if (read_size != 5512) {
        return WeightLoadError::payload_truncated;
    }

    // Parse and validate header
    std::vector<std::pair<std::string, WeightsBinEntry>> entries;
    WeightLoadError err = parse_weights_bin_header(header_data.data(), 5512, &entries);
    if (err != WeightLoadError::none) {
        return err;
    }

    // Verify first entry matches first weight tensor
    if (!entries.empty()) {
        const ManifestTensor* first_tensor = nullptr;
        for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
            if (manifest->tensors[i].is_weight) {
                first_tensor = &manifest->tensors[i];
                break;
            }
        }

        if (first_tensor) {
            if (entries[0].first != first_tensor->name) {
                return WeightLoadError::tensor_index_corrupt;
            }
            if (entries[0].second.size != first_tensor->size) {
                return WeightLoadError::size_mismatch;
            }
        }
    }

    // Validate payload by extracting first few tensors
    std::vector<uint8_t> payload_data(manifest->info.total_weights_size);
    read_size = std::fread(payload_data.data(), 1, manifest->info.total_weights_size, f);
    if (read_size != manifest->info.total_weights_size) {
        return WeightLoadError::payload_truncated;
    }

    // Verify first 3 weight tensors
    size_t packed_offset = 0;
    uint32_t verified = 0;
    for (uint32_t i = 0; i < manifest->tensor_count && verified < 3; ++i) {
        const ManifestTensor* t = &manifest->tensors[i];
        if (!t->is_weight) continue;

        if (packed_offset + t->size > payload_data.size()) {
            return WeightLoadError::payload_truncated;
        }

        // Just verify we can read it (no hash check without reference)
        packed_offset += static_cast<size_t>(t->size);
        ++verified;
    }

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

    FILE* f = std::fopen(manifest_path, "rb");
    if (!f) {
        return WeightLoadError::file_not_found;
    }

    std::fseek(f, 0, SEEK_END);
    size_t file_size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);

    if (file_size == 0 || file_size > 1024 * 1024) {  // Max 1MB
        std::fclose(f);
        return WeightLoadError::parse_error;
    }

    std::vector<char> buffer(file_size + 1);
    size_t read_size = std::fread(buffer.data(), 1, file_size, f);
    std::fclose(f);

    if (read_size != file_size) {
        return WeightLoadError::parse_error;
    }

    buffer[file_size] = '\0';

    // Parse JSON manually (simplified - in production use cJSON or similar)
    const char* json = buffer.data();

    // Parse version
    const char* ver_major = std::strstr(json, "\"version_major\"");
    const char* ver_minor = std::strstr(json, "\"version_minor\"");
    const char* ver_patch = std::strstr(json, "\"version_patch\"");
    const char* model_name = std::strstr(json, "\"model_name\"");
    const char* source_commit = std::strstr(json, "\"source_commit\"");
    const char* weights_sha = std::strstr(json, "\"weights_sha256\"");
    const char* total_weights = std::strstr(json, "\"total_weights_size\"");
    const char* max_intermediate = std::strstr(json, "\"max_intermediate_size\"");
    const char* max_dispatch = std::strstr(json, "\"max_dispatch_threads\"");

    if (!ver_major || !ver_minor || !ver_patch || !model_name || !source_commit) {
        return WeightLoadError::parse_error;
    }

    // Simple extraction (in production, use proper JSON parser)
    auto extract_int = [](const char* ptr) -> uint64_t {
        while (*ptr && (*ptr < '0' || *ptr > '9')) ++ptr;
        uint64_t val = 0;
        while (*ptr >= '0' && *ptr <= '9') {
            val = val * 10 + (*ptr - '0');
            ++ptr;
        }
        return val;
    };

    auto extract_string = [](const char* ptr, char* out, size_t out_size) -> bool {
        ptr = std::strchr(ptr, '\"');
        if (!ptr) return false;
        ++ptr;  // Skip opening quote
        const char* end = std::strchr(ptr, '\"');
        if (!end) return false;
        size_t len = end - ptr;
        if (len >= out_size) len = out_size - 1;
        std::memcpy(out, ptr, len);
        out[len] = '\0';
        return true;
    };

    out_manifest->info.version_major = static_cast<uint32_t>(extract_int(ver_major));
    out_manifest->info.version_minor = static_cast<uint32_t>(extract_int(ver_minor));
    out_manifest->info.version_patch = static_cast<uint32_t>(extract_int(ver_patch));
    extract_string(model_name, out_manifest->info.model_name, sizeof(out_manifest->info.model_name));
    extract_string(source_commit, out_manifest->info.source_commit, sizeof(out_manifest->info.source_commit));

    // Parse weights_sha256 array
    if (weights_sha) {
        const char* p = weights_sha;
        for (int i = 0; i < 4; ++i) {
            p = std::strchr(p, '[');
            if (!p) p = std::strchr(p, ',');
            if (!p) break;
            ++p;
            out_manifest->info.weights_sha256[i] = extract_int(p);
        }
    }

    out_manifest->info.total_weights_size = extract_int(total_weights);
    out_manifest->info.max_intermediate_size = extract_int(max_intermediate);
    out_manifest->info.max_dispatch_threads = static_cast<uint32_t>(extract_int(max_dispatch));

    // Parse tensors array - find "tensors": [
    const char* tensors_start = std::strstr(json, "\"tensors\"");
    if (!tensors_start) return WeightLoadError::parse_error;
    tensors_start = std::strchr(tensors_start, '[');
    if (!tensors_start) return WeightLoadError::parse_error;
    ++tensors_start;

    // Count tensors by counting '{' in tensors array
    uint32_t tensor_count = 0;
    const char* p = tensors_start;
    int brace_depth = 0;
    while (*p && *p != ']') {
        if (*p == '{') {
            if (brace_depth == 0) ++tensor_count;
            ++brace_depth;
        } else if (*p == '}') {
            --brace_depth;
        }
        ++p;
    }

    if (tensor_count == 0) return WeightLoadError::parse_error;

    out_manifest->tensors = static_cast<ManifestTensor*>(std::calloc(tensor_count, sizeof(ManifestTensor)));
    out_manifest->tensor_count = tensor_count;

    // Parse each tensor (simplified - in production use proper JSON parser)
    p = tensors_start;
    for (uint32_t i = 0; i < tensor_count; ++i) {
        ManifestTensor* t = &out_manifest->tensors[i];

        // Find next '{'
        p = std::strchr(p, '{');
        if (!p) break;
        ++p;

        // Extract fields
        const char* name_ptr = std::strstr(p, "\"name\"");
        const char* offset_ptr = std::strstr(p, "\"offset\"");
        const char* size_ptr = std::strstr(p, "\"size\"");
        const char* dtype_ptr = std::strstr(p, "\"dtype\"");
        const char* layout_ptr = std::strstr(p, "\"layout\"");
        const char* shape_ptr = std::strstr(p, "\"shape\"");
        const char* block_ptr = std::strstr(p, "\"block_id\"");
        const char* is_input_ptr = std::strstr(p, "\"is_input\"");
        const char* is_output_ptr = std::strstr(p, "\"is_output\"");
        const char* is_weight_ptr = std::strstr(p, "\"is_weight\"");
        const char* is_intermediate_ptr = std::strstr(p, "\"is_intermediate\"");

        if (name_ptr) extract_string(name_ptr, t->name, sizeof(t->name));
        if (offset_ptr) t->offset = extract_int(offset_ptr);
        if (size_ptr) t->size = extract_int(size_ptr);
        if (dtype_ptr) extract_string(dtype_ptr, t->dtype, sizeof(t->dtype));
        if (layout_ptr) extract_string(layout_ptr, t->layout, sizeof(t->layout));
        if (block_ptr) t->block_id = static_cast<int32_t>(extract_int(block_ptr));
        if (is_input_ptr) t->is_input = (std::strstr(is_input_ptr, "true") != nullptr);
        if (is_output_ptr) t->is_output = (std::strstr(is_output_ptr, "true") != nullptr);
        if (is_weight_ptr) t->is_weight = (std::strstr(is_weight_ptr, "true") != nullptr);
        if (is_intermediate_ptr) t->is_intermediate = (std::strstr(is_intermediate_ptr, "true") != nullptr);

        // Parse shape array
        if (shape_ptr) {
            const char* s = std::strchr(shape_ptr, '[');
            if (s) {
                ++s;
                for (int d = 0; d < 4; ++d) {
                    while (*s && (*s < '0' || *s > '9')) ++s;
                    if (*s < '0' || *s > '9') break;
                    t->shape[d] = static_cast<uint32_t>(extract_int(s));
                    ++t->shape_rank;
                    s = std::strchr(s, ',');
                    if (!s) break;
                    ++s;
                }
            }
        }

        // Move past this tensor
        p = std::strchr(p, '}');
        if (!p) break;
        ++p;
    }

    // Parse blocks array
    const char* blocks_start = std::strstr(json, "\"blocks\"");
    if (!blocks_start) return WeightLoadError::parse_error;
    blocks_start = std::strchr(blocks_start, '[');
    if (!blocks_start) return WeightLoadError::parse_error;
    ++blocks_start;

    uint32_t block_count = 0;
    p = blocks_start;
    brace_depth = 0;
    while (*p && *p != ']') {
        if (*p == '{') {
            if (brace_depth == 0) ++block_count;
            ++brace_depth;
        } else if (*p == '}') {
            --brace_depth;
        }
        ++p;
    }

    if (block_count == 0) return WeightLoadError::parse_error;

    out_manifest->blocks = static_cast<ManifestBlock*>(std::calloc(block_count, sizeof(ManifestBlock)));
    out_manifest->block_count = block_count;

    // Parse each block
    p = blocks_start;
    for (uint32_t i = 0; i < block_count; ++i) {
        ManifestBlock* b = &out_manifest->blocks[i];

        p = std::strchr(p, '{');
        if (!p) break;
        ++p;

        const char* name_ptr = std::strstr(p, "\"name\"");
        const char* op_ptr = std::strstr(p, "\"op_type\"");
        const char* id_ptr = std::strstr(p, "\"block_id\"");
        const char* inputs_ptr = std::strstr(p, "\"inputs\"");
        const char* outputs_ptr = std::strstr(p, "\"outputs\"");

        if (name_ptr) extract_string(name_ptr, b->name, sizeof(b->name));
        if (op_ptr) extract_string(op_ptr, b->op_type, sizeof(b->op_type));
        if (id_ptr) b->block_id = static_cast<int32_t>(extract_int(id_ptr));

        // Parse inputs
        if (inputs_ptr) {
            const char* s = std::strchr(inputs_ptr, '[');
            if (s) {
                ++s;
                for (int in = 0; in < 16; ++in) {
                    while (*s && *s != '\"') ++s;
                    if (!*s || *s != '\"') break;
                    ++s;
                    const char* e = std::strchr(s, '\"');
                    if (!e) break;
                    size_t len = e - s;
                    if (len < sizeof(b->input_names[0])) {
                        std::memcpy(b->input_names[in], s, len);
                        b->input_names[in][len] = '\0';
                        ++b->input_count;
                    }
                    s = e + 1;
                }
            }
        }

        // Parse outputs
        if (outputs_ptr) {
            const char* s = std::strchr(outputs_ptr, '[');
            if (s) {
                ++s;
                for (int out = 0; out < 16; ++out) {
                    while (*s && *s != '\"') ++s;
                    if (!*s || *s != '\"') break;
                    ++s;
                    const char* e = std::strchr(s, '\"');
                    if (!e) break;
                    size_t len = e - s;
                    if (len < sizeof(b->output_names[0])) {
                        std::memcpy(b->output_names[out], s, len);
                        b->output_names[out][len] = '\0';
                        ++b->output_count;
                    }
                    s = e + 1;
                }
            }
        }

        p = std::strchr(p, '}');
        if (!p) break;
        ++p;
    }

    // Parse topo_order array
    const char* topo_start = std::strstr(json, "\"topo_order\"");
    if (!topo_start) return WeightLoadError::parse_error;
    topo_start = std::strchr(topo_start, '[');
    if (!topo_start) return WeightLoadError::parse_error;
    ++topo_start;

    // Count elements
    uint32_t topo_count = 0;
    p = topo_start;
    while (*p && *p != ']') {
        if (*p >= '0' && *p <= '9') {
            ++topo_count;
            while (*p >= '0' && *p <= '9') ++p;
        }
        ++p;
    }

    out_manifest->topo_order = static_cast<int32_t*>(std::calloc(topo_count, sizeof(int32_t)));
    out_manifest->topo_count = topo_count;

    p = topo_start;
    for (uint32_t i = 0; i < topo_count; ++i) {
        while (*p && (*p < '0' || *p > '9')) ++p;
        if (!*p) break;
        out_manifest->topo_order[i] = static_cast<int32_t>(extract_int(p));
    }

    return WeightLoadError::none;
}

void free_parsed_manifest(ParsedManifest* manifest) noexcept {
    if (!manifest) return;
    if (manifest->tensors) {
        std::free(manifest->tensors);
        manifest->tensors = nullptr;
    }
    if (manifest->blocks) {
        std::free(manifest->blocks);
        manifest->blocks = nullptr;
    }
    if (manifest->topo_order) {
        std::free(manifest->topo_order);
        manifest->topo_order = nullptr;
    }
    manifest->tensor_count = 0;
    manifest->block_count = 0;
    manifest->topo_count = 0;
}

WeightLoadError validate_manifest(const ParsedManifest* manifest) noexcept {
    if (!manifest) return WeightLoadError::null_argument;

    if (manifest->info.version_major != 310 ||
        manifest->info.version_minor != 8 ||
        manifest->info.version_patch != 3) {
        return WeightLoadError::version_mismatch;
    }

    if (std::strcmp(manifest->info.model_name, "DLSS-NR") != 0) {
        return WeightLoadError::invalid_header;
    }

    if (manifest->tensor_count != 153) {
        return WeightLoadError::invalid_header;
    }

    if (manifest->block_count != 105) {
        return WeightLoadError::invalid_header;
    }

    if (manifest->topo_count != 106) {
        return WeightLoadError::invalid_header;
    }

    if (manifest->info.total_weights_size != 147689898) {
        return WeightLoadError::size_mismatch;
    }

    return WeightLoadError::none;
}

WeightLoadError extract_tensor_info(
    const ParsedManifest* manifest,
    TensorInfo* out_tensors,
    uint32_t* out_count
) noexcept {
    if (!manifest || !out_tensors || !out_count) {
        return WeightLoadError::null_argument;
    }

    uint32_t count = 0;
    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        const ManifestTensor* t = &manifest->tensors[i];
        if (!t->is_weight) continue;

        if (count >= 200) break;  // Max output

        TensorInfo* out = &out_tensors[count];
        std::strncpy(out->name, t->name, sizeof(out->name) - 1);
        out->block_id = static_cast<uint32_t>(t->block_id);

        // Extract layer from name
        const char* layer_str = std::strstr(t->name, ".layer");
        out->layer_id = layer_str ? static_cast<uint32_t>(std::atoi(layer_str + 6)) : 0;

        // Extract parameter name
        const char* param_start = std::strrchr(t->name, '.');
        if (param_start) {
            std::strncpy(out->parameter_name, param_start + 1, sizeof(out->parameter_name) - 1);
        }

        // Infer format
        if (std::strcmp(t->dtype, "float16") == 0) {
            out->format = TensorFormat::FP16;
        } else if (std::strcmp(t->dtype, "float32") == 0) {
            out->format = TensorFormat::FP32;
        } else {
            out->format = TensorFormat::UNKNOWN;
        }

        out->element_count = 1;
        for (uint32_t d = 0; d < t->shape_rank; ++d) {
            out->element_count *= t->shape[d];
        }

        // Get dimensions
        get_tensor_dimensions_from_manifest(t, &out->channels, &out->height, &out->width, &out->element_count);

        out->is_weight = true;
        out->is_consumed = true;  // All weight tensors in manifest are consumed

        ++count;
    }

    *out_count = count;
    return WeightLoadError::none;
}

const ManifestTensor* find_tensor_by_name(
    const ParsedManifest* manifest,
    const char* name
) noexcept {
    if (!manifest || !name) return nullptr;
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
    if (!manifest) return nullptr;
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
    if (!tensor) return;

    // For 1D tensors (weights), shape is [elements]
    // For 4D tensors (activations), shape is [N, C, H, W]
    if (tensor->shape_rank == 1) {
        *out_channels = tensor->shape[0];
        *out_height = 1;
        *out_width = 1;
        *out_element_count = tensor->shape[0];
    } else if (tensor->shape_rank >= 3) {
        // NCHW format
        *out_channels = tensor->shape[1];
        *out_height = tensor->shape[2];
        *out_width = tensor->shape[3];
        *out_element_count = tensor->shape[0] * tensor->shape[1] * tensor->shape[2] * tensor->shape[3];
    } else {
        *out_channels = 0;
        *out_height = 0;
        *out_width = 0;
        *out_element_count = 0;
    }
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
    switch (src_format) {
        case TensorFormat::FP32: src_elem_size = 4; break;
        case TensorFormat::FP16: src_elem_size = 2; break;
        case TensorFormat::E4M3: src_elem_size = 1; break;
        case TensorFormat::INT32: src_elem_size = 4; break;
        case TensorFormat::UINT8: src_elem_size = 1; break;
        default: return WeightLoadError::format_unknown;
    }
    switch (dst_format) {
        case TensorFormat::FP32: dst_elem_size = 4; break;
        case TensorFormat::FP16: dst_elem_size = 2; break;
        case TensorFormat::E4M3: dst_elem_size = 1; break;
        case TensorFormat::INT32: dst_elem_size = 4; break;
        case TensorFormat::UINT8: dst_elem_size = 1; break;
        default: return WeightLoadError::format_unknown;
    }

    size_t elem_count = src_size / src_elem_size;
    if (dst_size < elem_count * dst_elem_size) {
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
        // Simplified - in production use proper conversion
        // For now, just copy bytes (will be incorrect for cross-format)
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

    if (weights_size < 5512 + tensor->offset + tensor->size) {
        return WeightLoadError::payload_truncated;
    }

    // Could add CRC32 check here
    return WeightLoadError::none;
}

} // namespace pne::gcn8