/**
 * @file framebuffer_capture.cpp
 * @brief GNM Framebuffer Capture Implementation
 *
 * Safe GPU readback for PS4 Pro Neural Engine.
 * Uses async copy to staging buffers with fence synchronization.
 */

#include "framebuffer_capture.hpp"
#include "telemetry.hpp"
#include <gnm.h>
#include <gnmx.h>
#include <kernel.h>
#include <string.h>
#include <new>

// ============================================================================
// Internal State
// ============================================================================

namespace pne {
namespace capture {

struct FrameSlot {
    PneFrameCapture capture;
    bool in_use;
    Gnm::GfxCmdBuffer* copy_cmd_buffer;  // Dedicated copy command buffer
    Gnm::Fence copy_fence;
};

struct CaptureContext {
    // Configuration
    uint32_t max_frames_in_flight;

    // Frame ring buffer
    FrameSlot* frames;
    uint32_t frame_head;      // Next to acquire
    uint32_t frame_tail;      // Next to release
    uint32_t frames_in_use;

    // Staging buffer pool (GPU memory, CPU readable)
    struct StagingBuffer {
        Gnm::Buffer buffer;
        void* cpu_ptr;
        uint32_t size;
        bool in_use;
    }* staging_pool;
    uint32_t staging_pool_size;

    // Copy command buffer (separate from game's)
    Gnm::GfxCmdBuffer* copy_cmd_buffer;
    Gnm::SyncObjectGfx copy_sync;

    // Adapter registry
    const PneTitleAdapter** adapters;
    uint32_t adapter_count;
    uint32_t adapter_capacity;

    // Statistics
    uint64_t total_captures;
    uint64_t failed_captures;
    uint64_t timeout_waits;

    // Synchronization
    SceKernelLwMutex mutex;
    SceKernelSema sema_ready;

    bool initialized;
};

static CaptureContext g_ctx = {};

// ============================================================================
// Helpers
// ============================================================================

static inline uint32_t align_up(uint32_t value, uint32_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

static inline uint32_t format_bytes_per_pixel(PneBufferFormat fmt) {
    switch (fmt) {
        case PNE_FORMAT_R8G8B8A8_UNORM: return 4;
        case PNE_FORMAT_R16G16B16A16_FLOAT: return 8;
        case PNE_FORMAT_R11G11B10_FLOAT: return 4;  // Packed 32-bit
        case PNE_FORMAT_R32_FLOAT: return 4;
        case PNE_FORMAT_R16G16_FLOAT: return 4;
        case PNE_FORMAT_R32G32_FLOAT: return 8;
        case PNE_FORMAT_R10G10B10A2_UNORM: return 4;
        default: return 0;
    }
}

static PneBufferFormat gnm_format_to_pne(Gnm::DataFormat gnm_fmt, Gnm::SurfaceFormat surface_fmt) {
    // Map GNM formats to our internal formats
    // Extended mapping for PS4 Pro games (KNOW_ISSUES.md #7)
    switch (gnm_fmt) {
        case Gnm::kDataFormatR8G8B8A8Unorm:
        case Gnm::kDataFormatR8G8B8A8Srgb:
            return PNE_FORMAT_R8G8B8A8_UNORM;
        case Gnm::kDataFormatR16G16B16A16Float:
            return PNE_FORMAT_R16G16B16A16_FLOAT;
        case Gnm::kDataFormatR11G11B10Float:
            // R11G11B10F - common HDR format on PS4, map to closest
            return PNE_FORMAT_R16G16B16A16_FLOAT;
        case Gnm::kDataFormatR32Float:
            return PNE_FORMAT_R32_FLOAT;
        case Gnm::kDataFormatR16G16Float:
            return PNE_FORMAT_R16G16_FLOAT;
        case Gnm::kDataFormatR10G10B10A2Unorm:
            return PNE_FORMAT_R10G10B10A2_UNORM;
        case Gnm::kDataFormatR32G32Float:
            return PNE_FORMAT_R32G32_FLOAT;
        case Gnm::kDataFormatR16G16Unorm:
        case Gnm::kDataFormatR16G16Snorm:
            return PNE_FORMAT_R16G16_FLOAT;  // Approximate
        case Gnm::kDataFormatR8G8Unorm:
        case Gnm::kDataFormatR8G8Snorm:
            return PNE_FORMAT_R8G8B8A8_UNORM;  // Approximate
        default:
            return PNE_FORMAT_UNKNOWN;
    }
}

static Gnm::DataFormat pne_format_to_gnm(PneBufferFormat fmt) {
    switch (fmt) {
        case PNE_FORMAT_R8G8B8A8_UNORM: return Gnm::kDataFormatR8G8B8A8Unorm;
        case PNE_FORMAT_R16G16B16A16_FLOAT: return Gnm::kDataFormatR16G16B16A16Float;
        case PNE_FORMAT_R32_FLOAT: return Gnm::kDataFormatR32Float;
        case PNE_FORMAT_R16G16_FLOAT: return Gnm::kDataFormatR16G16Float;
        case PNE_FORMAT_R10G10B10A2_UNORM: return Gnm::kDataFormatR10G10B10A2Unorm;
        case PNE_FORMAT_R32G32_FLOAT: return Gnm::kDataFormatR32G32Float;
        default: return Gnm::kDataFormatInvalid;
    }
}

// ============================================================================
// Staging Buffer Pool
// ============================================================================

static bool allocate_staging_buffer(uint32_t width, uint32_t height,
                                     PneBufferFormat fmt,
                                     uint32_t alignment,
                                     StagingBuffer* out) {
    uint32_t bpp = format_bytes_per_pixel(fmt);
    uint32_t pitch = align_up(width * bpp, alignment);
    uint32_t size = align_up(pitch * height, 4096);  // Page align

    Gnm::Buffer buffer;
    Gnm::BufferCreateOptions opts;
    opts.setSize(size);
    opts.setAlignment(alignment);
    opts.setFlags(Gnm::kBufferFlagCpuVisible | Gnm::kBufferFlagGpuVisible);
    opts.setType(Gnm::kBufferTypeStandard);

    Gnm::Result result = buffer.init(&opts);
    if (result != Gnm::kResultOk) {
        return false;
    }

    // Map for CPU access
    void* cpu_ptr = nullptr;
    result = buffer.map(&cpu_ptr, Gnm::kMapFlagRead | Gnm::kMapFlagWrite);
    if (result != Gnm::kResultOk) {
        buffer.release();
        return false;
    }

    out->buffer = buffer;
    out->cpu_ptr = cpu_ptr;
    out->size = size;
    out->in_use = true;
    return true;
}

static void release_staging_buffer(StagingBuffer* buf) {
    if (buf->in_use) {
        buf->buffer.unmap();
        buf->buffer.release();
        buf->in_use = false;
        buf->cpu_ptr = nullptr;
        buf->size = 0;
    }
}

static StagingBuffer* acquire_staging_buffer(uint32_t width, uint32_t height,
                                              PneBufferFormat fmt) {
    for (uint32_t i = 0; i < g_ctx.staging_pool_size; ++i) {
        StagingBuffer* buf = &g_ctx.staging_pool[i];
        if (!buf->in_use) {
            if (allocate_staging_buffer(width, height, fmt, PNE_STAGING_BUFFER_ALIGNMENT, buf)) {
                return buf;
            }
            return nullptr;
        }
    }
    return nullptr;  // Pool exhausted
}

// ============================================================================
// Copy Command Buffer Management
// ============================================================================

static bool init_copy_command_buffer(void) {
    Gnm::GfxCmdBufferCreateOptions opts;
    opts.setType(Gnm::kGfxCmdBufferTypeCompute);  // Use compute queue for copies
    opts.setMaxCommandBufferSize(1024 * 1024);    // 1MB

    Gnm::Result result = g_ctx.copy_cmd_buffer->init(&opts);
    if (result != Gnm::kResultOk) {
        return false;
    }

    result = g_ctx.copy_sync.init();
    return result == Gnm::kResultOk;
}

static void submit_copy_commands(Gnm::GfxCmdBuffer* cb, Gnm::Fence* fence) {
    cb->submit();
    *fence = cb->getFence();
}

// ============================================================================
// Resource Extraction (Generic Fallback)
// ============================================================================

static uint32_t extract_resources_generic(const Gnm::GfxCmdBuffer* cmd_buffer,
                                           PneCapturedResource* resources,
                                           uint32_t max_resources) {
    // This is a PLACEHOLDER - real implementation requires:
    // 1. Parsing the command buffer's render target state
    // 2. Walking the GNM render target bindings
    // 3. Identifying color, depth, and motion vector targets
    //
    // For now, return 0 to indicate "no adapter matched"
    // Concrete adapters (Decima, Unreal, etc.) provide real implementations
    (void)cmd_buffer;
    (void)resources;
    (void)max_resources;
    return 0;
}

// ============================================================================
// Public API Implementation
// ============================================================================

bool pne_capture_init(uint32_t max_frames_in_flight) {
    if (g_ctx.initialized) return true;
    if (max_frames_in_flight < 2 || max_frames_in_flight > PNE_MAX_FRAMES_IN_FLIGHT) {
        max_frames_in_flight = 3;
    }

    // Initialize mutex
    int ret = sceKernelCreateLwMutex(&g_ctx.mutex, "pne_capture_mutex", 0, 0, nullptr);
    if (ret < 0) return false;

    ret = sceKernelCreateSema(&g_ctx.sema_ready, "pne_capture_sema", 0, 0, max_frames_in_flight, nullptr);
    if (ret < 0) {
        sceKernelDeleteLwMutex(&g_ctx.mutex);
        return false;
    }

    // Allocate frame slots
    g_ctx.frames = new (std::nothrow) FrameSlot[max_frames_in_flight];
    if (!g_ctx.frames) goto fail_mutex;
    memset(g_ctx.frames, 0, sizeof(FrameSlot) * max_frames_in_flight);

    // Initialize per-frame fences and copy command buffers
    for (uint32_t i = 0; i < max_frames_in_flight; ++i) {
        g_ctx.frames[i].copy_cmd_buffer = new (std::nothrow) Gnm::GfxCmdBuffer();
        if (!g_ctx.frames[i].copy_cmd_buffer) goto fail_frames;

        Gnm::GfxCmdBufferCreateOptions opts;
        opts.setType(Gnm::kGfxCmdBufferTypeCompute);
        opts.setMaxCommandBufferSize(512 * 1024);
        if (g_ctx.frames[i].copy_cmd_buffer->init(&opts) != Gnm::kResultOk) {
            goto fail_frames;
        }

        if (g_ctx.frames[i].copy_fence.init() != Gnm::kResultOk) {
            goto fail_frames;
        }
    }

    // Staging buffer pool (generous sizing)
    g_ctx.staging_pool_size = max_frames_in_flight * PNE_MAX_RENDER_TARGETS * 2;
    g_ctx.staging_pool = new (std::nothrow) StagingBuffer[g_ctx.staging_pool_size];
    if (!g_ctx.staging_pool) goto fail_frames;
    memset(g_ctx.staging_pool, 0, sizeof(StagingBuffer) * g_ctx.staging_pool_size);

    // Adapter registry
    g_ctx.adapter_capacity = 16;
    g_ctx.adapters = new (std::nothrow) const PneTitleAdapter*[g_ctx.adapter_capacity];
    if (!g_ctx.adapters) goto fail_staging;
    memset(g_ctx.adapters, 0, sizeof(const PneTitleAdapter*) * g_ctx.adapter_capacity);

    g_ctx.max_frames_in_flight = max_frames_in_flight;
    g_ctx.frame_head = 0;
    g_ctx.frame_tail = 0;
    g_ctx.frames_in_use = 0;
    g_ctx.initialized = true;

    // Register built-in adapters
    pne_adapter_register(&pne_adapter_generic);  // Always last (fallback)

    return true;

fail_staging:
    delete[] g_ctx.staging_pool;
    g_ctx.staging_pool = nullptr;
fail_frames:
    for (uint32_t i = 0; i < max_frames_in_flight; ++i) {
        if (g_ctx.frames[i].copy_cmd_buffer) {
            delete g_ctx.frames[i].copy_cmd_buffer;
        }
    }
    delete[] g_ctx.frames;
    g_ctx.frames = nullptr;
fail_mutex:
    sceKernelDeleteSema(&g_ctx.sema_ready);
    sceKernelDeleteLwMutex(&g_ctx.mutex);
    return false;
}

void pne_capture_shutdown(void) {
    if (!g_ctx.initialized) return;

    // Wait for any in-flight frames
    sceKernelWaitLwMutex(&g_ctx.mutex, 1000000);

    // Release all staging buffers
    for (uint32_t i = 0; i < g_ctx.staging_pool_size; ++i) {
        release_staging_buffer(&g_ctx.staging_pool[i]);
    }
    delete[] g_ctx.staging_pool;
    g_ctx.staging_pool = nullptr;

    // Destroy frame slots
    for (uint32_t i = 0; i < g_ctx.max_frames_in_flight; ++i) {
        if (g_ctx.frames[i].copy_cmd_buffer) {
            delete g_ctx.frames[i].copy_cmd_buffer;
        }
    }
    delete[] g_ctx.frames;
    g_ctx.frames = nullptr;

    // Adapter registry
    delete[] g_ctx.adapters;
    g_ctx.adapters = nullptr;

    sceKernelDeleteSema(&g_ctx.sema_ready);
    sceKernelDeleteLwMutex(&g_ctx.mutex);

    memset(&g_ctx, 0, sizeof(g_ctx));
}

bool pne_capture_begin_frame(const Gnm::GfxCmdBuffer* cmd_buffer,
                              uint32_t title_id,
                              PneFrameCapture* out_capture) {
    if (!g_ctx.initialized || !cmd_buffer || !out_capture) return false;

    sceKernelWaitLwMutex(&g_ctx.mutex, 100000);  // 100ms timeout

    // Check if we have a free slot
    if (g_ctx.frames_in_use >= g_ctx.max_frames_in_flight) {
        sceKernelSignalLwMutex(&g_ctx.mutex);
        g_ctx.failed_captures++;
        return false;  // Backpressure - queue full
    }

    // Find matching adapter
    const PneTitleAdapter* adapter = nullptr;
    for (uint32_t i = 0; i < g_ctx.adapter_count; ++i) {
        if (g_ctx.adapters[i]->detect(cmd_buffer, title_id)) {
            adapter = g_ctx.adapters[i];
            break;
        }
    }

    if (!adapter) {
        sceKernelSignalLwMutex(&g_ctx.mutex);
        return false;  // No adapter for this title
    }

    // Acquire frame slot
    FrameSlot* slot = &g_ctx.frames[g_ctx.frame_head];
    g_ctx.frame_head = (g_ctx.frame_head + 1) % g_ctx.max_frames_in_flight;
    g_ctx.frames_in_use++;

    // Initialize capture structure
    PneFrameCapture* capture = &slot->capture;
    memset(capture, 0, sizeof(PneFrameCapture));
    capture->frame_id = g_ctx.total_captures++;
    capture->timestamp_cpu = sceKernelGetProcessTime();
    capture->title_id = title_id;
    strncpy(capture->adapter_name, adapter->name, PNE_MAX_ADAPTER_NAME - 1);
    capture->adapter_version = adapter->version;

    // Extract resources using adapter
    capture->resource_count = adapter->extract_resources(cmd_buffer,
                                                          capture->resources,
                                                          PNE_MAX_RENDER_TARGETS);

    if (capture->resource_count == 0) {
        // No resources found - release slot
        g_ctx.frame_head = (g_ctx.frame_head + g_ctx.max_frames_in_flight - 1) % g_ctx.max_frames_in_flight;
        g_ctx.frames_in_use--;
        sceKernelSignalLwMutex(&g_ctx.mutex);
        g_ctx.failed_captures++;
        return false;
    }

    // Allocate staging buffers for each resource
    for (uint32_t i = 0; i < capture->resource_count; ++i) {
        PneCapturedResource* res = &capture->resources[i];
        StagingBuffer* staging = acquire_staging_buffer(res->width, res->height, res->format);
        if (!staging) {
            // Cleanup already allocated
            for (uint32_t j = 0; j < i; ++j) {
                // Note: In real impl, we'd track which staging buffers belong to this frame
            }
            g_ctx.frame_head = (g_ctx.frame_head + g_ctx.max_frames_in_flight - 1) % g_ctx.max_frames_in_flight;
            g_ctx.frames_in_use--;
            sceKernelSignalLwMutex(&g_ctx.mutex);
            g_ctx.failed_captures++;
            return false;
        }
        capture->staging_ptrs[i] = staging->cpu_ptr;
        capture->staging_sizes[i] = staging->size;
        capture->staging_pitches[i] = align_up(res->width * format_bytes_per_pixel(res->format), PNE_STAGING_BUFFER_ALIGNMENT);
    }

    // Initialize fence
    slot->copy_fence.init();
    capture->fence = slot->copy_fence;
    capture->fence_signaled = false;

    *out_capture = *capture;
    sceKernelSignalLwMutex(&g_ctx.mutex);
    return true;
}

bool pne_capture_end_frame(PneFrameCapture* capture) {
    if (!g_ctx.initialized || !capture) return false;

    // Find the frame slot matching this capture
    sceKernelWaitLwMutex(&g_ctx.mutex, 100000);

    FrameSlot* slot = nullptr;
    for (uint32_t i = 0; i < g_ctx.max_frames_in_flight; ++i) {
        if (&g_ctx.frames[i].capture == capture) {
            slot = &g_ctx.frames[i];
            break;
        }
    }

    if (!slot) {
        sceKernelSignalLwMutex(&g_ctx.mutex);
        return false;
    }

    // Build copy commands
    Gnm::GfxCmdBuffer* cb = slot->copy_cmd_buffer;
    cb->reset();

    // For each resource, issue copy from game texture to staging buffer
    for (uint32_t i = 0; i < capture->resource_count; ++i) {
        PneCapturedResource* res = &capture->resources[i];
        void* staging_ptr = capture->staging_ptrs[i];

        if (!res->texture || !staging_ptr) continue;

        // Transition texture to SHADER_RESOURCE if needed
        Gnm::Barrier barrier;
        barrier.initAsTextureTransition(res->texture,
                                         Gnm::kTextureUsageRenderTarget,
                                         Gnm::kTextureUsageShaderRead);
        cb->barrier(&barrier, 1);

        // Copy texture to linear buffer (staging)
        // Note: Real implementation uses sceGnmCopyImage or blit
        // This is simplified - actual GNM copy requires careful setup
        Gnm::TextureCopyRegion src_region = {};
        src_region.mipLevel = 0;
        src_region.arraySlice = 0;
        src_region.originX = 0;
        src_region.originY = 0;
        src_region.width = res->width;
        src_region.height = res->height;

        // We need a buffer texture view for the staging buffer
        // Simplified: assume linear copy via compute shader in real impl
        // For now, placeholder - real copy happens in adapter-specific code
    }

    // Final barrier to ensure copies complete before fence
    Gnm::Barrier done_barrier;
    done_barrier.initAsCacheFlush(Gnm::kCacheCbDb | Gnm::kCacheShader);
    cb->barrier(&done_barrier, 1);

    // Submit and get fence
    cb->submit();
    capture->fence = cb->getFence();
    capture->fence_signaled = false;
    capture->timestamp_gpu = sceKernelGetProcessTime();  // Approximate

    sceKernelSignalLwMutex(&g_ctx.mutex);
    return true;
}

bool pne_capture_wait_ready(PneFrameCapture* capture, uint32_t timeout_us) {
    if (!capture) return false;

    uint64_t start = sceKernelGetProcessTime();
    uint64_t freq = sceKernelGetProcessTimeCounterFrequency();

    while (!capture->fence_signaled) {
        // Check fence status
        if (capture->fence.checkStatus() == Gnm::kFenceStatusSignaled) {
            capture->fence_signaled = true;
            return true;
        }

        if (timeout_us > 0) {
            uint64_t elapsed = (sceKernelGetProcessTime() - start) * 1000000 / freq;
            if (elapsed >= timeout_us) {
                g_ctx.timeout_waits++;
                return false;
            }
        }

        // Yield to avoid busy-wait
        sceKernelUsleep(100);
    }

    return true;
}

bool pne_capture_get_staging_data(const PneFrameCapture* capture,
                                   PneAttachmentPoint attachment,
                                   void** out_ptr,
                                   uint32_t* out_pitch,
                                   uint32_t* out_size) {
    if (!capture || !out_ptr || !out_pitch || !out_size) return false;

    // Find resource by attachment point
    for (uint32_t i = 0; i < capture->resource_count; ++i) {
        if (capture->resources[i].attachment == attachment) {
            *out_ptr = capture->staging_ptrs[i];
            *out_pitch = capture->staging_pitches[i];
            *out_size = capture->staging_sizes[i];
            return true;
        }
    }
    return false;
}

void pne_capture_release(PneFrameCapture* capture) {
    if (!g_ctx.initialized || !capture) return;

    sceKernelWaitLwMutex(&g_ctx.mutex, 100000);

    // Find and release frame slot
    for (uint32_t i = 0; i < g_ctx.max_frames_in_flight; ++i) {
        if (&g_ctx.frames[i].capture == capture) {
            // Release staging buffers (in real impl, track per-frame staging)
            // For now, just mark frame as free
            memset(capture, 0, sizeof(PneFrameCapture));
            if (g_ctx.frames_in_use > 0) g_ctx.frames_in_use--;
            break;
        }
    }

    sceKernelSignalLwMutex(&g_ctx.mutex);
}

// ============================================================================
// Adapter Registry
// ============================================================================

bool pne_adapter_register(const PneTitleAdapter* adapter) {
    if (!g_ctx.initialized || !adapter) return false;

    sceKernelWaitLwMutex(&g_ctx.mutex, 100000);

    if (g_ctx.adapter_count >= g_ctx.adapter_capacity) {
        // Expand
        uint32_t new_cap = g_ctx.adapter_capacity * 2;
        const PneTitleAdapter** new_arr = new (std::nothrow) const PneTitleAdapter*[new_cap];
        if (!new_arr) {
            sceKernelSignalLwMutex(&g_ctx.mutex);
            return false;
        }
        memcpy(new_arr, g_ctx.adapters, sizeof(const PneTitleAdapter*) * g_ctx.adapter_count);
        delete[] g_ctx.adapters;
        g_ctx.adapters = new_arr;
        g_ctx.adapter_capacity = new_cap;
    }

    // Insert at beginning (higher priority than generic)
    for (uint32_t i = g_ctx.adapter_count; i > 0; --i) {
        g_ctx.adapters[i] = g_ctx.adapters[i - 1];
    }
    g_ctx.adapters[0] = adapter;
    g_ctx.adapter_count++;

    sceKernelSignalLwMutex(&g_ctx.mutex);
    return true;
}

void pne_adapter_unregister_all(void) {
    if (!g_ctx.initialized) return;
    sceKernelWaitLwMutex(&g_ctx.mutex, 100000);
    g_ctx.adapter_count = 0;
    sceKernelSignalLwMutex(&g_ctx.mutex);
}

const PneTitleAdapter* pne_adapter_get_match(uint32_t title_id) {
    if (!g_ctx.initialized) return nullptr;

    sceKernelWaitLwMutex(&g_ctx.mutex, 100000);

    // In real impl, would need cmd_buffer to call detect()
    // For now, return first adapter matching title_id pattern
    for (uint32_t i = 0; i < g_ctx.adapter_count; ++i) {
        if (g_ctx.adapters[i]->title_id_pattern == 0 ||
            g_ctx.adapters[i]->title_id_pattern == title_id) {
            const PneTitleAdapter* adapter = g_ctx.adapters[i];
            sceKernelSignalLwMutex(&g_ctx.mutex);
            return adapter;
        }
    }

    sceKernelSignalLwMutex(&g_ctx.mutex);
    return nullptr;
}

}  // namespace capture
}  // namespace pne