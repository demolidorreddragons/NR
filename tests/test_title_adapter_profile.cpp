// Title adapter profile (God of War Ragnarok, first target):
// selection alone qualifies nothing; only a complete device-
// observed set does, and checkerboard phase-unknown earns no
// temporal-reuse credit. Synthetic values below are test
// fixtures, not claims about the game.
#include "title_adapter_profile.h"

#include <cassert>
#include <cstring>

using namespace pne::gcn8;

static TitleProfileObservation complete_fixture() {
    TitleProfileObservation o;
    o.source = TitleEvidenceSource::device_observed;
    o.title_id_observed = true;
    o.installed_on_pro = true;
    o.app_version_observed = true;
    o.display_mode_id = 1;
    o.output_width = 1920;
    o.output_height = 1080;
    o.internal_width = 1920;
    o.internal_height = 1080;
    o.resolution_behaviour = TitleResolutionBehaviour::fixed;
    o.checkerboard = TitleCheckerboardState::not_used;
    o.pacing_sample_count = 600;
    o.frame_time_p50_us = 16000;
    o.frame_time_p95_us = 17000;
    o.frame_time_max_us = 20000;
    o.gameplay_observed = true;
    return o;
}

int main() {
    assert(std::strcmp(kFirstTitleDisplayName,
                       "God of War Ragnarok") == 0);

    // Today's real state: title selected, nothing observed.
    const auto def = evaluate_title_profile(TitleProfileObservation{});
    assert(!def.profile_qualified && def.blockers != 0);
    assert(!def.temporal_reuse_creditable);
    assert(!build_title_observation_checklist(
                TitleProfileObservation{})
                .all_passed);

    // Complete device-observed fixture qualifies.
    auto o = complete_fixture();
    auto v = evaluate_title_profile(o);
    assert(v.profile_qualified && v.blockers == 0);
    assert(v.temporal_reuse_creditable);
    assert(build_title_observation_checklist(o).all_passed);

    // User-reported evidence never qualifies.
    o.source = TitleEvidenceSource::user_reported;
    v = evaluate_title_profile(o);
    assert(!v.profile_qualified);
    assert(v.blockers == static_cast<std::uint32_t>(
                             TitleProfileBlocker::source_not_device));
    o = complete_fixture();

    // Dynamic resolution without an observed range blocks; with a
    // consistent range it qualifies, inconsistent range blocks.
    o.resolution_behaviour = TitleResolutionBehaviour::dynamic;
    v = evaluate_title_profile(o);
    assert(!v.profile_qualified);
    assert(v.blockers ==
           static_cast<std::uint32_t>(
               TitleProfileBlocker::dynamic_range_unobserved));
    o.internal_min_width = 1280;
    o.internal_min_height = 720;
    o.internal_max_width = 1920;
    o.internal_max_height = 1080;
    assert(evaluate_title_profile(o).profile_qualified);
    o.internal_max_width = 1600;  // internal now above max
    assert(!evaluate_title_profile(o).profile_qualified);
    o = complete_fixture();

    // Checkerboard unresolved blocks; used-with-unknown-phase
    // qualifies the profile but earns no temporal credit;
    // used-with-known-phase earns credit.
    o.checkerboard = TitleCheckerboardState::unknown;
    assert(!evaluate_title_profile(o).profile_qualified);
    o.checkerboard = TitleCheckerboardState::used_phase_unknown;
    v = evaluate_title_profile(o);
    assert(v.profile_qualified && !v.temporal_reuse_creditable);
    o.checkerboard = TitleCheckerboardState::used_phase_known;
    v = evaluate_title_profile(o);
    assert(v.profile_qualified && v.temporal_reuse_creditable);
    o = complete_fixture();

    // Pacing must be measured and ordered; menus alone insufficient.
    o.frame_time_p95_us = 15000;  // below p50: inconsistent
    assert(!evaluate_title_profile(o).profile_qualified);
    o = complete_fixture();
    o.pacing_sample_count = 0;
    assert(!evaluate_title_profile(o).profile_qualified);
    o = complete_fixture();
    o.gameplay_observed = false;
    assert(!evaluate_title_profile(o).profile_qualified);
    o = complete_fixture();

    // Mode/output change invalidates the profile key.
    auto current = o;
    assert(title_profile_key_matches(o, current));
    current.display_mode_id = 2;
    assert(!title_profile_key_matches(o, current));
    current = o;
    current.output_width = 3840;
    assert(!title_profile_key_matches(o, current));
    assert(!title_profile_key_matches(TitleProfileObservation{},
                                      current));
    return 0;
}
