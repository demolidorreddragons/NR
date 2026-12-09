#ifndef PNE_GCN8_PLUGIN_RUNTIME_CONTRACT_H
#define PNE_GCN8_PLUGIN_RUNTIME_CONTRACT_H

#include <cstddef>
#include <cstdint>

#include "stage_sequence.h"

namespace pne::gcn8 {

// Host-side contract for the GoldHEN plugin runtime path (Phase 2).
// The plugin today only hooks sceGnmSubmitAndFlipCommandBuffers for
// timing/display-buffer metadata (platform/ps4/goldhen/plugin/main.c)
// and must never dereference a GNM GPU address as a CPU pointer.
// This contract is the fail-closed gate between that observation
// hook and any neural dispatch: it decides, from read-only preflight
// evidence, whether a frame may only be observed (plain flip) or may
// run the stage-sequence plan. It invents no GNM backend, no
// framebuffer layout and no title adapter; those remain hardware
// work, and every missing piece keeps the verdict at observe-only.

// Read-only preflight evidence. All fields default to the safe
// value; a caller must positively establish each fact (console
// inventory, adapter qualification, embedded-blob audit) before
// setting it. Evaluating preflight mutates nothing.
struct PluginPreflightInput {
    bool goldhen_plugin_loaded = false;
    bool firmware_identified = false;
    bool title_adapter_present = false;
    // Adapter completed GPU->CPU readback + fence + cache coherency
    // for this title (plugin README safety boundary).
    bool readback_fence_qualified = false;
    // A real GNM compute backend exists to consume PlanSteps.
    bool gnm_backend_present = false;
    // Embedded .sb registry audit: count of entries with real data
    // (shader_binaries registry; 20 expected) and whether every
    // blob hash matched its manifest.
    std::uint32_t embedded_shader_count = 0;
    bool embedded_hashes_verified = false;
    // Every registered stage kernel implements its semantics
    // (stage_sequence.h). Derived from the registry by the
    // bridge, not caller-asserted: block_upsample is a
    // template/no-op today, so this stays false even with all
    // 20 .sb embedded and hash-verified.
    bool shader_semantics_complete = false;
    // Deniz confirmed install/activation on the console. Without
    // it the runtime must not activate anything.
    bool user_confirmed_activation = false;
};

enum class PluginPreflightBlocker : std::uint32_t {
    none = 0,
    plugin_not_loaded = 1u << 0,
    firmware_unknown = 1u << 1,
    no_title_adapter = 1u << 2,
    readback_unqualified = 1u << 3,
    no_gnm_backend = 1u << 4,
    shaders_not_embedded = 1u << 5,
    hashes_unverified = 1u << 6,
    activation_unconfirmed = 1u << 7,
    shader_semantics_incomplete = 1u << 8,
};

struct PluginPreflightVerdict {
    bool neural_allowed = false;  // true only with zero blockers
    std::uint32_t blockers = 0;   // PluginPreflightBlocker bitmask
};

inline constexpr std::uint32_t kExpectedEmbeddedShaders = 20;

PluginPreflightVerdict evaluate_plugin_preflight(
    const PluginPreflightInput& input) noexcept;

// One flip observation from the present hook. GPU addresses are
// deliberately absent: only counts/sizes/metadata cross this seam.
struct PluginFlipObservation {
    std::uint64_t timestamp_us = 0;
    std::uint32_t display_buffer_index = 0;
    std::uint32_t dcb_count = 0;
    std::uint32_t ccb_count = 0;
    bool recording_enabled = false;  // user started a session
};

// A frame plan is either observe-only (plain flip, zero dispatch
// steps) or a stage-sequence dispatch plan. Prediction confidence
// zero / scene cut also forces observe-only: never guess.
enum class PluginFramePlanKind : std::uint8_t { observe_only, neural };

struct PluginFramePlan {
    PluginFramePlanKind kind = PluginFramePlanKind::observe_only;
    std::size_t step_count = 0;
    std::uint32_t blockers = 0;  // preflight blockers, when gated
};

// Build the frame plan. Fail-closed: any preflight blocker, a
// non-recording session, invalid observation (zero timestamp),
// prediction confidence <= 0, or a stage-plan error yields
// observe_only with step_count 0. On neural, steps[] holds the
// dispatch/barrier plan from build_stage_plan.
PluginFramePlan build_plugin_frame_plan(
    const PluginPreflightInput& preflight,
    const PluginFlipObservation& observation,
    float prediction_confidence,
    const StageBlock* blocks,
    std::size_t block_count,
    PlanStep* steps,
    std::size_t step_capacity) noexcept;


// --- Scaffold bridge (evidenced hook metadata only) ---
// Mirrors exactly what main.c's flip hook observes today:
// sceKernelGetProcessTimeCounter()+frequency, displayBufferIndex,
// submit count and the recording toggle. GPU addresses/sizes never
// cross this seam. Conversion fails closed on zero frequency,
// zero counter or an implausible submit count.
struct ScaffoldFlipMetadata {
    std::uint64_t process_counter = 0;
    std::uint64_t counter_frequency_hz = 0;
    std::uint32_t display_buffer_index = 0;
    std::uint32_t submit_count = 0;
    bool recording_enabled = false;
};

bool scaffold_flip_to_observation(const ScaffoldFlipMetadata& meta,
                                  PluginFlipObservation* out) noexcept;

// --- Read-only preflight checklist ---
// Artifact identity evidence gathered without touching the console
// state (file hashes from CI artifacts / FTP readback). A hash is
// only evidence when it is a full lowercase SHA-256 hex string;
// prx_identity_qualified stays false while the packaged-vs-installed
// PRX hash conflict (docs/PKG_INSTALLER.md) is unresolved.
struct ArtifactIdentityEvidence {
    const char* prx_sha256 = nullptr;
    const char* pkg_sha256 = nullptr;
    const char* shader_manifest_sha256 = nullptr;
    bool prx_identity_qualified = false;
};

enum class PreflightCheck : std::uint8_t {
    plugin_loaded,
    firmware_identified,
    title_adapter,
    readback_fence,
    gnm_backend,
    embedded_shaders,
    embedded_hashes,
    shader_semantics,
    prx_artifact_hash,
    pkg_artifact_hash,
    shader_manifest_hash,
    prx_identity,
    user_activation,
    count
};

struct PreflightChecklist {
    bool passed[static_cast<std::size_t>(PreflightCheck::count)] = {};
    bool all_passed = false;  // observe-only unless true
};

PreflightChecklist build_preflight_checklist(
    const PluginPreflightInput& input,
    const ArtifactIdentityEvidence& artifacts) noexcept;

bool is_sha256_hex(const char* text) noexcept;

}  // namespace pne::gcn8

#endif
