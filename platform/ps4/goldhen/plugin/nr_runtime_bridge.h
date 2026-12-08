#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

// C ABI seam between the GoldHEN plugin scaffold (main.c, C) and
// the host contracts (platform/ps4/gcn8/host/*.hpp-style C++):
// plugin preflight, neural toggle, per-title render config menu,
// framebuffer adapter config and the FPS bubble overlay model.
//
// Fail-closed by construction: preflight evidence starts empty,
// the toggle starts OFF, cost calibration starts at zero
// (uncalibrated) and the saved multiplier defaults to 1x, so
// pne_nr_runtime_on_flip() returns observe-only (plain flip)
// until a device layer positively establishes every gate.
// Nothing here dispatches GNM work, reads a framebuffer, reads
// pad buttons or draws the overlay: those device pieces do not
// exist yet (docs/PRX_RUNTIME_BRIDGE.md).

// Reset all bridge state (toggle OFF, empty preflight, default
// per-title config, zero calibration). Call from plugin_load.
void pne_nr_runtime_reset(void);

// Record read-only preflight evidence gathered by the device
// layer. Any zero keeps its blocker; see PluginPreflightInput.
void pne_nr_runtime_set_preflight(int plugin_loaded,
                                  int firmware_identified,
                                  int title_adapter_present,
                                  int readback_fence_qualified,
                                  int gnm_backend_present,
                                  uint32_t embedded_shader_count,
                                  int embedded_hashes_verified,
                                  int user_confirmed_activation);

// Current preflight blocker bitmask (PluginPreflightBlocker).
uint32_t pne_nr_runtime_blockers(void);

// Measured scheduler cost calibration from the device. Zero
// (the default) means uncalibrated and forces plain flip.
void pne_nr_runtime_set_calibration(uint32_t cost_per_budget_unit_us,
                                    uint32_t tile_budget);

// Feed one combo-level sample (D-pad Right + Options, plain
// press; the device layer reports only held/not-held plus a
// monotonic timestamp -- no pad ABI crosses this seam).
// Returns flag bits: 1=enabled, 2=changed, 4=flush temporal
// cache, 8=plain flip.
uint32_t pne_nr_runtime_combo_sample(int combo_held,
                                     uint64_t timestamp_us);

// Per-title multiplier (1x..10x) from the config menu. Returns
// 1 when saved, 0 when rejected (invalid title/multiplier).
int pne_nr_runtime_set_multiplier(uint64_t title_key,
                                  uint32_t multiplier);
uint32_t pne_nr_runtime_multiplier(uint64_t title_key);
int pne_nr_runtime_set_fps_counter(uint64_t title_key, int enabled);

// One flip observation from the evidenced hook metadata only
// (process counter/frequency, display buffer, submit count,
// recording). Returns 1 only when preflight, toggle, saved
// config and calibration all allow neural planning; otherwise
// 0 = observe-only plain flip. GPU addresses never cross here.
int pne_nr_runtime_on_flip(uint64_t process_counter,
                           uint64_t counter_frequency_hz,
                           uint32_t display_buffer_index,
                           uint32_t submit_count, int recording,
                           uint64_t title_key);

typedef struct PneNrFpsOverlay {
  int visible;              // round badge, top-left, when on
  uint32_t margin_permille;
  uint32_t diameter_permille;
  uint32_t fps_x10;         // smoothed, tenths
  uint32_t frame_time_us;   // smoothed (EMA)
} PneNrFpsOverlay;

// FPS bubble model for the title; the device layer only
// rasterizes it (no draw path exists in the plugin yet).
PneNrFpsOverlay pne_nr_runtime_fps_overlay(uint64_t title_key,
                                           uint32_t frame_time_us);

#ifdef __cplusplus
}
#endif
