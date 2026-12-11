#pragma once
#include <cstddef>
#include <cstdint>

namespace pne::gcn8 {

// Host-side GNM device-layer contract, built only from the
// pinned OpenGNM sources in opengnm/. It plans exactly what the
// device layer will do; it issues nothing itself.
//
// Evidence:
// - Direct memory: sceGnmDirectMemoryAllocate aligns size up to
//   a power-of-two alignment, type WC_GARLIC (3), protection
//   CPU_GPU_RW bits (gnm_helpers.h, src/helpers.c). The Orbis
//   path is sceKernelAllocateDirectMemory +
//   sceKernelMapDirectMemory; the mapped VA is what the smoke
//   test hands to the GPU as an address (tests/hardware_smoke.c:
//   2 MiB garlic block, 2 MiB alignment, cmdbuf at mapped base,
//   EOP label at the tail, CPU polls the label).
// - Fence: sceGnmDrawCmdEventWriteEop emits 6 dwords; CS_DONE
//   is event 0x2f, CACHE_FLUSH_AND_INV_TS_EVENT 0x14; data64
//   needs an 8-byte aligned address < 2^48
//   (src/drawcommandbuffer.c, gnm_types.h). WaitMem and
//   WaitGraphicsWrite (ACQUIRE_MEM) emit 7 dwords each.
// - Blit: sceGnmDrawCmdCopyMemory is DMA_DATA, 7 dwords per
//   chunk of at most 0x1ffffc bytes, CP_SYNC set; addresses and
//   size must be 4-byte multiples.
// - Submission: sceGnmSubmitCommandBuffers(1, dcb_addrs,
//   dcb_sizes_in_bytes, NULL, NULL) then sceGnmSubmitDone
//   (gnmdriver.h, hardware_smoke.c).
// Scratch/hook-submission gating lives in gnm_submit_gate.h
// (current 20 shaders need no scratch). Still blocked:
// submitting from inside the GoldHEN plugin hook (thread/queue
// ownership unproven) and title framebuffer identity (stage 8).

enum class GnmDeviceError {
    none,
    null_input,
    bad_size,
    bad_alignment,
    overflow,
    bad_address,
    cmdbuf_too_small,
    scratch_unqualified,
    bad_blit_geometry,
};

struct DeviceArenaRequest {
    std::uint64_t cmdbuf_bytes = 0;
    std::uint64_t code_bytes = 0;     // all stage .sb code
    std::uint64_t table_bytes = 0;    // indirect resource tables
    std::uint64_t staging_bytes = 0;  // bubble/menu RGBA8 staging
};

struct DeviceArenaLayout {
    std::uint64_t cmdbuf_offset = 0;
    std::uint64_t code_offset = 0;     // 256-byte aligned (pgmlo)
    std::uint64_t table_offset = 0;
    std::uint64_t staging_offset = 0;
    std::uint64_t fence_offset = 0;    // 8-byte EOP label
    std::uint64_t total_bytes = 0;     // aligned up to 2 MiB
    std::uint32_t memory_type = 3;     // WC_GARLIC
    std::uint32_t protection = 0x33;   // CPU_GPU_RW bits
};

// One garlic direct-memory block holding everything, mirroring
// the smoke test's single allocation. Fail-closed on zero
// cmdbuf/code, overflow, or an arena over the sanity cap.
GnmDeviceError build_device_arena(const DeviceArenaRequest& req,
                                  DeviceArenaLayout* out) noexcept;

struct FencePlan {
    std::uint32_t event_type = 0x2f;  // CS_DONE
    std::uint32_t data_sel = 2;       // SEND_DATA64
    std::uint64_t label_gpu_addr = 0;
    std::uint64_t expected_value = 0;
    std::uint32_t eop_dwords = 6;
    std::uint32_t wait_mem_dwords = 7;
    std::uint32_t acquire_dwords = 7;
};

// EOP fence the CPU polls (smoke-test pattern). Sequence must
// be nonzero so a stale label can never read as done.
GnmDeviceError build_fence_plan(std::uint64_t label_gpu_addr,
                                std::uint64_t sequence,
                                FencePlan* out) noexcept;

struct SubmissionPlan {
    std::uint32_t stage_count = 0;
    std::uint32_t total_dwords = 0;
    std::uint32_t dcb_size_bytes = 0;  // for SubmitCommandBuffers
    bool submit_done_required = true;
};

// Whole-frame command stream budget: per stage the backend's
// 38 dwords, an EOP fence + WaitMem between stages, and a
// final EOP fence the CPU polls before reading results.
// scratch_bytes_max > 0 blocks unless the caller carries
// device evidence qualifying scratch programming.
GnmDeviceError build_submission_plan(std::uint32_t stage_count,
                                     std::uint32_t cmdbuf_capacity_dwords,
                                     std::uint32_t scratch_bytes_max,
                                     bool scratch_qualified,
                                     SubmissionPlan* out) noexcept;

struct BlitPlan {
    std::uint32_t row_count = 0;
    std::uint32_t packets = 0;       // DMA_DATA packets
    std::uint32_t cmdbuf_dwords = 0; // 7 per packet
    std::uint64_t bytes_copied = 0;
};

// Row-wise DMA copy of linear RGBA8 staging into a linear
// frame (bubble/menu blit). Tiled/checkerboard frames are
// rejected: their layout is stage-8 device evidence.
GnmDeviceError build_blit_plan(std::uint32_t width_px,
                               std::uint32_t height_px,
                               std::uint32_t staging_pitch_bytes,
                               std::uint32_t frame_pitch_bytes,
                               bool frame_linear,
                               BlitPlan* out) noexcept;

const char* gnm_device_error_string(GnmDeviceError error) noexcept;

}  // namespace pne::gcn8
