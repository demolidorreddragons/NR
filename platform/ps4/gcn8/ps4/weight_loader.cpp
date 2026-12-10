#include "weight_loader.h"

// This translation unit previously implemented an invented packed-stage
// container (magic header + tensor index table, total_size checked
// against the manifest weights.bin payload size instead of the audited
// 147,683,778-byte packed stage, and WeightLoadConfig fields that do
// not exist). It was linked by no target and did not compile. Per
// docs/DLSSNR_310_8_3_LAYOUT_AUDIT.md the packed stage is raw payload
// whose 153 tensor slices exactly cover the file, so there is no
// in-file header/index to parse: validated packed-v1 loading lives in
// platform/ps4/gcn8/host/packed_model_loader.cpp (mirror of
// tools/validate_model_manifest.py); weight_parser.cpp is the legacy,
// incompatible manifest + weights.bin path. Only the error-string
// helper declared in weight_loader.h remains here.

namespace pne::gcn8 {

const char* weight_load_error_string(WeightLoadError error) noexcept {
    switch (error) {
        case WeightLoadError::none: return "none";
        case WeightLoadError::invalid_header: return "invalid header";
        case WeightLoadError::invalid_magic: return "invalid magic";
        case WeightLoadError::version_mismatch: return "version mismatch";
        case WeightLoadError::size_mismatch: return "size mismatch";
        case WeightLoadError::sha256_mismatch: return "SHA-256 mismatch";
        case WeightLoadError::tensor_index_corrupt: return "tensor index corrupt";
        case WeightLoadError::payload_truncated: return "payload truncated";
        case WeightLoadError::buffer_too_small: return "buffer too small";
        case WeightLoadError::weight_buffer_null: return "weight buffer null";
        case WeightLoadError::format_unknown: return "format unknown";
        case WeightLoadError::conversion_failed: return "conversion failed";
        case WeightLoadError::null_argument: return "null argument";
        case WeightLoadError::file_not_found: return "file not found";
        case WeightLoadError::parse_error: return "parse error";
    }
    return "unknown";
}

}  // namespace pne::gcn8
