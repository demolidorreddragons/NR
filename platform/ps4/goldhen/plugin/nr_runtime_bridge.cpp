// Bridge implementation: owns the host-contract state the PRX
// will carry. No allocation, no exceptions/RTTI (PRX flags),
// no device calls. See nr_runtime_bridge.h for the contract.
#include "nr_runtime_bridge.h"

#include "framebuffer_adapter.h"
#include "neural_toggle.h"
#include "plugin_runtime_contract.h"
#include "render_config_menu.h"

namespace {

using namespace pne::gcn8;

struct BridgeState {
  PluginPreflightInput preflight{};
  NeuralToggleState toggle{};
  NeuralToggleConfig toggle_config{};
  RenderConfigStore configs{};
  FpsCounterState fps{};
  std::uint32_t cost_per_budget_unit_us = 0;  // uncalibrated
  std::uint32_t tile_budget = 0;
};

BridgeState g_state{};

bool gates_ok() {
  return evaluate_plugin_preflight(g_state.preflight).neural_allowed;
}

}  // namespace

extern "C" {

void pne_nr_runtime_reset(void) { g_state = BridgeState{}; }

void pne_nr_runtime_set_preflight(int plugin_loaded,
                                  int firmware_identified,
                                  int title_adapter_present,
                                  int readback_fence_qualified,
                                  int gnm_backend_present,
                                  uint32_t embedded_shader_count,
                                  int embedded_hashes_verified,
                                  int user_confirmed_activation) {
  PluginPreflightInput in{};
  in.goldhen_plugin_loaded = plugin_loaded != 0;
  in.firmware_identified = firmware_identified != 0;
  in.title_adapter_present = title_adapter_present != 0;
  in.readback_fence_qualified = readback_fence_qualified != 0;
  in.gnm_backend_present = gnm_backend_present != 0;
  in.embedded_shader_count = embedded_shader_count;
  in.embedded_hashes_verified = embedded_hashes_verified != 0;
  in.user_confirmed_activation = user_confirmed_activation != 0;
  g_state.preflight = in;
  // Losing any gate while ON forces OFF immediately.
  if (!gates_ok()) neural_toggle_force_off(&g_state.toggle);
}

uint32_t pne_nr_runtime_blockers(void) {
  return evaluate_plugin_preflight(g_state.preflight).blockers;
}

void pne_nr_runtime_set_calibration(uint32_t cost_per_budget_unit_us,
                                    uint32_t tile_budget) {
  g_state.cost_per_budget_unit_us = cost_per_budget_unit_us;
  g_state.tile_budget = tile_budget;
}

uint32_t pne_nr_runtime_combo_sample(int combo_held,
                                     uint64_t timestamp_us) {
  const NeuralToggleVerdict v = neural_toggle_update(
      &g_state.toggle, g_state.toggle_config, combo_held != 0,
      gates_ok(), timestamp_us);
  uint32_t flags = 0;
  if (v.enabled) flags |= 1u;
  if (v.changed) flags |= 2u;
  if (v.flush_temporal_cache) flags |= 4u;
  if (v.plain_flip) flags |= 8u;
  return flags;
}

int pne_nr_runtime_set_multiplier(uint64_t title_key,
                                  uint32_t multiplier) {
  if (multiplier > 255u) return 0;
  bool changed = false;
  return render_config_set(&g_state.configs, title_key,
                           static_cast<std::uint8_t>(multiplier),
                           &changed)
             ? 1
             : 0;
}

uint32_t pne_nr_runtime_multiplier(uint64_t title_key) {
  return render_config_for_title(&g_state.configs, title_key)
      .multiplier;
}

int pne_nr_runtime_set_fps_counter(uint64_t title_key, int enabled) {
  TitleRenderConfig config =
      render_config_for_title(&g_state.configs, title_key);
  config.title_key = title_key;
  config.fps_counter = enabled != 0;
  bool changed = false;
  return render_config_set(&g_state.configs, config, &changed) ? 1 : 0;
}

int pne_nr_runtime_on_flip(uint64_t process_counter,
                           uint64_t counter_frequency_hz,
                           uint32_t display_buffer_index,
                           uint32_t submit_count, int recording,
                           uint64_t title_key) {
  ScaffoldFlipMetadata meta{};
  meta.process_counter = process_counter;
  meta.counter_frequency_hz = counter_frequency_hz;
  meta.display_buffer_index = display_buffer_index;
  meta.submit_count = submit_count;
  meta.recording_enabled = recording != 0;
  PluginFlipObservation observation{};
  if (!scaffold_flip_to_observation(meta, &observation)) return 0;
  if (!gates_ok() || !g_state.toggle.enabled) return 0;

  FbAdapterConfig base{};
  base.schedule.budget = g_state.tile_budget;
  base.cost_per_budget_unit_us = g_state.cost_per_budget_unit_us;
  const TitleRenderConfig title =
      render_config_for_title(&g_state.configs, title_key);
  const EffectiveRenderConfig effective =
      resolve_render_config(base, title, g_state.toggle,
                            /*menu_open=*/false);
  return (!effective.plain_flip && effective.neural_allowed) ? 1 : 0;
}

PneNrFpsOverlay pne_nr_runtime_fps_overlay(uint64_t title_key,
                                           uint32_t frame_time_us) {
  const TitleRenderConfig title =
      render_config_for_title(&g_state.configs, title_key);
  const FpsOverlay overlay =
      fps_counter_update(&g_state.fps, title, frame_time_us);
  PneNrFpsOverlay out{};
  out.visible = overlay.visible ? 1 : 0;
  out.margin_permille = overlay.margin_permille;
  out.diameter_permille = overlay.diameter_permille;
  out.fps_x10 = overlay.fps_x10;
  out.frame_time_us = overlay.frame_time_us;
  return out;
}

}  // extern "C"
