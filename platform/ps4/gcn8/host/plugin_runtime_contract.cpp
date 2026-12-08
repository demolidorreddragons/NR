#include "plugin_runtime_contract.h"

#include <cmath>

namespace pne::gcn8 {

PluginPreflightVerdict evaluate_plugin_preflight(
    const PluginPreflightInput& input) noexcept {
    std::uint32_t blockers = 0;
    auto add = [&blockers](PluginPreflightBlocker b) {
        blockers |= static_cast<std::uint32_t>(b);
    };
    if (!input.goldhen_plugin_loaded)
        add(PluginPreflightBlocker::plugin_not_loaded);
    if (!input.firmware_identified)
        add(PluginPreflightBlocker::firmware_unknown);
    if (!input.title_adapter_present)
        add(PluginPreflightBlocker::no_title_adapter);
    if (!input.readback_fence_qualified)
        add(PluginPreflightBlocker::readback_unqualified);
    if (!input.gnm_backend_present)
        add(PluginPreflightBlocker::no_gnm_backend);
    if (input.embedded_shader_count != kExpectedEmbeddedShaders)
        add(PluginPreflightBlocker::shaders_not_embedded);
    if (!input.embedded_hashes_verified)
        add(PluginPreflightBlocker::hashes_unverified);
    if (!input.user_confirmed_activation)
        add(PluginPreflightBlocker::activation_unconfirmed);
    return PluginPreflightVerdict{blockers == 0, blockers};
}

PluginFramePlan build_plugin_frame_plan(
    const PluginPreflightInput& preflight,
    const PluginFlipObservation& observation,
    float prediction_confidence,
    const StageBlock* blocks,
    std::size_t block_count,
    PlanStep* steps,
    std::size_t step_capacity) noexcept {
    PluginFramePlan plan;
    const PluginPreflightVerdict verdict =
        evaluate_plugin_preflight(preflight);
    plan.blockers = verdict.blockers;
    if (!verdict.neural_allowed) return plan;
    if (!observation.recording_enabled || observation.timestamp_us == 0)
        return plan;
    if (!std::isfinite(prediction_confidence) ||
        prediction_confidence <= 0.0f || prediction_confidence > 1.0f)
        return plan;
    std::size_t step_count = 0;
    if (build_stage_plan(blocks, block_count, steps, step_capacity,
                         &step_count) != StagePlanError::none ||
        step_count == 0)
        return plan;
    plan.kind = PluginFramePlanKind::neural;
    plan.step_count = step_count;
    return plan;
}

}  // namespace pne::gcn8
