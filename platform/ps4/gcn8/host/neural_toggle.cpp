#include "neural_toggle.h"

namespace pne::gcn8 {
namespace {

NeuralToggleVerdict verdict(const NeuralToggleState& state, bool changed,
                            bool flush) {
    NeuralToggleVerdict v;
    v.enabled = state.enabled;
    v.changed = changed;
    v.flush_temporal_cache = flush;
    v.plain_flip = !state.enabled;
    return v;
}

NeuralToggleVerdict turn_off(NeuralToggleState* state) {
    const bool was_enabled = state->enabled;
    state->enabled = false;
    return verdict(*state, was_enabled, was_enabled);
}

}  // namespace

NeuralToggleVerdict neural_toggle_update(NeuralToggleState* state,
                                         const NeuralToggleConfig& config,
                                         bool combo_held, bool gates_ok,
                                         std::uint64_t timestamp_us) noexcept {
    if (state == nullptr) {
        NeuralToggleVerdict v;  // OFF, plain flip, flush requested
        v.flush_temporal_cache = true;
        return v;
    }
    // Non-monotonic clock: never trust the sample, fail closed.
    if (timestamp_us < state->last_timestamp_us) {
        state->combo_down = false;
        return turn_off(state);
    }
    state->last_timestamp_us = timestamp_us;

    // Losing any external gate while ON disables immediately,
    // regardless of the combo.
    if (state->enabled && !gates_ok) return turn_off(state);

    if (combo_held != state->combo_down) {
        // Debounce: ignore flips too close to the last accepted
        // transition (initial state accepts the first press).
        const bool bounce =
            state->last_transition_us != 0 &&
            timestamp_us - state->last_transition_us < config.debounce_us;
        if (!bounce) {
            state->combo_down = combo_held;
            state->last_transition_us = timestamp_us;
            if (combo_held) {
                // Plain press toggles on the edge; ON still
                // requires every external gate green.
                if (state->enabled) return turn_off(state);
                if (gates_ok) {
                    state->enabled = true;
                    return verdict(*state, true, false);
                }
                // Observe-only press: stay OFF, but report the
                // press as changed so the plugin notifies
                // "OFF (observe-only)" instead of staying silent
                // (the on-device bug Deniz hit: no message at all).
                return verdict(*state, true, false);
            }
        }
    }

    return verdict(*state, false, false);
}

NeuralToggleVerdict neural_toggle_force_off(
    NeuralToggleState* state) noexcept {
    if (state == nullptr) {
        NeuralToggleVerdict v;
        v.flush_temporal_cache = true;
        return v;
    }
    return turn_off(state);
}

}  // namespace pne::gcn8
