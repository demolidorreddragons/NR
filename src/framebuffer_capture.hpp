#pragma once

/**
 * @file framebuffer_capture.hpp
 * @brief GNM Framebuffer Capture for PS4 Neural Engine
 *
 * Safe GPU readback pipeline for color, depth, and motion vector buffers.
 * Designed for PS4 Pro (GCN 4.0) with GoldHEN PRX constraints.
 */

#include <gnm.h>
#include <gnmx.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Configuration Constants
// ============================================================================

#define PNE_MAX_RENDER_TARGETS 8
#define PNE_MAX_FRAMES_IN_FLIGHT 3
#define PNE_MAX_ADAPTER_NAME 64
#define PNE_STAGING_BUFFER_ALIGNMENT 256

// ============================================================================
// Types
// ============================================================================

/** Supported buffer formats for capture */
typedef enum PneBufferFormat {
    PNE_FORMAT_UNKNOWN = 0,
    PNE_FORMAT_R8G8B8A8_UNORM,      // Standard color
    PNE_FORMAT_R16G16B16A16_FLOAT,  // HDR color (RGBA16F)
    PNE_FORMAT_R11G11B10_FLOAT,     // HDR color (R11G11B10F - common on PS4)
    PNE_FORMAT_R32_FLOAT,           // Depth (single component)
    PNE_FORMAT_R16G16_FLOAT,        // Motion vectors (RG16F)
    PNE_FORMAT_R32G32_FLOAT,        // Motion vectors (RG32F)
    PNE_FORMAT_R10G10B10A2_UNORM,   // Packed color
} PneBufferFormat;

/** Render target attachment point */
typedef enum PneAttachmentPoint {
    PNE_ATTACHMENT_COLOR_0 = 0,
    PNE_ATTACHMENT_COLOR_1 = 1,
    PNE_ATTACHMENT_COLOR_2 = 2,
    PNE_ATTACHMENT_COLOR_3 = 3,
    PNE_ATTACHMENT_DEPTH_STENCIL = 4,
    PNE_ATTACHMENT_MOTION_VECTORS = 5,  // Typically COLOR_1 or COLOR_2
} PneAttachmentPoint;

/** Captured resource description */
typedef struct PneCapturedResource {
    Gnm::Texture* texture;           // Source texture (game-owned)
    PneBufferFormat format;          // Interpreted format
    PneAttachmentPoint attachment;   // Which attachment point
    uint32_t width;                  // Texture width
    uint32_t height;                 // Texture height
    uint32_t mip_levels;             // Mip count
    uint32_t array_size;             // Array layers (for cubemaps, etc.)
    bool is_valid;                   // Successfully captured
} PneCapturedResource;

/** Complete frame capture data */
typedef struct PneFrameCapture {
    uint64_t frame_id;                    // Monotonic frame counter
    uint64_t timestamp_gpu;               // GPU timestamp at capture
    uint64_t timestamp_cpu;               // CPU timestamp at capture
    uint32_t title_id;                    // Game title ID

    // Captured resources (max 8)
    uint32_t resource_count;
    PneCapturedResource resources[PNE_MAX_RENDER_TARGETS];

    // Staging buffers (CPU-readable copies)
    void* staging_ptrs[PNE_MAX_RENDER_TARGETS];
    uint32_t staging_sizes[PNE_MAX_RENDER_TARGETS];
    uint32_t staging_pitches[PNE_MAX_RENDER_TARGETS];

    // Synchronization
    Gnm::Fence fence;                     // GPU completion fence
    bool fence_signaled;                  // Fence status

    // Adapter metadata
    char adapter_name[PNE_MAX_ADAPTER_NAME];
    uint32_t adapter_version;
} PneFrameCapture;

/** Title-specific adapter interface */
typedef struct PneTitleAdapter {
    const char* name;                     // Adapter identifier
    uint32_t version;                     // Adapter version
    uint32_t title_id_pattern;            // Title ID match (0 = wildcard)

    // Detection: called per-frame to identify if this adapter applies
    // Returns true if adapter matches current frame
    bool (*detect)(const Gnm::GfxCmdBuffer* cmd_buffer, uint32_t title_id);

    // Extraction: locate and describe render targets for capture
    // Fills out 'resources' array, returns count
    uint32_t (*extract_resources)(const Gnm::GfxCmdBuffer* cmd_buffer,
                                   PneCapturedResource* resources,
                                   uint32_t max_resources);

    // Optional: Custom motion vector scale factor
    float mv_scale_factor;

    // Optional: Custom depth decode parameters
    struct {
        float near_plane;
        float far_plane;
        bool is_reversed_z;
    } depth_params;

    // Optional: Jitter pattern for temporal (future use)
    const float* jitter_pattern;
    uint32_t jitter_pattern_size;
} PneTitleAdapter;

// ============================================================================
// Core Capture API
// ============================================================================

/**
 * Initialize the capture system.
 * Must be called once at PRX load.
 * @param max_frames_in_flight Number of frames to buffer (2-3 recommended)
 * @return true on success
 */
bool pne_capture_init(uint32_t max_frames_in_flight);

/**
 * Shutdown the capture system.
 * Releases all GPU resources, staging buffers, fences.
 */
void pne_capture_shutdown(void);

/**
 * Begin frame capture.
 * Called from GNM hook BEFORE game's submit.
 * @param cmd_buffer Game's graphics command buffer
 * @param title_id Current game title ID
 * @param out_capture Output capture structure (filled on success)
 * @return true if capture initiated, false if skipped (no adapter, queue full)
 */
bool pne_capture_begin_frame(const Gnm::GfxCmdBuffer* cmd_buffer,
                              uint32_t title_id,
                              PneFrameCapture* out_capture);

/**
 * End frame capture.
 * Called from GNM hook AFTER game's submit/flip.
 * Submits copy commands to staging buffers, inserts fence.
 * @param capture Capture returned by pne_capture_begin_frame
 * @return true on success
 */
bool pne_capture_end_frame(PneFrameCapture* capture);

/**
 * Wait for capture to complete (CPU readable).
 * Blocks until GPU fence signals.
 * @param capture Capture to wait for
 * @param timeout_us Timeout in microseconds (0 = infinite)
 * @return true if data ready, false on timeout
 */
bool pne_capture_wait_ready(PneFrameCapture* capture, uint32_t timeout_us);

/**
 * Get staging buffer pointer for a captured resource.
 * Only valid after pne_capture_wait_ready returns true.
 * @param capture Completed capture
 * @param attachment Which attachment to retrieve
 * @param out_ptr Output pointer to CPU-readable data
 * @param out_pitch Output row pitch in bytes
 * @param out_size Output total size in bytes
 * @return true on success
 */
bool pne_capture_get_staging_data(const PneFrameCapture* capture,
                                   PneAttachmentPoint attachment,
                                   void** out_ptr,
                                   uint32_t* out_pitch,
                                   uint32_t* out_size);

/**
 * Release frame capture resources.
 * Returns staging buffers to pool, destroys fence.
 * @param capture Capture to release
 */
void pne_capture_release(PneFrameCapture* capture);

// ============================================================================
// Adapter Registry
// ============================================================================

/**
 * Register a title-specific adapter.
 * Adapters are tried in registration order (first match wins).
 * @param adapter Adapter to register (must be static lifetime)
 * @return true on success
 */
bool pne_adapter_register(const PneTitleAdapter* adapter);

/**
 * Unregister all adapters.
 */
void pne_adapter_unregister_all(void);

/**
 * Get currently matched adapter for a frame.
 * @param title_id Title ID to match
 * @return Matched adapter or NULL
 */
const PneTitleAdapter* pne_adapter_get_match(uint32_t title_id);

// ============================================================================
// Built-in Adapters (declare here, define in framebuffer_adapters.cpp)
// ============================================================================

// Decima Engine (God of War, Ghost of Tsushima, Horizon, etc.)
extern const PneTitleAdapter pne_adapter_decima;

// Unreal Engine 4/5
extern const PneTitleAdapter pne_adapter_unreal;

// Unity Engine
extern const PneTitleAdapter pne_adapter_unity;

// Generic fallback (captures first color + depth)
extern const PneTitleAdapter pne_adapter_generic;

#ifdef __cplusplus
}
#endif