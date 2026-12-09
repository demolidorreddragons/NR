#include "plugin_runtime_contract.h"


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
    if (!input.shader_semantics_complete)
        add(PluginPreflightBlocker::shader_semantics_incomplete);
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
    // Defense in depth: even a green preflight cannot dispatch
    // a semantically incomplete kernel named in the block list.
    if (!stage_semantics_complete(blocks, block_count)) {
        plan.blockers |= static_cast<std::uint32_t>(
            PluginPreflightBlocker::shader_semantics_incomplete);
        return plan;
    }
    if (!observation.recording_enabled || observation.timestamp_us == 0)
        return plan;
    if (!(prediction_confidence > 0.0f) || prediction_confidence > 1.0f)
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


bool scaffold_flip_to_observation(const ScaffoldFlipMetadata& meta,
                                  PluginFlipObservation* out) noexcept {
    if (out == nullptr || meta.process_counter == 0 ||
        meta.counter_frequency_hz == 0 || meta.submit_count == 0 ||
        meta.submit_count > 1024)
        return false;
    PluginFlipObservation obs;
    obs.timestamp_us = static_cast<std::uint64_t>(
        (static_cast<unsigned __int128>(meta.process_counter) * 1000000u) /
        meta.counter_frequency_hz);
    if (obs.timestamp_us == 0) return false;
    obs.display_buffer_index = meta.display_buffer_index;
    obs.dcb_count = meta.submit_count;
    obs.ccb_count = meta.submit_count;
    obs.recording_enabled = meta.recording_enabled;
    *out = obs;
    return true;
}

bool is_sha256_hex(const char* text) noexcept {
    if (text == nullptr) return false;
    for (std::size_t i = 0; i < 64; ++i) {
        const char ch = text[i];
        const bool ok = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
        if (!ok) return false;
    }
    return text[64] == '\0';
}

PreflightChecklist build_preflight_checklist(
    const PluginPreflightInput& input,
    const ArtifactIdentityEvidence& artifacts) noexcept {
    PreflightChecklist list;
    auto set = [&list](PreflightCheck check, bool ok) {
        list.passed[static_cast<std::size_t>(check)] = ok;
    };
    set(PreflightCheck::plugin_loaded, input.goldhen_plugin_loaded);
    set(PreflightCheck::firmware_identified, input.firmware_identified);
    set(PreflightCheck::title_adapter, input.title_adapter_present);
    set(PreflightCheck::readback_fence, input.readback_fence_qualified);
    set(PreflightCheck::gnm_backend, input.gnm_backend_present);
    set(PreflightCheck::embedded_shaders,
        input.embedded_shader_count == kExpectedEmbeddedShaders);
    set(PreflightCheck::embedded_hashes, input.embedded_hashes_verified);
    set(PreflightCheck::shader_semantics,
        input.shader_semantics_complete);
    set(PreflightCheck::prx_artifact_hash, is_sha256_hex(artifacts.prx_sha256));
    set(PreflightCheck::pkg_artifact_hash, is_sha256_hex(artifacts.pkg_sha256));
    set(PreflightCheck::shader_manifest_hash,
        is_sha256_hex(artifacts.shader_manifest_sha256));
    set(PreflightCheck::prx_identity, artifacts.prx_identity_qualified);
    set(PreflightCheck::user_activation, input.user_confirmed_activation);
    list.all_passed = true;
    for (bool ok : list.passed) list.all_passed = list.all_passed && ok;
    return list;
}

}  // namespace pne::gcn8
