/**
 * @file plugin_common.c
 * @brief Common Plugin Helpers Implementation
 */

#include "plugin_common.h"
#include <kernel.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

// ============================================================================
// Notification Implementation
// ============================================================================

static bool g_notif_initialized = false;

static void ensure_notif_init(void) {
    if (!g_notif_initialized) {
        SceNotificationUtilInitializeParams init = { sizeof(init) };
        sceNotificationUtilInit(&init);
        g_notif_initialized = true;
    }
}

void NotifyStatic(int icon, const char* msg) {
    ensure_notif_init();
    SceNotificationRequest req = { sizeof(req) };
    req.type = SCE_NOTIFICATION_TYPE_POPUP;
    req.iconType = icon;
    req.message = msg;
    sceNotificationUtilSendNotification(&req);
}

void Notify(int icon, const char* fmt, ...) {
    ensure_notif_init();
    char msg[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);
    SceNotificationRequest req = { sizeof(req) };
    req.type = SCE_NOTIFICATION_TYPE_POPUP;
    req.iconType = icon;
    req.message = msg;
    sceNotificationUtilSendNotification(&req);
}

// ============================================================================
// Kernel Debug Log
// ============================================================================

void klog(const char* fmt, ...) {
#ifdef DEBUG
    char buf[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), "[PNE] ", args);
    vsnprintf(buf + 5, sizeof(buf) - 5, fmt, args);
    va_end(args);
    sceKernelDebugOutText(0, buf);
    sceKernelDebugOutText(0, "\n");
#else
    (void)fmt;
#endif
}

// ============================================================================
// Atomic Helpers
// ============================================================================

bool pne_atomic_load_bool(atomic_bool* p) {
    return atomic_load_explicit(p, memory_order_acquire);
}

void pne_atomic_store_bool(atomic_bool* p, bool v) {
    atomic_store_explicit(p, v, memory_order_release);
}

uint32_t pne_atomic_load_uint(atomic_uint* p) {
    return atomic_load_explicit(p, memory_order_acquire);
}

void pne_atomic_store_uint(atomic_uint* p, uint32_t v) {
    atomic_store_explicit(p, v, memory_order_release);
}

uint32_t pne_atomic_fetch_add_uint(atomic_uint* p, uint32_t v) {
    return atomic_fetch_add_explicit(p, v, memory_order_acq_rel);
}

// ============================================================================
// String Helpers
// ============================================================================

void pne_strlcpy(char* dst, const char* src, size_t dst_size) {
    if (dst_size == 0) return;
    size_t n = strlen(src);
    if (n >= dst_size) n = dst_size - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}

int pne_strcmp(const char* a, const char* b) {
    return strcmp(a, b);
}

// ============================================================================
// Memory Helpers
// ============================================================================

void* pne_malloc(size_t size) {
    return malloc(size);
}

void pne_free(void* ptr) {
    free(ptr);
}

void* pne_memalign(size_t alignment, size_t size) {
    return memalign(alignment, size);
}

// ============================================================================
// Time Helpers
// ============================================================================

uint64_t pne_get_time_ns(void) {
    return sceKernelGetProcessTime();
}

uint64_t pne_get_time_freq(void) {
    return sceKernelGetProcessTimeCounterFrequency();
}

float pne_cycles_to_ms(uint64_t cycles) {
    return (float)cycles * 1000.0f / (float)pne_get_time_freq();
}