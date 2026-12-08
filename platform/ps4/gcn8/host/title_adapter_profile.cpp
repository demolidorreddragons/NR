#include "title_adapter_profile.h"

namespace pne::gcn8 {
namespace {

void add(std::uint32_t* blockers, TitleProfileBlocker blocker) {
    *blockers |= static_cast<std::uint32_t>(blocker);
}

bool geometry_known(std::uint32_t width, std::uint32_t height) {
    return width != 0 && height != 0;
}

bool dynamic_range_observed(const TitleProfileObservation& o) {
    return geometry_known(o.internal_min_width,
                          o.internal_min_height) &&
           geometry_known(o.internal_max_width,
                          o.internal_max_height) &&
           o.internal_min_width <= o.internal_width &&
           o.internal_width <= o.internal_max_width &&
           o.internal_min_height <= o.internal_height &&
           o.internal_height <= o.internal_max_height;
}

bool pacing_measured(const TitleProfileObservation& o) {
    return o.pacing_sample_count != 0 &&
           o.frame_time_p50_us != 0 &&
           o.frame_time_p50_us <= o.frame_time_p95_us &&
           o.frame_time_p95_us <= o.frame_time_max_us;
}

}  // namespace

TitleProfileVerdict evaluate_title_profile(
    const TitleProfileObservation& o) noexcept {
    TitleProfileVerdict verdict;
    if (o.source != TitleEvidenceSource::device_observed)
        add(&verdict.blockers, TitleProfileBlocker::source_not_device);
    if (!o.title_id_observed)
        add(&verdict.blockers, TitleProfileBlocker::title_id_unknown);
    if (!o.installed_on_pro)
        add(&verdict.blockers,
            TitleProfileBlocker::install_unconfirmed);
    if (!o.app_version_observed)
        add(&verdict.blockers,
            TitleProfileBlocker::app_version_unknown);
    if (o.display_mode_id == 0)
        add(&verdict.blockers,
            TitleProfileBlocker::display_mode_unknown);
    if (!geometry_known(o.output_width, o.output_height))
        add(&verdict.blockers,
            TitleProfileBlocker::output_geometry_unknown);
    if (!geometry_known(o.internal_width, o.internal_height))
        add(&verdict.blockers,
            TitleProfileBlocker::internal_geometry_unknown);
    if (o.resolution_behaviour ==
        TitleResolutionBehaviour::unknown)
        add(&verdict.blockers,
            TitleProfileBlocker::resolution_behaviour_unknown);
    if (o.resolution_behaviour ==
            TitleResolutionBehaviour::dynamic &&
        !dynamic_range_observed(o))
        add(&verdict.blockers,
            TitleProfileBlocker::dynamic_range_unobserved);
    // Checkerboard must be resolved one way or the other. "Used,
    // phase unknown" is a resolved observation for the profile
    // itself, but it never earns temporal-reuse credit below.
    if (o.checkerboard == TitleCheckerboardState::unknown)
        add(&verdict.blockers,
            TitleProfileBlocker::checkerboard_unresolved);
    if (!pacing_measured(o))
        add(&verdict.blockers,
            TitleProfileBlocker::pacing_unmeasured);
    if (!o.gameplay_observed)
        add(&verdict.blockers,
            TitleProfileBlocker::gameplay_unobserved);

    verdict.temporal_reuse_creditable =
        o.checkerboard == TitleCheckerboardState::not_used ||
        o.checkerboard == TitleCheckerboardState::used_phase_known;
    verdict.profile_qualified = verdict.blockers == 0;
    return verdict;
}

bool title_profile_key_matches(
    const TitleProfileObservation& qualified,
    const TitleProfileObservation& current) noexcept {
    return qualified.display_mode_id != 0 &&
           qualified.display_mode_id == current.display_mode_id &&
           geometry_known(qualified.output_width,
                          qualified.output_height) &&
           qualified.output_width == current.output_width &&
           qualified.output_height == current.output_height;
}

TitleObservationChecklist build_title_observation_checklist(
    const TitleProfileObservation& o) noexcept {
    TitleObservationChecklist checklist;
    auto set = [&checklist](TitleObservationCheck check, bool ok) {
        checklist.passed[static_cast<std::size_t>(check)] = ok;
    };
    set(TitleObservationCheck::device_source,
        o.source == TitleEvidenceSource::device_observed);
    set(TitleObservationCheck::title_id, o.title_id_observed);
    set(TitleObservationCheck::installed_on_pro, o.installed_on_pro);
    set(TitleObservationCheck::app_version, o.app_version_observed);
    set(TitleObservationCheck::display_mode, o.display_mode_id != 0);
    set(TitleObservationCheck::output_geometry,
        geometry_known(o.output_width, o.output_height));
    set(TitleObservationCheck::internal_geometry,
        geometry_known(o.internal_width, o.internal_height));
    set(TitleObservationCheck::resolution_behaviour,
        o.resolution_behaviour !=
                TitleResolutionBehaviour::unknown &&
            (o.resolution_behaviour !=
                 TitleResolutionBehaviour::dynamic ||
             dynamic_range_observed(o)));
    set(TitleObservationCheck::checkerboard_state,
        o.checkerboard != TitleCheckerboardState::unknown);
    set(TitleObservationCheck::frame_pacing, pacing_measured(o));
    set(TitleObservationCheck::gameplay_coverage,
        o.gameplay_observed);
    checklist.all_passed = true;
    for (bool passed : checklist.passed)
        checklist.all_passed = checklist.all_passed && passed;
    return checklist;
}

}  // namespace pne::gcn8
