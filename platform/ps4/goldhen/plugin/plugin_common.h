/**
 * @file plugin_common.h
 * @brief Common definitions for GoldHEN PRX plugin
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <gnm.h>
#include <gnmx.h>
#include <kernel.h>
#include <pad.h>

// ============================================================================
// Logging
// ============================================================================

#ifdef DEBUG
#define klog(fmt, ...) sceKernelDebugOutText(0, "[PNE] " fmt "\n", ##__VA_ARGS__)
#else
#define klog(fmt, ...)
#endif

#define NotifyStatic(icon, fmt, ...) \
    do { \
        SceNotificationUtilInitializeParams init = { sizeof(init) }; \
        sceNotificationUtilInit(&init); \
        SceNotificationRequest req = { sizeof(req) }; \
        req.type = SCE_NOTIFICATION_TYPE_POPUP; \
        req.iconType = icon; \
        req.message = fmt; \
        sceNotificationUtilSendNotification(&req); \
    } while(0)

#define Notify(icon, fmt, ...) \
    do { \
        char msg[256]; \
        snprintf(msg, sizeof(msg), fmt, ##__VA_ARGS__); \
        NotifyStatic(icon, msg); \
    } while(0)

// Icons
#define TEX_ICON_SYSTEM 0
#define TEX_ICON_WARNING 1
#define TEX_ICON_ERROR 2

// ============================================================================
// PRX Module Info
// ============================================================================

#define PNE_PLUGIN_NAME "PS4 Neural Engine"
#define PNE_PLUGIN_VERSION "1.0.0"
#define PNE_TITLE_ID 0x3800000000000011ULL

// ============================================================================
// Utility Macros
// ============================================================================

#define PNE_ALIGN_UP(x, a) (((x) + (a) - 1) & ~((a) - 1))
#define PNE_ALIGN_DOWN(x, a) ((x) & ~((a) - 1))
#define PNE_MIN(a, b) ((a) < (b) ? (a) : (b))
#define PNE_MAX(a, b) ((a) > (b) ? (a) : (b))
#define PNE_CLAMP(x, lo, hi) PNE_MIN(PNE_MAX(x, lo), hi)

#define PNE_ARRAY_SIZE(arr) (sizeof(arr) / sizeof(arr[0]))

// ============================================================================
// Error Codes
// ============================================================================

typedef enum PneError {
    PNE_OK = 0,
    PNE_ERROR = -1,
    PNE_ERROR_NOMEM = -2,
    PNE_ERROR_INVALID = -3,
    PNE_ERROR_NOT_FOUND = -4,
    PNE_ERROR_BUSY = -5,
    PNE_ERROR_TIMEOUT = -6,
    PNE_ERROR_UNSUPPORTED = -7,
} PneError;

// ============================================================================
// Atomic Helpers (C11)
// ============================================================================

#include <stdatomic.h>

#define PNE_ATOMIC_BOOL_INIT ATOMIC_VAR_INIT(false)
#define PNE_ATOMIC_UINT_INIT ATOMIC_VAR_INIT(0)

static inline bool pne_atomic_load_bool(atomic_bool* p) {
    return atomic_load_explicit(p, memory_order_acquire);
}

static inline void pne_atomic_store_bool(atomic_bool* p, bool v) {
    atomic_store_explicit(p, v, memory_order_release);
}

static inline uint32_t pne_atomic_load_uint(atomic_uint* p) {
    return atomic_load_explicit(p, memory_order_acquire);
}

static inline void pne_atomic_store_uint(atomic_uint* p, uint32_t v) {
    atomic_store_explicit(p, v, memory_order_release);
}

static inline uint32_t pne_atomic_fetch_add_uint(atomic_uint* p, uint32_t v) {
    return atomic_fetch_add_explicit(p, v, memory_order_acq_rel);
}

#endif // PLUGIN_COMMON_H