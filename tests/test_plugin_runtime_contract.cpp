// Plugin runtime contract: preflight is read-only and fail-closed;
// neural dispatch requires every gate plus a usable prediction.
#include "plugin_runtime_contract.h"

#include <cassert>
#include <cmath>
#include <initializer_list>

using namespace pne::gcn8;

static PluginPreflightInput ready_input() {
    PluginPreflightInput in;
    in.goldhen_plugin_loaded = true;
    in.firmware_identified = true;
    in.title_adapter_present = true;
    in.readback_fence_qualified = true;
    in.gnm_backend_present = true;
    in.embedded_shader_count = kExpectedEmbeddedShaders;
    in.embedded_hashes_verified = true;
    in.user_confirmed_activation = true;
    return in;
}

int main() {
    // Default evidence: every blocker set, neural not allowed.
    const auto def = evaluate_plugin_preflight(PluginPreflightInput{});
    assert(!def.neural_allowed && def.blockers != 0);

    // Each single missing gate blocks on its own.
    PluginPreflightInput in = ready_input();
    assert(evaluate_plugin_preflight(in).neural_allowed);
    in.gnm_backend_present = false;
    auto v = evaluate_plugin_preflight(in);
    assert(!v.neural_allowed);
    assert(v.blockers ==
           static_cast<std::uint32_t>(PluginPreflightBlocker::no_gnm_backend));
    in = ready_input();
    in.embedded_shader_count = 18;
    assert(!evaluate_plugin_preflight(in).neural_allowed);
    in = ready_input();
    in.user_confirmed_activation = false;
    assert(!evaluate_plugin_preflight(in).neural_allowed);

    const StageBlock blocks[] = {StageBlock::input, StageBlock::final};
    PlanStep steps[16];
    PluginFlipObservation obs;
    obs.timestamp_us = 1000;
    obs.recording_enabled = true;

    // All gates + prediction: neural plan with dispatches/barriers.
    auto plan = build_plugin_frame_plan(ready_input(), obs, 0.9f, blocks, 2,
                                        steps, 16);
    assert(plan.kind == PluginFramePlanKind::neural);
    assert(plan.step_count > 0 && plan.blockers == 0);
    assert(steps[0].kind == PlanStepKind::dispatch);

    // Scene cut / zero / NaN confidence: observe only, never guess.
    for (float conf : {0.0f, -1.0f, 2.0f, NAN}) {
        plan = build_plugin_frame_plan(ready_input(), obs, conf, blocks, 2,
                                       steps, 16);
        assert(plan.kind == PluginFramePlanKind::observe_only);
        assert(plan.step_count == 0);
    }

    // Not recording or broken observation: observe only.
    obs.recording_enabled = false;
    plan = build_plugin_frame_plan(ready_input(), obs, 0.9f, blocks, 2,
                                   steps, 16);
    assert(plan.kind == PluginFramePlanKind::observe_only);
    obs.recording_enabled = true;
    obs.timestamp_us = 0;
    plan = build_plugin_frame_plan(ready_input(), obs, 0.9f, blocks, 2,
                                   steps, 16);
    assert(plan.kind == PluginFramePlanKind::observe_only);
    obs.timestamp_us = 1000;

    // Missing backend (today's real state): observe only + blocker.
    in = ready_input();
    in.gnm_backend_present = false;
    in.title_adapter_present = false;
    plan = build_plugin_frame_plan(in, obs, 0.9f, blocks, 2, steps, 16);
    assert(plan.kind == PluginFramePlanKind::observe_only);
    assert(plan.blockers != 0);

    // Undersized step buffer fails closed.
    plan = build_plugin_frame_plan(ready_input(), obs, 0.9f, blocks, 2,
                                   steps, 1);
    assert(plan.kind == PluginFramePlanKind::observe_only);
    return 0;
}
