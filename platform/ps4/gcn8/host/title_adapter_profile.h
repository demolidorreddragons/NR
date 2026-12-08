#ifndef PNE_GCN8_TITLE_ADAPTER_PROFILE_H
#define PNE_GCN8_TITLE_ADAPTER_PROFILE_H

#include <cstddef>
#include <cstdint>

namespace pne::gcn8 {

// Host-side profile for the first per-title adapter target,
// selected by Deniz: God of War Ragnarok (docs/
// TITLE_PROFILE_GOD_OF_WAR_RAGNAROK.md).
//
// Selection is the only fact asserted here. Title ID, installed
// state, app version, Pro display/performance mode, internal and
// output resolution, dynamic-resolution behaviour, checkerboard
// use/phase and frame pacing are all UNKNOWN until observed on
// the console; this header deliberately encodes no values for
// them. A profile is qualified only from device-sourced evidence
// covering every field below, and qualification alone never
// allows neural dispatch: the plugin preflight, readback/fence
// qualification, GNM backend and user activation gates in
// plugin_runtime_contract.h / validate_hardware_evidence.py
// still apply. Any missing or inconsistent observation fails
// closed to observe-only (plain flip).

inline constexpr const char* kFirstTitleDisplayName =
    "God of War Ragnarok";

enum class TitleEvidenceSource : std::uint8_t {
    unknown,
    user_reported,    // never qualifies on its own
    device_observed,  // read from the console / its logs
};

enum class TitleResolutionBehaviour : std::uint8_t {
    unknown,
    fixed,    // internal geometry constant within the mode
    dynamic,  // internal geometry varies; range must be observed
};

enum class TitleCheckerboardState : std::uint8_t {
    unknown,
    not_used,             // positively observed absent
    used_phase_known,     // phase per frame is observable (0/1)
    used_phase_unknown,   // used, but phase not observable: no
                          // temporal reuse may be credited
};

// One read-only observation set for one title/mode combination.
// Changing display mode, output geometry or app version produces
// a different profile key and requires re-observation; see
// title_profile_key_matches. Zero/false always means unknown.
struct TitleProfileObservation {
    TitleEvidenceSource source = TitleEvidenceSource::unknown;
    bool title_id_observed = false;      // exact ID read on device
    bool installed_on_pro = false;       // device inventory, not
                                         // user report
    bool app_version_observed = false;
    // Opaque mode identifier assigned by the observer for the
    // exact Pro display/performance mode in use (0 = unknown).
    // The observer records what the title/console reported; this
    // contract assigns no meaning to particular values.
    std::uint32_t display_mode_id = 0;
    std::uint32_t output_width = 0;      // scanout geometry
    std::uint32_t output_height = 0;
    std::uint32_t internal_width = 0;    // render geometry
    std::uint32_t internal_height = 0;
    TitleResolutionBehaviour resolution_behaviour =
        TitleResolutionBehaviour::unknown;
    // Observed internal-geometry range; required only when the
    // behaviour is dynamic (min <= internal <= max per axis).
    std::uint32_t internal_min_width = 0;
    std::uint32_t internal_min_height = 0;
    std::uint32_t internal_max_width = 0;
    std::uint32_t internal_max_height = 0;
    TitleCheckerboardState checkerboard =
        TitleCheckerboardState::unknown;
    // Frame pacing measured on device over one session in this
    // mode. Percentiles are observer-computed; the contract only
    // checks presence and ordering, never a target frame rate.
    std::uint32_t pacing_sample_count = 0;
    std::uint32_t frame_time_p50_us = 0;
    std::uint32_t frame_time_p95_us = 0;
    std::uint32_t frame_time_max_us = 0;
    // Coverage: pacing/geometry seen in representative gameplay,
    // not only menus/loading. Observer-attested, device session.
    bool gameplay_observed = false;
};

enum class TitleProfileBlocker : std::uint32_t {
    none = 0,
    source_not_device = 1u << 0,
    title_id_unknown = 1u << 1,
    install_unconfirmed = 1u << 2,
    app_version_unknown = 1u << 3,
    display_mode_unknown = 1u << 4,
    output_geometry_unknown = 1u << 5,
    internal_geometry_unknown = 1u << 6,
    resolution_behaviour_unknown = 1u << 7,
    dynamic_range_unobserved = 1u << 8,
    checkerboard_unresolved = 1u << 9,
    pacing_unmeasured = 1u << 10,
    gameplay_unobserved = 1u << 11,
};

struct TitleProfileVerdict {
    bool profile_qualified = false;  // true only with 0 blockers
    std::uint32_t blockers = 0;      // TitleProfileBlocker mask
    // Temporal cache reuse may be credited only when checkerboard
    // is positively absent or its phase is observable per frame.
    bool temporal_reuse_creditable = false;
};

TitleProfileVerdict evaluate_title_profile(
    const TitleProfileObservation& observation) noexcept;

// Profile identity: same mode + output geometry. A mismatch means
// the qualified profile does not describe the current session and
// observation must restart (observe-only until re-qualified).
bool title_profile_key_matches(
    const TitleProfileObservation& qualified,
    const TitleProfileObservation& current) noexcept;

// Read-only observation checklist, in the order evidence should
// be gathered on the console before any activation discussion.
enum class TitleObservationCheck : std::uint8_t {
    device_source,
    title_id,
    installed_on_pro,
    app_version,
    display_mode,
    output_geometry,
    internal_geometry,
    resolution_behaviour,
    checkerboard_state,
    frame_pacing,
    gameplay_coverage,
    count
};

struct TitleObservationChecklist {
    bool passed[static_cast<std::size_t>(
        TitleObservationCheck::count)] = {};
    bool all_passed = false;
};

TitleObservationChecklist build_title_observation_checklist(
    const TitleProfileObservation& observation) noexcept;

}  // namespace pne::gcn8

#endif
