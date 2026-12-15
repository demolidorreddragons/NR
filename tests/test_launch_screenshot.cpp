#include <cassert>
#include <cstring>
#include <cstdio>
#include "../installer/title_launch.h"
#include "../platform/ps4/goldhen/plugin/screenshot_request.h"
int main() {
    char title[10];
    assert(pne_launch_request_parse("NR_LAUNCH_V1 CUSA34384\n", title));
    assert(std::strcmp(title, "CUSA34384") == 0);
    assert(!pne_launch_request_parse("NR_LAUNCH_V1 cusa34384\n", title));
    assert(!pne_launch_request_parse("NR_LAUNCH_V1 CUSA3438\n", title));
    assert(!pne_launch_request_parse("CUSA34384\n", title));
    assert(!pne_launch_request_parse("NR_LAUNCH_V1 CUSA34384x", title));
    assert(!pne_launch_request_parse(nullptr, title));
    PneLncAppParam p; pne_lnc_param_init(&p, 7);
    assert(p.size == 24 && p.user_id == 7 && p.app_attr == 0 &&
           p.enable_crash_report == 0 && p.check_flag == 0);
    assert(pne_screenshot_request_valid("NR_SCREENSHOT_V1\n"));
    assert(!pne_screenshot_request_valid("NR_SCREENSHOT_V1x"));
    assert(!pne_screenshot_request_valid("screenshot"));
    /* 3840x2160 pitch 3840: padded height 2176 */
    assert(pne_screenshot_surface_bytes((int32_t)0x88000000u, 0,
           3840, 2160, 3840) == 3840ull * 2176 * 4);
    assert(pne_screenshot_surface_bytes(0x1234, 0, 1920, 1080, 1920) == 0);
    assert(pne_screenshot_surface_bytes((int32_t)0x80000000u, 2,
           1920, 1080, 1920) == 0);
    assert(pne_screenshot_surface_bytes((int32_t)0x80000000u, 1,
           1920, 1080, 1024) == 0);
    std::printf("LAUNCH_SCREENSHOT_OK\n");
    return 0;
}
