#include "pne/telemetry.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include <pthread.h>
// No <map>/<mutex>/<thread> here: this file links into the PRX and
// the OpenOrbis libc++ __threading_support uses nanosleep, which its
// headers do not declare. pthread only.

namespace pne::telemetry {
namespace {
void put16(FILE* f, uint16_t v) { fputc(v & 0xff, f); fputc((v >> 8) & 0xff, f); }
void put32(FILE* f, uint32_t v) { put16(f, static_cast<uint16_t>(v)); put16(f, static_cast<uint16_t>(v >> 16)); }
// fflush per frame puts filesystem latency on the present path. Batch
// flushes instead: at most kFlushEveryLines-1 lines sit in the stdio
// buffer, stop() always flushes, and a hard crash can lose that tail.
constexpr unsigned kFlushEveryLines = 60;
pthread_mutex_t pending_lock = PTHREAD_MUTEX_INITIALIZER;
// Fixed registry instead of std::map (see include note above). If it
// ever fills, note_appended reports the flush threshold so the caller
// flushes on every line: slower, never incorrect.
struct PendingSlot { const Writer* writer; unsigned lines; };
constexpr unsigned kMaxTrackedWriters = 16;
PendingSlot pending_slots[kMaxTrackedWriters] = {};
unsigned note_appended(const Writer* writer) {
    pthread_mutex_lock(&pending_lock);
    PendingSlot* free_slot = nullptr;
    for (PendingSlot& slot : pending_slots) {
        if (slot.writer == writer) {
            unsigned n = ++slot.lines;
            if (n >= kFlushEveryLines) slot.lines = 0;
            pthread_mutex_unlock(&pending_lock);
            return n;
        }
        if (!slot.writer && !free_slot) free_slot = &slot;
    }
    if (free_slot) {
        free_slot->writer = writer;
        free_slot->lines = 1;
        pthread_mutex_unlock(&pending_lock);
        return 1;
    }
    pthread_mutex_unlock(&pending_lock);
    return kFlushEveryLines;
}
void clear_pending(const Writer* writer) {
    pthread_mutex_lock(&pending_lock);
    for (PendingSlot& slot : pending_slots) {
        if (slot.writer == writer) slot = {};
    }
    pthread_mutex_unlock(&pending_lock);
}
}
Writer::Writer(const char* directory) : csv_(nullptr), previous_ticks_(0) {
    if (!directory || strlen(directory) >= sizeof(directory_)) directory_[0] = '\0';
    else { strncpy(directory_, directory, sizeof(directory_) - 1); directory_[sizeof(directory_) - 1] = '\0'; }
}
Writer::~Writer() { stop(); }
static bool ensure_directories(const char* path) {
    if (!path || strlen(path) >= 1024) return false;
    char copy[1024];
    strncpy(copy, path, sizeof(copy)-1);
    copy[sizeof(copy)-1] = '\0';
    for (char* p = copy + 1; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(copy, 0755) != 0) { struct stat st; if (stat(copy, &st) != 0 || !S_ISDIR(st.st_mode)) return false; }
            *p = '/';
        }
    }
    if (mkdir(copy, 0755) == 0) return true;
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
    const long existing = ftell(csv_);
    if (existing < 0 ||
        (existing == 0 &&
         fputs("ticks,frequency,title_id,display_buffer,delta_ticks,frametime_ms\n", csv_) == EOF) ||
        fflush(csv_) != 0) {
        fclose(csv_); csv_ = nullptr; return false;
    }
    clear_pending(this);
    previous_ticks_ = 0;
    return true;
}
void Writer::stop() {
    clear_pending(this);
    if (csv_) { fflush(csv_); fclose(csv_); csv_ = nullptr; }
    previous_ticks_ = 0;
}
bool Writer::active() const { return csv_ != nullptr; }
bool Writer::append_present(const FrameInfo& i) {
    if (!csv_ || !i.frequency) return false;
    const uint64_t delta = previous_ticks_ && i.ticks >= previous_ticks_ ? i.ticks - previous_ticks_ : 0;
    const double ms = delta ? (1000.0 * static_cast<double>(delta) / static_cast<double>(i.frequency)) : 0.0;
    if (fprintf(csv_, "%llu,%llu,%u,%u,%llu,%.6f\n",
        static_cast<unsigned long long>(i.ticks), static_cast<unsigned long long>(i.frequency),
        i.title_id, i.display_buffer, static_cast<unsigned long long>(delta), ms) < 0) return false;
    previous_ticks_ = i.ticks;
    if (note_appended(this) >= kFlushEveryLines) return fflush(csv_) == 0;
    return true;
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
    if (fflush(f) != 0 || ferror(f)) ok = false;
    return (fclose(f) == 0) && ok;
}
}
