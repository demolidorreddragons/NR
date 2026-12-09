#ifndef PNE_GCN8_NEURAL_TOGGLE_H
#define PNE_GCN8_NEURAL_TOGGLE_H

#include <cstdint>

namespace pne::gcn8 {

// Host-side contract for the controller shortcut that toggles
// neural rendering (first title: God of War Ragnarok, docs/
// TITLE_PROFILE_GOD_OF_WAR_RAGNAROK.md).
//
// This is deliberately NOT an input ABI: no pad button codes,
// touchpad semantics or GoldHEN/input API cross this seam. A
// future device layer reports only whether the chosen combo
// (D-pad Up + Cross (X), a plain press, chosen by Deniz) is
// currently held, with a monotonic timestamp. The earlier
// D-pad Right + Options combo conflicted on device (Options
// opens the God of War Ragnarok menu); conflict of the new
// combo with the title's bindings is still to validate;
// this contract only guarantees the
// toggle behaviour once a combo level is supplied:
//
// - initial state OFF / observe-only (plain flip);
// - a (debounced) combo press edge toggles: ON only if all
//   external gates are green (profile/preflight/backend/
//   activation); a blocked attempt does not latch for later;
// - turning OFF is immediate on the press edge, and losing the
//   gates while ON forces OFF at once;
// - every transition to OFF requests a temporal-cache flush and
//   plain flip from the next frame; no stale enhancement;
// - contact bounce shorter than debounce_us is ignored, a held
//   combo toggles at most once, and non-monotonic timestamps
//   fail closed to OFF.

struct NeuralToggleConfig {
    // Transitions closer than this to the last accepted one are
    // treated as bounce and ignored.
    std::uint64_t debounce_us = 150000;
};

struct NeuralToggleState {
    bool enabled = false;  // OFF / observe-only at boot, always
    // Internal bookkeeping (caller-owned, zero-initialised).
    bool combo_down = false;
    std::uint64_t last_transition_us = 0;
    std::uint64_t last_timestamp_us = 0;
};

struct NeuralToggleVerdict {
    bool enabled = false;
    bool changed = false;  // state flipped on this update
    // Caller must flush the temporal cache (fb_temporal_cache_
    // flush) and present plain flips until re-enabled.
    bool flush_temporal_cache = false;
    // True whenever OFF: the frame path is a plain flip.
    bool plain_flip = true;
};

// Feed one combo-level sample. `gates_ok` is the conjunction of
// the external gates (title profile qualified, plugin preflight
// neural_allowed, readback/backend present, user activation);
// this contract never overrides them.
NeuralToggleVerdict neural_toggle_update(NeuralToggleState* state,
                                         const NeuralToggleConfig& config,
                                         bool combo_held,
                                         bool gates_ok,
                                         std::uint64_t timestamp_us) noexcept;

// Force OFF (profile/mode change, scene-cut policy, error path).
// Idempotent; requests a cache flush only if it was ON.
NeuralToggleVerdict neural_toggle_force_off(
    NeuralToggleState* state) noexcept;

}  // namespace pne::gcn8

#endif
