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
    in.shader_semantics_complete = true;  // host fiction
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
    // 20 embedded + hashes green, semantics incomplete: blocked.
    in = ready_input();
    in.shader_semantics_complete = false;
    v = evaluate_plugin_preflight(in);
    assert(!v.neural_allowed);
    assert(v.blockers == static_cast<std::uint32_t>(
               PluginPreflightBlocker::shader_semantics_incomplete));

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

    // Green preflight still cannot dispatch block_upsample.
    {
        const StageBlock bad[] = {StageBlock::input,
                                  StageBlock::upsample};
        auto gated = build_plugin_frame_plan(ready_input(), obs, 0.9f,
                                             bad, 2, steps, 16);
        assert(gated.kind == PluginFramePlanKind::observe_only);
        assert(gated.step_count == 0);
        assert(gated.blockers & static_cast<std::uint32_t>(
                   PluginPreflightBlocker::
                       shader_semantics_incomplete));
    }

    // Undersized step buffer fails closed.
    plan = build_plugin_frame_plan(ready_input(), obs, 0.9f, blocks, 2,
                                   steps, 1);
    assert(plan.kind == PluginFramePlanKind::observe_only);

    // Scaffold bridge: evidenced hook metadata converts, junk fails.
    ScaffoldFlipMetadata meta;
    meta.process_counter = 2000000;
    meta.counter_frequency_hz = 1000000;
    meta.display_buffer_index = 1;
    meta.submit_count = 2;
    meta.recording_enabled = true;
    PluginFlipObservation converted;
    assert(scaffold_flip_to_observation(meta, &converted));
    assert(converted.timestamp_us == 2000000);
    assert(converted.display_buffer_index == 1 && converted.dcb_count == 2);
    meta.counter_frequency_hz = 0;
    assert(!scaffold_flip_to_observation(meta, &converted));
    meta.counter_frequency_hz = 1000000;
    meta.submit_count = 0;
    assert(!scaffold_flip_to_observation(meta, &converted));
    assert(!scaffold_flip_to_observation(meta, nullptr));

    // Checklist: today's real state stays observe-only; hashes must
    // be full SHA-256 hex and PRX identity must be qualified.
    const char* hash =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    assert(is_sha256_hex(hash));
    assert(!is_sha256_hex("abc"));
    assert(!is_sha256_hex(nullptr));
    ArtifactIdentityEvidence artifacts;
    artifacts.prx_sha256 = hash;
    artifacts.pkg_sha256 = hash;
    artifacts.shader_manifest_sha256 = hash;
    auto checklist = build_preflight_checklist(ready_input(), artifacts);
    assert(!checklist.all_passed);  // identity not qualified yet
    artifacts.prx_identity_qualified = true;
    checklist = build_preflight_checklist(ready_input(), artifacts);
    assert(checklist.all_passed);
    checklist = build_preflight_checklist(PluginPreflightInput{}, artifacts);
    assert(!checklist.all_passed);
    return 0;
}
