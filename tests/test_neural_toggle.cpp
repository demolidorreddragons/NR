// Neural toggle shortcut contract: OFF at boot, plain press
// (D-pad Up + Cross (X)) toggles on the edge with gates green,
// immediate OFF with temporal-cache flush, debounce,
// once-per-press, fail-closed clock/gates.
#include "framebuffer_adapter.h"
#include "neural_toggle.h"

#include <cassert>

using namespace pne::gcn8;

int main() {
    const NeuralToggleConfig config;  // 150 ms debounce
    NeuralToggleState state;

    // Boot state: OFF / observe-only, plain flip.
    auto v = neural_toggle_update(&state, config, false, true, 1000000);
    assert(!v.enabled && v.plain_flip && !v.changed);

    // Observe-only press (gates not green): stays OFF but reports
    // changed so the plugin notifies instead of staying silent.
    {
        NeuralToggleState observe;
        v = neural_toggle_update(&observe, config, true, false, 1000000);
        assert(!v.enabled && v.plain_flip && v.changed);
        v = neural_toggle_update(&observe, config, true, false, 2000000);
        assert(!v.enabled && !v.changed);  // holding: no repeat
    }

    // Plain press turns ON at once; holding does not re-toggle.
    v = neural_toggle_update(&state, config, true, true, 2000000);
    assert(v.enabled && v.changed && !v.plain_flip);
    assert(!v.flush_temporal_cache);
    v = neural_toggle_update(&state, config, true, true, 5000000);
    assert(v.enabled && !v.changed);
    v = neural_toggle_update(&state, config, false, true, 5100000);
    assert(v.enabled && !v.changed);

    // Next press turns OFF immediately and flushes the cache.
    FbTemporalCacheEntry cache[2];
    cache[0].valid = true;
    cache[1].valid = true;
    v = neural_toggle_update(&state, config, true, true, 6000000);
    assert(!v.enabled && v.changed && v.plain_flip);
    assert(v.flush_temporal_cache);
    assert(fb_temporal_cache_flush(cache, 2) == 2);
    assert(!cache[0].valid && !cache[1].valid);
    v = neural_toggle_update(&state, config, true, true, 7000000);
    assert(!v.enabled && !v.changed);  // same press: no re-toggle
    v = neural_toggle_update(&state, config, false, true, 7100000);
    assert(!v.enabled);

    // Gates not green: press does not enable/latch, but reports
    // changed so the plugin notifies OFF (observe-only).
    v = neural_toggle_update(&state, config, true, false, 8000000);
    assert(!v.enabled && v.changed);
    v = neural_toggle_update(&state, config, false, true, 8200000);
    v = neural_toggle_update(&state, config, true, true, 9000000);
    assert(v.enabled && v.changed);
    v = neural_toggle_update(&state, config, false, true, 9200000);

    // Bounce: release+press inside the debounce window is ignored.
    v = neural_toggle_update(&state, config, true, true, 10000000);
    assert(!v.enabled && v.changed);
    v = neural_toggle_update(&state, config, false, true, 10050000);
    v = neural_toggle_update(&state, config, true, true, 10100000);
    assert(!v.enabled && !v.changed);
    v = neural_toggle_update(&state, config, false, true, 10200000);
    v = neural_toggle_update(&state, config, true, true, 11000000);
    assert(v.enabled && v.changed);
    v = neural_toggle_update(&state, config, false, true, 11200000);

    // Losing gates while ON forces immediate OFF + flush.
    v = neural_toggle_update(&state, config, false, false, 12000000);
    assert(!v.enabled && v.changed && v.flush_temporal_cache);
    assert(v.plain_flip);

    // force_off is idempotent and flushes only when it was ON.
    v = neural_toggle_force_off(&state);
    assert(!v.enabled && !v.changed && !v.flush_temporal_cache);
    v = neural_toggle_update(&state, config, true, true, 13000000);
    assert(v.enabled);
    v = neural_toggle_force_off(&state);
    assert(!v.enabled && v.changed && v.flush_temporal_cache);

    // Non-monotonic timestamp fails closed.
    v = neural_toggle_update(&state, config, false, true, 14000000);
    v = neural_toggle_update(&state, config, true, true, 15000000);
    assert(v.enabled);
    v = neural_toggle_update(&state, config, true, true, 14500000);
    assert(!v.enabled && v.flush_temporal_cache);

    // Null state is OFF with flush requested.
    v = neural_toggle_update(nullptr, config, true, true, 1000000);
    assert(!v.enabled && v.plain_flip && v.flush_temporal_cache);
    return 0;
}
