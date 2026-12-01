/**
 * @file telemetry.cpp
 * @brief Telemetry System Implementation
 */

#include "telemetry.hpp"
#include <kernel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <new>

// ============================================================================
// Internal State
// ============================================================================

namespace pne {
namespace telemetry {

struct TelemetryContext {
    bool initialized;
    bool recording;
    char output_root[256];

    // Ring buffer for events
    PneTelemetryEvent* event_buffer;
    uint32_t event_capacity;
    uint32_t event_head;
    uint32_t event_tail;
    uint32_t event_count;

    // Frame records
    PneTelemetryFrame* frame_buffer;
    uint32_t frame_capacity;
    uint32_t frame_head;
    uint32_t frame_tail;
    uint32_t frame_count;

    // Current frame tracking
    uint64_t current_frame_id;
    uint64_t frame_start_cpu;
    uint64_t frame_start_gpu;
    uint32_t current_title_id;
    uint32_t current_display_buffer;

    // File handles
    FILE* events_file;
    FILE* frames_file;

    // Stats
    uint64_t total_events;
    uint64_t total_frames;

    // Mutex
    SceKernelLwMutex mutex;
};

static TelemetryContext g_ctx = {};

static inline bool lock_mutex() {
    return sceKernelLwMutexLock(&g_ctx.mutex, 1000) == 0;
}

static inline void unlock_mutex() {
    sceKernelLwMutexUnlock(&g_ctx.mutex);
}

static void write_event_file(const PneTelemetryEvent* e) {
    if (g_ctx.events_file) {
        fprintf(g_ctx.events_file, "%llu,%llu,%d,%u,%u",
                e->timestamp_cpu, e->timestamp_gpu, e->type,
                e->frame_id, e->title_id);
        for (int i = 0; i < 8; ++i) {
            fprintf(g_ctx.events_file, ",%u", e->data[i]);
        }
        fprintf(g_ctx.events_file, "\n");
    }
}

static void write_frame_file(const PneTelemetryFrame* f) {
    if (g_ctx.frames_file) {
        fprintf(g_ctx.frames_file, "%llu,%llu,%llu,%llu,%llu,%u,%u,%.3f,%.3f,%.3f,%u,%llu\n",
                f->frame_id, f->timestamp_cpu_start, f->timestamp_cpu_end,
                f->timestamp_gpu_start, f->timestamp_gpu_end,
                f->title_id, f->display_buffer,
                f->frame_ms, f->gpu_ms, f->neural_ms,
                f->num_dispatches, f->vram_used);
    }
}

}  // namespace telemetry
}  // namespace pne

// ============================================================================
// API Implementation
// ============================================================================

extern "C" bool pne_telemetry_init(const char* output_root) {
    using namespace pne::telemetry;

    if (g_ctx.initialized) return true;

    // Initialize mutex
    if (sceKernelLwMutexCreate(&g_ctx.mutex, "PNETelemetryMutex", 0, 0, nullptr) < 0) {
        return false;
    }

    // Allocate buffers
    g_ctx.event_capacity = PNE_TELEMETRY_MAX_EVENTS;
    g_ctx.event_buffer = new (std::nothrow) PneTelemetryEvent[g_ctx.event_capacity];
    if (!g_ctx.event_buffer) return false;

    g_ctx.frame_capacity = PNE_TELEMETRY_MAX_FRAMES;
    g_ctx.frame_buffer = new (std::nothrow) PneTelemetryFrame[g_ctx.frame_capacity];
    if (!g_ctx.frame_buffer) return false;

    g_ctx.initialized = true;
    g_ctx.current_frame_id = 0;

    if (output_root) {
        strncpy(g_ctx.output_root, output_root, sizeof(g_ctx.output_root) - 1);
    }

    return true;
}

extern "C" void pne_telemetry_shutdown(void) {
    using namespace pne::telemetry;

    if (!g_ctx.initialized) return;

    pne_telemetry_stop();

    delete[] g_ctx.event_buffer;
    delete[] g_ctx.frame_buffer;

    sceKernelLwMutexDestroy(&g_ctx.mutex);

    memset(&g_ctx, 0, sizeof(g_ctx));
}

extern "C" bool pne_telemetry_start(const char* root) {
    using namespace pne::telemetry;

    if (!g_ctx.initialized || g_ctx.recording) return false;

    if (root) {
        strncpy(g_ctx.output_root, root, sizeof(g_ctx.output_root) - 1);
    }

    // Create directory structure
    char mkdir_cmd[512];
    snprintf(mkdir_cmd, sizeof(mkdir_cmd), "mkdir -p \"%s\"", g_ctx.output_root);
    system(mkdir_cmd);

    // Open files
    char events_path[512];
    char frames_path[512];
    snprintf(events_path, sizeof(events_path), "%s/events.csv", g_ctx.output_root);
    snprintf(frames_path, sizeof(frames_path), "%s/frames.csv", g_ctx.output_root);

    g_ctx.events_file = fopen(events_path, "w");
    g_ctx.frames_file = fopen(frames_path, "w");

    if (!g_ctx.events_file || !g_ctx.frames_file) {
        if (g_ctx.events_file) fclose(g_ctx.events_file);
        if (g_ctx.frames_file) fclose(g_ctx.frames_file);
        return false;
    }

    // Write headers with schema version
    fprintf(g_ctx.events_file, "# PNE Telemetry Schema v1\n");
    fprintf(g_ctx.events_file, "# timestamp_cpu,timestamp_gpu,type,frame_id,title_id,d0,d1,d2,d3,d4,d5,d6,d7\n");
    fprintf(g_ctx.events_file, "timestamp_cpu,timestamp_gpu,type,frame_id,title_id,d0,d1,d2,d3,d4,d5,d6,d7\n");
    fprintf(g_ctx.frames_file, "# PNE Telemetry Schema v1\n");
    fprintf(g_ctx.frames_file, "# frame_id,cpu_start,cpu_end,gpu_start,gpu_end,title_id,display_buffer,frame_ms,gpu_ms,neural_ms,num_dispatches,vram_used\n");
    fprintf(g_ctx.frames_file, "frame_id,cpu_start,cpu_end,gpu_start,gpu_end,title_id,display_buffer,frame_ms,gpu_ms,neural_ms,num_dispatches,vram_used\n");

    g_ctx.recording = true;
    g_ctx.total_events = 0;
    g_ctx.total_frames = 0;
    g_ctx.event_head = g_ctx.event_tail = g_ctx.event_count = 0;
    g_ctx.frame_head = g_ctx.frame_tail = g_ctx.frame_count = 0;

    return true;
}

extern "C" void pne_telemetry_stop(void) {
    using namespace pne::telemetry;

    if (!g_ctx.recording) return;

    // Flush remaining events
    pne_telemetry_flush();

    if (g_ctx.events_file) {
        fclose(g_ctx.events_file);
        g_ctx.events_file = nullptr;
    }
    if (g_ctx.frames_file) {
        fclose(g_ctx.frames_file);
        g_ctx.frames_file = nullptr;
    }

    g_ctx.recording = false;
}

extern "C" bool pne_telemetry_on_present(uint64_t ticks, uint64_t freq, uint32_t title_id, uint32_t display_buffer) {
    using namespace pne::telemetry;

    if (!g_ctx.initialized) return false;

    if (!lock_mutex()) return false;

    uint64_t cpu_now = sceKernelGetProcessTime();

    if (g_ctx.current_frame_id == 0) {
        // First frame - just record start
        g_ctx.frame_start_cpu = cpu_now;
        g_ctx.frame_start_gpu = ticks;
        g_ctx.current_title_id = title_id;
        g_ctx.current_display_buffer = display_buffer;
    } else {
        // Complete previous frame
        PneTelemetryFrame frame = {};
        frame.frame_id = g_ctx.current_frame_id - 1;
        frame.timestamp_cpu_start = g_ctx.frame_start_cpu;
        frame.timestamp_cpu_end = cpu_now;
        frame.timestamp_gpu_start = g_ctx.frame_start_gpu;
        frame.timestamp_gpu_end = ticks;
        frame.title_id = g_ctx.current_title_id;
        frame.display_buffer = g_ctx.current_display_buffer;
        frame.frame_ms = (float)(cpu_now - g_ctx.frame_start_cpu) * 1000.0f / sceKernelGetProcessTimeCounterFrequency();
        frame.gpu_ms = (float)(ticks - g_ctx.frame_start_gpu) * 1000.0f / freq;

        // Add to ring buffer
        if (g_ctx.frame_count < g_ctx.frame_capacity) {
            g_ctx.frame_buffer[g_ctx.frame_head] = frame;
            g_ctx.frame_head = (g_ctx.frame_head + 1) % g_ctx.frame_capacity;
            g_ctx.frame_count++;
            g_ctx.total_frames++;
        }

        write_frame_file(&frame);

        // Start new frame
        g_ctx.frame_start_cpu = cpu_now;
        g_ctx.frame_start_gpu = ticks;
        g_ctx.current_title_id = title_id;
        g_ctx.current_display_buffer = display_buffer;
    }

    g_ctx.current_frame_id++;

    unlock_mutex();
    return true;
}

extern "C" bool pne_telemetry_record_event(PneTelemetryEventType type, uint32_t frame_id, const uint32_t* data) {
    using namespace pne::telemetry;

    if (!g_ctx.initialized) return false;

    if (!lock_mutex()) return false;

    PneTelemetryEvent event = {};
    event.timestamp_cpu = sceKernelGetProcessTime();
    event.timestamp_gpu = 0;  // Would need GPU timestamp
    event.type = type;
    event.frame_id = frame_id;
    event.title_id = g_ctx.current_title_id;

    if (data) {
        memcpy(event.data, data, sizeof(event.data));
    }

    if (g_ctx.event_count < g_ctx.event_capacity) {
        g_ctx.event_buffer[g_ctx.event_head] = event;
        g_ctx.event_head = (g_ctx.event_head + 1) % g_ctx.event_capacity;
        g_ctx.event_count++;
        g_ctx.total_events++;
    }

    write_event_file(&event);

    unlock_mutex();
    return true;
}

extern "C" bool pne_telemetry_record_frame(const PneTelemetryFrame* frame) {
    using namespace pne::telemetry;

    if (!g_ctx.initialized || !frame) return false;

    if (!lock_mutex()) return false;

    if (g_ctx.frame_count < g_ctx.frame_capacity) {
        g_ctx.frame_buffer[g_ctx.frame_head] = *frame;
        g_ctx.frame_head = (g_ctx.frame_head + 1) % g_ctx.frame_capacity;
        g_ctx.frame_count++;
        g_ctx.total_frames++;
    }

    write_frame_file(frame);

    unlock_mutex();
    return true;
}

extern "C" void pne_telemetry_flush(void) {
    using namespace pne::telemetry;

    if (!g_ctx.initialized) return;

    if (!lock_mutex()) return;

    if (g_ctx.events_file) fflush(g_ctx.events_file);
    if (g_ctx.frames_file) fflush(g_ctx.frames_file);

    unlock_mutex();
}

extern "C" void pne_telemetry_get_stats(uint64_t* total_frames, uint64_t* total_events, uint64_t* buffer_usage) {
    using namespace pne::telemetry;

    if (total_frames) *total_frames = g_ctx.total_frames;
    if (total_events) *total_events = g_ctx.total_events;
    if (buffer_usage) *buffer_usage = g_ctx.event_count * sizeof(PneTelemetryEvent) + g_ctx.frame_count * sizeof(PneTelemetryFrame);
}