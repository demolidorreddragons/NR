#pragma once
#include <stdint.h>
#include <string.h>
/* Internal screenshot: automation writes exact token via FTP to
   /data/GoldHEN/nr_screenshot_request.txt; plugin flip thread polls
   throttled, unlinks it, copies the displayed surface raw, and a
   detached thread writes raw+meta under /data/GoldHEN/. Host
   (tools/automation/nr_cycle.py) pulls via FTP and de-tiles to BMP.
   Raw dump only: no swizzle math duplicated in the plugin. */
#define PNE_SCREENSHOT_REQUEST_PATH "/data/GoldHEN/nr_screenshot_request.txt"
#define PNE_SCREENSHOT_RAW_PATH "/data/GoldHEN/nr_screenshot.raw"
#define PNE_SCREENSHOT_META_PATH "/data/GoldHEN/nr_screenshot.meta"
#define PNE_SCREENSHOT_TOKEN "NR_SCREENSHOT_V1"
static inline int pne_screenshot_request_valid(const char *buf) {
    if (!buf) return 0;
    size_t n = strlen(PNE_SCREENSHOT_TOKEN);
    if (strncmp(buf, PNE_SCREENSHOT_TOKEN, n) != 0) return 0;
    char c = buf[n];
    return c == '\n' || c == '\r' || c == '\0';
}
/* Surface bytes to dump: pitch x (height padded to 128 rows) x 4,
   capped; 0 = unqualified (fail-closed, capture nothing). */
static inline uint64_t pne_screenshot_surface_bytes(
    int32_t format, int32_t tiling, uint32_t w, uint32_t h, uint32_t pitch) {
    if ((uint32_t)format != 0x88000000u && (uint32_t)format != 0x80000000u)
        return 0;
    if (tiling != 0 && tiling != 1) return 0;
    if (!w || !h || pitch < w || w > 7680 || h > 4320 || pitch > 7680)
        return 0;
    uint64_t padded_h = ((uint64_t)h + 127u) & ~127ull;
    uint64_t bytes = (uint64_t)pitch * padded_h * 4ull;
    return bytes <= 128ull * 1024 * 1024 ? bytes : 0;
}
