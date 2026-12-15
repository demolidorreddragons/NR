#pragma once
#include <stdint.h>
#include <string.h>
/* Automation launch request: exact token file written via FTP to
   /data/GoldHEN/nr_launch_request.txt, consumed (unlinked) by the
   NR app on open before the menu. Format: "NR_LAUNCH_V1 CUSA34384\n".
   Anything else is ignored (fail-closed, menu opens normally). */
#define PNE_LAUNCH_REQUEST_PATH "/data/GoldHEN/nr_launch_request.txt"
#define PNE_LAUNCH_TOKEN "NR_LAUNCH_V1 "
/* PS4 LncAppParam, 24-byte hardware-aligned form evidenced by PS4
   daemon/homebrew sources (size,user_id,app_attr,enable_crash_report,
   check_flag). PS5 payloads use a wider variant; do not widen here. */
typedef struct PneLncAppParam {
    uint32_t size; int32_t user_id; int32_t app_attr;
    int32_t enable_crash_report; uint64_t check_flag;
} PneLncAppParam;
#ifdef __cplusplus
static_assert(sizeof(PneLncAppParam) == 24, "LncAppParam must be 24 bytes");
#else
_Static_assert(sizeof(PneLncAppParam) == 24, "LncAppParam must be 24 bytes");
#endif
static inline int pne_title_id_valid(const char *t) {
    if (!t) return 0;
    for (int i = 0; i < 4; i++) if (t[i] < 'A' || t[i] > 'Z') return 0;
    for (int i = 4; i < 9; i++) if (t[i] < '0' || t[i] > '9') return 0;
    return t[9] == '\0';
}
/* Parse request contents into out[10]. 1 = valid launch request. */
static inline int pne_launch_request_parse(const char *buf, char out[10]) {
    if (!buf || !out) return 0;
    if (strncmp(buf, PNE_LAUNCH_TOKEN, strlen(PNE_LAUNCH_TOKEN)) != 0) return 0;
    const char *t = buf + strlen(PNE_LAUNCH_TOKEN);
    memcpy(out, t, 9); out[9] = '\0';
    if (!pne_title_id_valid(out)) return 0;
    char c = t[9];
    return c == '\n' || c == '\r' || c == '\0';
}
static inline void pne_lnc_param_init(PneLncAppParam *p, int32_t user_id) {
    memset(p, 0, sizeof(*p)); p->size = sizeof(*p); p->user_id = user_id;
}
