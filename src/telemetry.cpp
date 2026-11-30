#include "pne/telemetry.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>

namespace pne::telemetry {
namespace {
void put16(FILE* f, uint16_t v) { fputc(v & 0xff, f); fputc((v >> 8) & 0xff, f); }
void put32(FILE* f, uint32_t v) { put16(f, static_cast<uint16_t>(v)); put16(f, static_cast<uint16_t>(v >> 16)); }
}
Writer::Writer(const char* directory) : csv_(nullptr), previous_ticks_(0) {
    if (!directory) directory_[0] = '\0';
    else { strncpy(directory_, directory, sizeof(directory_) - 1); directory_[sizeof(directory_) - 1] = '\0'; }
}
Writer::~Writer() { stop(); }
static bool ensure_directories(const char* path) {
    char copy[1024];
    strncpy(copy, path, sizeof(copy)-1);
    copy[sizeof(copy)-1] = '\0';
    for (char* p = copy + 1; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(copy, 0777) != 0) { struct stat st; if (stat(copy, &st) != 0 || !S_ISDIR(st.st_mode)) return false; }
            *p = '/';
        }
    }
    if (mkdir(copy, 0777) == 0) return true;
    struct stat st;
    return stat(copy, &st) == 0 && S_ISDIR(st.st_mode);
}
bool Writer::start() {
    if (csv_) return true;
    if (!directory_[0]) return false;
    if (!ensure_directories(directory_)) return false;
    char path[1200];
    if (snprintf(path, sizeof(path), "%s/%s", directory_, "frametimes.csv") >= static_cast<int>(sizeof(path))) return false;
    csv_ = fopen(path, "ab");
    if (!csv_) return false;
    if (ftell(csv_) == 0) fputs("ticks,frequency,title_id,display_buffer,delta_ticks,frametime_ms\n", csv_);
    fflush(csv_);
    previous_ticks_ = 0;
    return true;
}
void Writer::stop() {
    if (csv_) { fflush(csv_); fclose(csv_); csv_ = nullptr; }
    previous_ticks_ = 0;
}
<<<<<<< HEAD
bool Writer::active() const { return csv_ != nullptr; }
bool Writer::append_present(const FrameInfo& i) {
    if (!csv_ || !i.frequency) return false;
    const uint64_t delta = previous_ticks_ && i.ticks >= previous_ticks_ ? i.ticks - previous_ticks_ : 0;
    const double ms = delta ? (1000.0 * static_cast<double>(delta) / static_cast<double>(i.frequency)) : 0.0;
    if (fprintf(csv_, "%llu,%llu,%u,%u,%llu,%.6f\n",
        static_cast<unsigned long long>(i.ticks), static_cast<unsigned long long>(i.frequency),
        i.title_id, i.display_buffer, static_cast<unsigned long long>(delta), ms) < 0) return false;
    previous_ticks_ = i.ticks;
    return fflush(csv_) == 0;
=======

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
>>>>>>> 3de53b5 (fix: commit remaining code changes)
}
bool Writer::write_rgba8_bmp(const char* filename, const uint8_t* pixels,
                             uint32_t w, uint32_t h, size_t pitch) {
    if (!csv_ || !filename || !pixels || !w || !h || w > 16384 || h > 16384) return false;
    const uint64_t row_bytes = static_cast<uint64_t>(w) * 4;
    if (pitch < row_bytes || pitch > (1ull << 32)) return false;
    const uint64_t image_bytes = row_bytes * h;
    if (image_bytes > UINT32_MAX - 54) return false;
    FILE* f = fopen(filename, "wb");
    if (!f) return false;
    put16(f, 0x4d42); put32(f, static_cast<uint32_t>(54 + image_bytes));
    put32(f, 0); put32(f, 54); put32(f, 40); put32(f, w); put32(f, h);
    put16(f, 1); put16(f, 32); put32(f, 0); put32(f, static_cast<uint32_t>(image_bytes));
    put32(f, 2835); put32(f, 2835); put32(f, 0); put32(f, 0);
    uint8_t* row = static_cast<uint8_t*>(malloc(static_cast<size_t>(row_bytes)));
    bool ok = row != nullptr;
    for (uint32_t y = 0; y < h && ok; ++y) {
        const uint8_t* src = pixels + static_cast<size_t>(h - 1 - y) * pitch;
        for (uint32_t x = 0; x < w; ++x) {
            row[x*4] = src[x*4+2]; row[x*4+1] = src[x*4+1];
            row[x*4+2] = src[x*4]; row[x*4+3] = src[x*4+3];
        }
        ok = fwrite(row, 1, static_cast<size_t>(row_bytes), f) == row_bytes;
    }
    free(row);
    return (fclose(f) == 0) && ok;
}
}
