/**
 * @file main_integrated.c
 * @brief PS4 Neural Engine - Integrated PRX Entry Point
 *
 * Full pipeline: GNM Hook → Framebuffer Capture → Compute Backend → Neural Inference
 * Target: PS4 Pro 14.02 + GoldHEN 2.4b18.14
 */

#include "plugin_common.h"
#include "telemetry_bridge.h"
#include "framebuffer_capture.hpp"
#include "compute_backend.hpp"
#include "neural_inference.hpp"
#include <gnm.h>
#include <gnmx.h>
#include <kernel.h>
#include <stdatomic.h>
#include <pthread.h>
#include <string.h>
#include <stdio.h>

// ============================================================================
// Configuration
// ============================================================================

#define PNE_MAX_FRAMES_IN_FLIGHT 3
#define PNE_MODEL_PATH "/data/PS4NeuralEngine/model/manifest.json"
#define PNE_WEIGHTS_PATH "/data/PS4NeuralEngine/model/weights.bin"
#define PNE_SHADER_PATH "/data/PS4NeuralEngine/shaders/"

// ============================================================================
// Global State
// ============================================================================

static atomic_bool g_running = ATOMIC_VAR_INIT(false);
static atomic_bool g_recording = ATOMIC_VAR_INIT(false);
static atomic_bool g_neural_enabled = ATOMIC_VAR_INIT(false);
static atomic_bool g_initialized = ATOMIC_VAR_INIT(false);

static pthread_t g_input_thread;
static pthread_t g_neural_thread;
static atomic_bool g_input_thread_running = ATOMIC_VAR_INIT(false);
static atomic_bool g_neural_thread_running = ATOMIC_VAR_INIT(false);

// GNM Hook
static int g_gnm_hook_id = -1;
static Gnm::Device* g_gnm_device = nullptr;

// Capture
static pne::capture::PneFrameCapture g_current_capture = {};

// Compute
static pne::compute::PneComputeContext* g_compute_ctx = nullptr;

// Neural
static pne::neural::PneNeuralContext* g_neural_ctx = nullptr;
static pne::neural::PneModelManifest* g_manifest = nullptr;
static void* g_weights_ptr = nullptr;
static uint64_t g_weights_size = 0;

// Frame timing
static uint64_t g_frame_counter = 0;
static uint64_t g_last_frame_time = 0;
static uint64_t g_neural_total_cycles = 0;
static uint64_t g_neural_frame_count = 0;

// ============================================================================
// Forward Declarations
// ============================================================================

static void* input_thread_func(void* arg);
static void* neural_thread_func(void* arg);
static int gnm_hook_callback(Gnm::GfxCmdBuffer* cmd_buffer, void* user_data);
static bool initialize_neural_engine(void);
static void shutdown_neural_engine(void);
static void process_frame_neural(pne::capture::PneFrameCapture* capture);
static void notify_status(const char* fmt, ...);

// Hook context (allocated once, passed to GoldHEN)
static PneGnmHookContext g_hook_context = {0};

// ============================================================================
// GNM Hook Implementation
// ============================================================================

// GoldHEN 2.4b18.14 hook context (passed via user_data in sceGnmHookPresent)
typedef struct PneGnmHookContext {
    Gnm::Device* device;
    uint32_t title_id;
    uint64_t frame_id;
} PneGnmHookContext;

static int gnm_hook_callback(Gnm::GfxCmdBuffer* cmd_buffer, void* user_data) {
    if (!atomic_load(&g_running) || !atomic_load(&g_neural_enabled)) {
        return 0;  // Continue normal execution
    }

    // Get title ID and device from GoldHEN hook context (passed as user_data)
    PneGnmHookContext* hook_ctx = (PneGnmHookContext*)user_data;
    uint32_t title_id = 0;
    Gnm::Device* device = nullptr;

    if (hook_ctx) {
        title_id = hook_ctx->title_id;
        device = hook_ctx->device;
        // Cache device if not already set
        if (!g_gnm_device && device) {
            g_gnm_device = device;
        }
    } else {
        // Fallback: get title ID from current process
        SceKernelProcessInfo proc_info = {0};
        proc_info.size = sizeof(proc_info);
        if (sceKernelGetProcessInfo(0, &proc_info) == 0) {
            title_id = proc_info.titleId;
        }
        // Device must be obtained during init, not in hook
    }

    // Use cached device if hook didn't provide one
    if (!device) {
        device = g_gnm_device;
    }

    // Begin frame capture
    pne::capture::PneFrameCapture capture = {};
    if (pne_capture_begin_frame(cmd_buffer, title_id, &capture)) {
        g_current_capture = capture;

        // End frame capture (submits copy commands)
        pne_capture_end_frame(&g_current_capture);

        // Signal neural thread
        // TODO: Use semaphore/condition variable
    }

    return 0;
}

// ============================================================================
// Neural Processing Thread
// ============================================================================

static void* neural_thread_func(void* arg) {
    (void)arg;
    atomic_store(&g_neural_thread_running, true);

    NotifyStatic(TEX_ICON_SYSTEM, "[PNE] Neural thread started");

    while (atomic_load(&g_running)) {
        if (!atomic_load(&g_neural_enabled)) {
            sceKernelUsleep(16666);  // ~60fps sleep
            continue;
        }

        // Wait for capture to be ready
        if (g_current_capture.frame_id > 0 && !g_current_capture.fence_signaled) {
            if (pne_capture_wait_ready(&g_current_capture, 16666)) {  // 1 frame timeout
                // Process frame through neural engine
                process_frame_neural(&g_current_capture);

                // Release capture
                pne_capture_release(&g_current_capture);
                memset(&g_current_capture, 0, sizeof(g_current_capture));
            }
        } else {
            sceKernelUsleep(1000);  // 1ms
        }
    }

    atomic_store(&g_neural_thread_running, false);
    NotifyStatic(TEX_ICON_SYSTEM, "[PNE] Neural thread stopped");
    return nullptr;
}

static void process_frame_neural(pne::capture::PneFrameCapture* capture) {
    if (!g_neural_ctx || !g_compute_ctx) return;

    // Begin compute frame
    pne::compute::PneCommandContext* cmd_ctx = pne_compute_begin_frame(g_compute_ctx);
    if (!cmd_ctx) return;

    // Get input tensors from capture
    void* color_ptr = nullptr;
    uint32_t color_pitch = 0, color_size = 0;
    pne_capture_get_staging_data(capture, PNE_ATTACHMENT_COLOR_0, &color_ptr, &color_pitch, &color_size);

    void* mv_ptr = nullptr;
    uint32_t mv_pitch = 0, mv_size = 0;
    pne_capture_get_staging_data(capture, PNE_ATTACHMENT_MOTION_VECTORS, &mv_ptr, &mv_pitch, &mv_size);

    void* depth_ptr = nullptr;
    uint32_t depth_pitch = 0, depth_size = 0;
    pne_capture_get_staging_data(capture, PNE_ATTACHMENT_DEPTH_STENCIL, &depth_ptr, &depth_pitch, &depth_size);

    if (!color_ptr) return;  // No color = can't process

    // Create/bind input tensors (simplified - real impl uses persistent textures)
    // For now, upload staging data to GPU textures each frame
    // TODO: Optimize with persistent VRAM resources

    // Prepare inference input
    pne::neural::PneInferenceInput input = {};
    input.frame_index = (uint32_t)g_frame_counter;
    input.jitter_x = 0.0f;  // TODO: Get from game
    input.jitter_y = 0.0f;
    input.exposure_scale = 1.0f;
    input.mv_scale = 1.0f;

    // Bind low-res color (assuming capture is already low-res or we downsample)
    // For MVP: assume capture is the low-res input
    input.inputs[0] = {
        "input_color",
        color_ptr,
        0,  // GPU VA - need to map
        capture->resources[0].width,
        capture->resources[0].height,
        PNE_DTYPE_FLOAT16
    };
    input.input_count = 1;

    if (mv_ptr) {
        input.inputs[input.input_count++] = {
            "input_mv",
            mv_ptr,
            0,
            capture->resources[1].width,
            capture->resources[1].height,
            PNE_DTYPE_FLOAT16
        };
    }

    if (depth_ptr) {
        input.inputs[input.input_count++] = {
            "input_depth",
            depth_ptr,
            0,
            capture->resources[2].width,
            capture->resources[2].height,
            PNE_DTYPE_FLOAT32
        };
    }

    // Prepare output (high-res)
    // For MVP: output to a new texture
    pne::neural::PneInferenceOutput output = {};
    // TODO: Bind output texture

    // Run inference
    uint64_t start = sceKernelGetProcessTime();
    bool success = pne_neural_infer(g_neural_ctx, cmd_ctx, &input, &output);
    uint64_t end = sceKernelGetProcessTime();

    if (success) {
        g_neural_total_cycles += (end - start);
        g_neural_frame_count++;

        // Submit compute commands
        pne_compute_end_frame(cmd_ctx, nullptr, 0, nullptr, 0);

        // Log telemetry
        if (atomic_load(&g_recording)) {
            pne_telemetry_on_present(
                capture->timestamp_gpu,
                sceKernelGetProcessTimeCounterFrequency(),
                capture->title_id,
                0  // display_buffer
            );
        }
    }

    g_frame_counter++;
}

// ============================================================================
// Initialization
// ============================================================================

// GoldHEN GNM hook API (from GoldHEN_Hook library - 2.4b18.14)
// Note: sceGnmHookGetDevice and sceGnmHookGetTitleId may not exist in all versions.
// Device and title_id are passed via hook context (user_data) in sceGnmHookPresent.
extern "C" {
    int sceGnmHookSubmitAndFlip(int (*callback)(Gnm::GfxCmdBuffer*, void*), void* user_data);
    int sceGnmHookPresent(int (*callback)(Gnm::GfxCmdBuffer*, void*), void* user_data);
    void sceGnmUnhookSubmitAndFlip(int hook_id);
    void sceGnmUnhookPresent(int hook_id);
    // Gnm::Device* sceGnmHookGetDevice(void);  // May not exist - use hook context
    // int sceGnmHookGetTitleId(void);          // May not exist - use hook context
}

// Get GNM device from game process via GoldHEN process API
// Returns the GNM device used by the game (first GPU device)
static Gnm::Device* get_gnm_device_from_game(void) {
    // GoldHEN 2.4b18.14 provides sceGnmGetDevice() to get the game's GNM device
    // This is the documented way to access the game's device from a PRX
    extern Gnm::Device* sceGnmGetDevice(void);
    return sceGnmGetDevice();
}

static bool initialize_neural_engine(void) {
    NotifyStatic(TEX_ICON_SYSTEM, "[PNE] Initializing neural engine...");

    // 1. Get GNM device from game process (not from hook - hook context is set later)
    g_gnm_device = get_gnm_device_from_game();
    if (!g_gnm_device) {
        Notify(TEX_ICON_SYSTEM, "[PNE] ERROR: Failed to get GNM device from game process (sceGnmGetDevice returned NULL)");
        return false;
    }
    Notify(TEX_ICON_SYSTEM, "[PNE] GNM device acquired: %p", g_gnm_device);

    // 2. Initialize framebuffer capture
    if (!pne_capture_init(PNE_MAX_FRAMES_IN_FLIGHT)) {
        Notify(TEX_ICON_SYSTEM, "[PNE] ERROR: Capture init failed");
        return false;
    }

    // Register built-in adapters
    pne::capture::register_builtin_adapters();

    // 3. Initialize compute backend
    g_compute_ctx = pne_compute_create(g_gnm_device, PNE_MAX_FRAMES_IN_FLIGHT);
    if (!g_compute_ctx) {
        Notify(TEX_ICON_SYSTEM, "[PNE] ERROR: Compute backend init failed");
        return false;
    }

    // 4. Load model
    g_manifest = nullptr;
    if (!pne::neural::pne_manifest_load_json(PNE_MODEL_PATH, &g_manifest)) {
        Notify(TEX_ICON_SYSTEM, "[PNE] ERROR: Failed to load manifest");
        return false;
    }

    if (!pne::neural::pne_weights_load_bin(PNE_WEIGHTS_PATH, g_manifest, &g_weights_ptr, &g_weights_size)) {
        Notify(TEX_ICON_SYSTEM, "[PNE] ERROR: Failed to load weights");
        return false;
    }

    if (!pne::neural::pne_weights_validate(g_weights_ptr, g_weights_size, g_manifest)) {
        Notify(TEX_ICON_SYSTEM, "[PNE] ERROR: Weights validation failed");
        return false;
    }

    // 5. Create neural context
    g_neural_ctx = pne::neural::pne_neural_create(g_compute_ctx, g_manifest, g_weights_ptr, g_weights_size);
    if (!g_neural_ctx) {
        Notify(TEX_ICON_SYSTEM, "[PNE] ERROR: Neural context creation failed");
        return false;
    }

    // 6. Build execution plan
    if (!pne::neural::pne_neural_build_plan(g_neural_ctx)) {
        Notify(TEX_ICON_SYSTEM, "[PNE] ERROR: Plan build failed");
        return false;
    }

    // 7. Load shaders (.sb files) - done via CMake install
    // Shaders are copied to /data/PS4NeuralEngine/shaders/ by PKG installer

    // 8. Prepare hook context (passed to GoldHEN as user_data)
    // Get current process title ID
    SceKernelProcessInfo proc_info = {0};
    proc_info.size = sizeof(proc_info);
    if (sceKernelGetProcessInfo(0, &proc_info) == 0) {
        g_hook_context.title_id = proc_info.titleId;
    } else {
        g_hook_context.title_id = 0;
    }
    g_hook_context.device = g_gnm_device;
    g_hook_context.frame_id = 0;

    // 9. Install GNM hook (GoldHEN 2.4b18.14 uses sceGnmHookPresent for present hook)
    // Pass hook context as user_data so callback gets device and title_id
    g_gnm_hook_id = sceGnmHookPresent(gnm_hook_callback, &g_hook_context);
    if (g_gnm_hook_id < 0) {
        // Fallback to SubmitAndFlip (older GoldHEN versions)
        Notify(TEX_ICON_SYSTEM, "[PNE] WARNING: sceGnmHookPresent failed, trying sceGnmHookSubmitAndFlip");
        g_gnm_hook_id = sceGnmHookSubmitAndFlip(gnm_hook_callback, &g_hook_context);
        if (g_gnm_hook_id < 0) {
            Notify(TEX_ICON_SYSTEM, "[PNE] ERROR: GNM hook install failed (tried Present and SubmitAndFlip)");
            return false;
        }
    }
    Notify(TEX_ICON_SYSTEM, "[PNE] GNM hook installed (id=%d, title_id=0x%08X)", g_gnm_hook_id, g_hook_context.title_id);

    NotifyStatic(TEX_ICON_SYSTEM, "[PNE] Neural engine initialized successfully");
    atomic_store(&g_initialized, true);
    return true;
}

static void shutdown_neural_engine(void) {
    NotifyStatic(TEX_ICON_SYSTEM, "[PNE] Shutting down neural engine...");

    atomic_store(&g_neural_enabled, false);

    // Wait for neural thread
    if (atomic_load(&g_neural_thread_running)) {
        pthread_join(g_neural_thread, nullptr);
    }

    // Remove GNM hook (try both APIs)
    if (g_gnm_hook_id >= 0) {
        sceGnmUnhookPresent(g_gnm_hook_id);
        sceGnmUnhookSubmitAndFlip(g_gnm_hook_id);
        g_gnm_hook_id = -1;
    }

    // Destroy neural context
    if (g_neural_ctx) {
        pne::neural::pne_neural_destroy(g_neural_ctx);
        g_neural_ctx = nullptr;
    }

    // Free weights
    if (g_weights_ptr) {
        pne::neural::pne_weights_unmap(g_weights_ptr, g_weights_size);
        g_weights_ptr = nullptr;
    }

    // Free manifest
    if (g_manifest) {
        pne::neural::pne_manifest_free(g_manifest);
        g_manifest = nullptr;
    }

    // Destroy compute backend
    if (g_compute_ctx) {
        pne_compute_destroy(g_compute_ctx);
        g_compute_ctx = nullptr;
    }

    // Shutdown capture
    pne_capture_shutdown();

    atomic_store(&g_initialized, false);
    NotifyStatic(TEX_ICON_SYSTEM, "[PNE] Neural engine shutdown complete");
}

// ============================================================================
// Input Thread (Controller Chords)
// ============================================================================

static void* input_thread_func(void* arg) {
    (void)arg;
    atomic_store(&g_input_thread_running, true);

    // Button state tracking
    uint32_t prev_buttons = 0;

    while (atomic_load(&g_running)) {
        // Read controller state
        ScePadData pad_data;
        int ret = scePadReadState(0, &pad_data);
        if (ret < 0) {
            sceKernelUsleep(5000);
            continue;
        }

        uint32_t buttons = pad_data.buttons;
        uint32_t pressed = buttons & ~prev_buttons;
        prev_buttons = buttons;

        // L3 + L1 + Triangle: Toggle neural engine
        if ((pressed & (SCE_PAD_L3 | SCE_PAD_L1 | SCE_PAD_TRIANGLE)) ==
            (SCE_PAD_L3 | SCE_PAD_L1 | SCE_PAD_TRIANGLE)) {
            bool enabled = !atomic_load(&g_neural_enabled);
            atomic_store(&g_neural_enabled, enabled);
            Notify(TEX_ICON_SYSTEM, "[PNE] Neural engine %s", enabled ? "ENABLED" : "DISABLED");
        }

        // L3 + L1 + Circle: Toggle capture/recording
        if ((pressed & (SCE_PAD_L3 | SCE_PAD_L1 | SCE_PAD_CIRCLE)) ==
            (SCE_PAD_L3 | SCE_PAD_L1 | SCE_PAD_CIRCLE)) {
            bool rec = !atomic_load(&g_recording);
            atomic_store(&g_recording, rec);
            if (rec) pne_telemetry_start("/data/PS4NeuralEngine/captures");
            else pne_telemetry_stop();
            Notify(TEX_ICON_SYSTEM, "[PNE] Telemetry %s", rec ? "STARTED" : "STOPPED");
        }

        // L3 + L1 + Cross: Show stats
        if ((pressed & (SCE_PAD_L3 | SCE_PAD_L1 | SCE_PAD_CROSS)) ==
            (SCE_PAD_L3 | SCE_PAD_L1 | SCE_PAD_CROSS)) {
            if (g_neural_ctx) {
                pne::neural::PneNeuralStats stats;
                pne::neural::pne_neural_get_stats(g_neural_ctx, &stats);
                float avg_ms = stats.total_inferences > 0
                    ? (float)stats.total_gpu_ms / stats.total_inferences : 0;
                Notify(TEX_ICON_SYSTEM, "[PNE] Frames: %llu, Avg: %.2fms, VRAM: %lluMB",
                       stats.total_inferences, avg_ms, stats.current_vram_used / (1024*1024));
            }
        }

        // L3 + R3 + L1 + R1 + Square: Stop plugin
        if ((pressed & (SCE_PAD_L3 | SCE_PAD_R3 | SCE_PAD_L1 | SCE_PAD_R1 | SCE_PAD_SQUARE)) ==
            (SCE_PAD_L3 | SCE_PAD_R3 | SCE_PAD_L1 | SCE_PAD_R1 | SCE_PAD_SQUARE)) {
            atomic_store(&g_running, false);
            NotifyStatic(TEX_ICON_SYSTEM, "[PNE] Stop requested");
            break;
        }

        sceKernelUsleep(5000);  // 5ms poll
    }

    atomic_store(&g_input_thread_running, false);
    return nullptr;
}

// ============================================================================
// Plugin Entry Points
// ============================================================================

extern "C" int plugin_load(void) {
    klog("[PNE] plugin_load\n");

    atomic_store(&g_running, true);

    // Initialize neural engine
    if (!initialize_neural_engine()) {
        shutdown_neural_engine();
        return -1;
    }

    // Start input thread
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 64 * 1024);
    pthread_create(&g_input_thread, &attr, input_thread_func, nullptr);
    pthread_attr_destroy(&attr);

    // Start neural thread
    pthread_create(&g_neural_thread, &attr, neural_thread_func, nullptr);

    NotifyStatic(TEX_ICON_SYSTEM, "[PNE] Plugin loaded - L3+L1+Triangle to enable neural");
    return 0;
}

extern "C" int plugin_unload(void) {
    klog("[PNE] plugin_unload\n");

    atomic_store(&g_running, false);

    // Wait for threads
    if (atomic_load(&g_input_thread_running)) {
        pthread_join(g_input_thread, nullptr);
    }
    if (atomic_load(&g_neural_thread_running)) {
        pthread_join(g_neural_thread, nullptr);
    }

    shutdown_neural_engine();

    NotifyStatic(TEX_ICON_SYSTEM, "[PNE] Plugin unloaded");
    return 0;
}

extern "C" int module_start(SceSize argc, const void* args) {
    klog("[PNE] module_start\n");
    return plugin_load();
}

extern "C" int module_stop(SceSize argc, const void* args) {
    klog("[PNE] module_stop\n");
    return plugin_unload();
}

// ============================================================================
// Telemetry Bridge Exports (for compatibility)
// ============================================================================

extern "C" int pne_telemetry_start(const char* root) {
    return ::pne_telemetry_start(root);
}

extern "C" void pne_telemetry_stop(void) {
    ::pne_telemetry_stop();
}

extern "C" int pne_telemetry_on_present(uint64_t ticks, uint64_t freq, uint32_t title_id, uint32_t display_buffer) {
    return ::pne_telemetry_on_present(ticks, freq, title_id, display_buffer);
}

extern "C" int pne_adapter_submit_readback(const void* rgba, uint32_t w, uint32_t h, uint32_t pitch, uint32_t frame) {
    return ::pne_adapter_submit_readback(rgba, w, h, pitch, frame);
}