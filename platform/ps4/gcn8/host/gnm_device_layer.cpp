#include "gnm_device_layer.h"

namespace pne::gcn8 {
namespace {

constexpr std::uint64_t kArenaAlignment = 2ull * 1024 * 1024;
constexpr std::uint64_t kArenaCap = 64ull * 1024 * 1024;
constexpr std::uint32_t kStageDwords = 38;  // gnm_cs_backend budget
// (SetCsShader 25 + user-data 4 + DispatchDirect 9)
constexpr std::uint32_t kEopDwords = 6;
constexpr std::uint32_t kWaitDwords = 7;
constexpr std::uint32_t kDmaChunkMax = 0x1ffffc;
constexpr std::uint64_t kGpuAlignment = 256;     // cmdbuf/code/table
constexpr std::uint64_t kStagingAlignment = 64;
constexpr std::uint64_t kFenceLabelBytes = 8;    // EOP label
constexpr std::uint32_t kDwordBytes = 4;
constexpr std::uint32_t kDmaPacketDwords = 7;    // per DMA_DATA packet
constexpr std::uint32_t kBytesPerPixel = 4;      // RGBA8

bool align_up(std::uint64_t v, std::uint64_t a, std::uint64_t* out) noexcept {
    if (v > ~0ull - (a - 1)) return false;
    *out = (v + a - 1) & ~(a - 1);
    return true;
}

}  // namespace

GnmDeviceError build_device_arena(const DeviceArenaRequest& req,
                                  DeviceArenaLayout* out) noexcept {
    if (!out) return GnmDeviceError::null_input;
    if (!req.cmdbuf_bytes || !req.code_bytes)
        return GnmDeviceError::bad_size;
    DeviceArenaLayout layout{};
    std::uint64_t cursor = 0;
    auto place = [&](std::uint64_t size, std::uint64_t alignment,
                     std::uint64_t* offset) {
        if (!align_up(cursor, alignment, offset)) return false;
        if (size > ~0ull - *offset) return false;
        cursor = *offset + size;
        return true;
    };
    if (!place(req.cmdbuf_bytes, kGpuAlignment, &layout.cmdbuf_offset) ||
        !place(req.code_bytes, kGpuAlignment, &layout.code_offset) ||
        !place(req.table_bytes, kGpuAlignment, &layout.table_offset) ||
        !place(req.staging_bytes, kStagingAlignment,
               &layout.staging_offset) ||
        !place(kFenceLabelBytes, kFenceLabelBytes, &layout.fence_offset))
        return GnmDeviceError::overflow;
    if (!align_up(cursor, kArenaAlignment, &layout.total_bytes))
        return GnmDeviceError::overflow;
    if (layout.total_bytes > kArenaCap) return GnmDeviceError::bad_size;
    *out = layout;
    return GnmDeviceError::none;
}

GnmDeviceError build_fence_plan(std::uint64_t label_gpu_addr,
                                std::uint64_t sequence,
                                FencePlan* out) noexcept {
    if (!out) return GnmDeviceError::null_input;
    if (!label_gpu_addr || (label_gpu_addr & (kFenceLabelBytes - 1)) ||
        (label_gpu_addr >> 48))
        return GnmDeviceError::bad_address;
    if (!sequence) return GnmDeviceError::bad_size;
    FencePlan plan{};
    plan.label_gpu_addr = label_gpu_addr;
    plan.expected_value = sequence;
    *out = plan;
    return GnmDeviceError::none;
}

GnmDeviceError build_submission_plan(std::uint32_t stage_count,
                                     std::uint32_t cmdbuf_capacity_dwords,
                                     std::uint32_t scratch_bytes_max,
                                     bool scratch_qualified,
                                     SubmissionPlan* out) noexcept {
    if (!out) return GnmDeviceError::null_input;
    if (!stage_count) return GnmDeviceError::bad_size;
    if (scratch_bytes_max && !scratch_qualified)
        return GnmDeviceError::scratch_unqualified;
    const std::uint64_t total =
        static_cast<std::uint64_t>(stage_count) * kStageDwords +
        static_cast<std::uint64_t>(stage_count - 1) *
            (kEopDwords + kWaitDwords) +
        kEopDwords;
    if (total > cmdbuf_capacity_dwords)
        return GnmDeviceError::cmdbuf_too_small;
    SubmissionPlan plan{};
    plan.stage_count = stage_count;
    plan.total_dwords = static_cast<std::uint32_t>(total);
    plan.dcb_size_bytes = plan.total_dwords * kDwordBytes;
    *out = plan;
    return GnmDeviceError::none;
}

GnmDeviceError build_blit_plan(std::uint32_t width_px,
                               std::uint32_t height_px,
                               std::uint32_t staging_pitch_bytes,
                               std::uint32_t frame_pitch_bytes,
                               bool frame_linear,
                               BlitPlan* out) noexcept {
    if (!out) return GnmDeviceError::null_input;
    if (!frame_linear) return GnmDeviceError::bad_blit_geometry;
    const std::uint64_t row_bytes =
        static_cast<std::uint64_t>(width_px) * kBytesPerPixel;
    // row_bytes is a multiple of kBytesPerPixel by construction;
    // the pitches still have to be dword-aligned.
    if (!width_px || !height_px || staging_pitch_bytes < row_bytes ||
        frame_pitch_bytes < row_bytes || (staging_pitch_bytes & 3) ||
        (frame_pitch_bytes & 3))
        return GnmDeviceError::bad_blit_geometry;
    const std::uint64_t chunks_per_row =
        (row_bytes + kDmaChunkMax - 1) / kDmaChunkMax;
    const std::uint64_t packets = chunks_per_row * height_px;
    if (packets > 0xffffffffull / kDmaPacketDwords)
        return GnmDeviceError::overflow;
    BlitPlan plan{};
    plan.row_count = height_px;
    plan.packets = static_cast<std::uint32_t>(packets);
    plan.cmdbuf_dwords = plan.packets * kDmaPacketDwords;
    plan.bytes_copied = row_bytes * height_px;
    *out = plan;
    return GnmDeviceError::none;
}

const char* gnm_device_error_string(GnmDeviceError error) noexcept {
    switch (error) {
        case GnmDeviceError::none: return "none";
        case GnmDeviceError::null_input: return "null_input";
        case GnmDeviceError::bad_size: return "bad_size";
        case GnmDeviceError::bad_alignment: return "bad_alignment";
        case GnmDeviceError::overflow: return "overflow";
        case GnmDeviceError::bad_address: return "bad_address";
        case GnmDeviceError::cmdbuf_too_small: return "cmdbuf_too_small";
        case GnmDeviceError::scratch_unqualified:
            return "scratch_unqualified";
        case GnmDeviceError::bad_blit_geometry:
            return "bad_blit_geometry";
    }
    return "unknown";
}

}  // namespace pne::gcn8
