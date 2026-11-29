/**
 * @file telemetry.hpp
 * @brief Telemetry System for PS4 Neural Engine
 *
 * Captures frame timing, GPU/CPU metrics, and model outputs.
 * Designed for offline analysis and real-time monitoring.
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Configuration
// ============================================================================

#define PNE_TELEMETRY_MAX_FRAMES 10000
#define PNE_TELEMETRY_MAX_EVENTS 1024
#define PNE_TELEMETRY_BUFFER_SIZE (64 * 1024 * 1024)  // 64MB ring buffer

// ============================================================================
// Types
// ============================================================================

typedef enum PneTelemetryEventType {
    PNE_TELEMETRY_EVENT_FRAME_START = 0,
    PNE_TELEMETRY_EVENT_FRAME_END = 1,
    PNE_TELEMETRY_EVENT_CAPTURE_START = 2,
    PNE_TELEMETRY_EVENT_CAPTURE_END = 3,
    PNE_TELEMETRY_EVENT_NEURAL_START = 4,
    PNE_TELEMETRY_EVENT_NEURAL_END = 5,
    PNE_TELEMETRY_EVENT_DISPATCH = 6,
    PNE_TELEMETRY_EVENT_BARRIER = 7,
    PNE_TELEMETRY_EVENT_ERROR = 8,
} PneTelemetryEventType;

typedef struct PneTelemetryEvent {
    uint64_t timestamp_cpu;
    uint64_t timestamp_gpu;
    PneTelemetryEventType type;
    uint32_t frame_id;
    uint32_t title_id;
    uint32_t data[8];  // Generic payload
} PneTelemetryEvent;

typedef struct PneTelemetryFrame {
    uint64_t frame_id;
    uint64_t timestamp_cpu_start;
    uint64_t timestamp_cpu_end;
    uint64_t timestamp_gpu_start;
    uint64_t timestamp_gpu_end;
    uint32_t title_id;
    uint32_t display_buffer;
    float frame_ms;
    float gpu_ms;
    float neural_ms;
    uint32_t num_dispatches;
    uint64_t vram_used;
} PneTelemetryFrame;

// ============================================================================
// API
// ============================================================================

/**
 * Initialize telemetry system.
 * @param output_root Root directory for output files
 * @return true on success
 */
bool pne_telemetry_init(const char* output_root);

/**
 * Shutdown telemetry system.
 */
void pne_telemetry_shutdown(void);

/**
 * Start recording to disk.
 * @param root Directory for capture files
 * @return true on success
 */
bool pne_telemetry_start(const char* root);

/**
 * Stop recording.
 */
void pne_telemetry_stop(void);

/**
 * Record frame present event.
 * @param ticks GPU timestamp
 * @param freq Timestamp frequency
 * @param title_id Game title ID
 * @param display_buffer Display buffer index
 * @return true on success
 */
bool pne_telemetry_on_present(uint64_t ticks, uint64_t freq, uint32_t title_id, uint32_t display_buffer);

/**
 * Record generic event.
 * @param type Event type
 * @param frame_id Current frame
 * @param data Payload data
 * @return true on success
 */
bool pne_telemetry_record_event(PneTelemetryEventType type, uint32_t frame_id, const uint32_t* data);

/**
 * Record frame metrics.
 * @param frame Frame data
 * @return true on success
 */
bool pne_telemetry_record_frame(const PneTelemetryFrame* frame);

/**
 * Flush buffered telemetry to disk.
 */
void pne_telemetry_flush(void);

/**
 * Get telemetry statistics.
 * @param total_frames Output total frames recorded
 * @param total_events Output total events recorded
 * @param buffer_usage Output current buffer usage (bytes)
 */
void pne_telemetry_get_stats(uint64_t* total_frames, uint64_t* total_events, uint64_t* buffer_usage);

#ifdef __cplusplus
}
#endif