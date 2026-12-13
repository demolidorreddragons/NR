// Host proof for the display enhance dispatch gate
// (gpu_display_enhance.h): exact blocker naming, queued
// target selection, once-per-cycle and single-flight.
#include <cassert>
#include <cstdio>
#include <cstring>

#include "gpu_display_enhance.h"

namespace {
PneGpuDisplayGateInput ready_input() {
    PneGpuDisplayGateInput in{};
    in.opt_in = 1;
    in.plan_ready = 1;
    in.bubble_gate_ready = 1;
    in.staged = 1;
    in.staged_generation = 7;
    in.generation = 7;
    in.target_rel = 1;
    in.current_rel = 0;
    in.num_pending = 1;
    return in;
}
void expect_blocker(const PneGpuDisplayGateInput& in,
                    const char* want) {
    assert(std::strcmp(pne_gpu_display_blocker(&in), want) == 0);
    assert(pne_gpu_display_may_submit(&in) ==
           (std::strcmp(want, "none") == 0));
}
}  // namespace

int main() {
    // Opt-in token: exact only, optional trailing newline.
    const char* tok = PNE_GPU_DISPLAY_OPT_IN_TOKEN;
    const auto len = static_cast<uint32_t>(std::strlen(tok));
    assert(pne_gpu_display_opt_in_parse(tok, len));
    char with_nl[64];
    std::snprintf(with_nl, sizeof(with_nl), "%s\n", tok);
    assert(pne_gpu_display_opt_in_parse(with_nl, len + 1));
    assert(!pne_gpu_display_opt_in_parse(tok, len - 1));
    assert(!pne_gpu_display_opt_in_parse("PNE_GPU_DISPLAY_ENHANCE_V2", len));
    assert(!pne_gpu_display_opt_in_parse(nullptr, len));

    expect_blocker(ready_input(), "none");
    assert(pne_gpu_display_blocker(nullptr) != nullptr);

    // Default load: exact remaining blocker, never a bare 0.
    {
        auto in = ready_input();
        in.opt_in = 0;
        expect_blocker(in, "gpu_display_disabled");
    }
    {
        auto in = ready_input();
        in.plan_ready = 0;
        expect_blocker(in, "gpu_display_plan_not_ready");
    }
    {
        auto in = ready_input();
        in.bubble_gate_ready = 0;
        expect_blocker(in, "gpu_display_bubble_gate_not_ready");
    }
    {
        auto in = ready_input();
        in.staged_generation = 6;  // stale registration slots
        expect_blocker(in, "gpu_display_not_staged");
    }
    {
        auto in = ready_input();
        in.num_pending = 0;  // target may still be rendering
        expect_blocker(in, "gpu_display_no_queued_target");
    }
    {
        auto in = ready_input();
        in.target_rel = in.current_rel;  // scanout race
        expect_blocker(in, "gpu_display_no_queued_target");
    }
    {
        // Enhance is not idempotent: no compounding.
        auto in = ready_input();
        in.target_enhanced_this_cycle = 1;
        expect_blocker(in,
                       "gpu_display_already_enhanced_this_cycle");
    }
    {
        auto in = ready_input();
        in.dispatch_in_flight = 1;
        expect_blocker(in, "gpu_display_dispatch_in_flight");
    }
    {
        auto in = ready_input();
        in.failed_latched = 1;
        in.opt_in = 0;  // failure outranks opt-in absence
        expect_blocker(in, "gpu_display_failed_latched");
    }

    // Queued target: next in display order, pending only.
    assert(pne_gpu_display_queued_target(0, 3, 0, 1) == 1);
    assert(pne_gpu_display_queued_target(0, 3, 2, 2) == 0);
    assert(pne_gpu_display_queued_target(5, 3, 7, 1) == 0);
    assert(pne_gpu_display_queued_target(0, 3, 0, 0) == -1);
    assert(pne_gpu_display_queued_target(0, 1, 0, 1) == -1);
    assert(pne_gpu_display_queued_target(0, 3, 3, 1) == -1);
    assert(pne_gpu_display_queued_target(-1, 3, 0, 1) == -1);

    std::printf("gpu_display_enhance ok\n");
    return 0;
}
