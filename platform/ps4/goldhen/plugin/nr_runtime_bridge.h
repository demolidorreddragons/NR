#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

// C ABI seam between the GoldHEN plugin (main.c, C) and the
// host contracts (platform/ps4/gcn8/host/*.h, C++):
// plugin preflight, neural toggle, per-title render config menu,
// framebuffer adapter config and the FPS bubble overlay model.
//
// Fail-closed by construction: preflight evidence starts empty,
// the toggle starts OFF, cost calibration starts at zero
// (uncalibrated) and the saved multiplier defaults to 1x, so
// pne_nr_runtime_on_flip() returns observe-only (plain flip)
// until a device layer positively establishes every gate.
// The GNM backend/device/submit-gate/calibration contracts are
// linked and prepared observe-only (embedded .sb registers
// parsed, scratch assessed, arena/submission planned, flip
// pacing recorded); nothing here dispatches GNM work or submits
// a command buffer until device evidence qualifies each gate
// (docs/PRX_RUNTIME_BRIDGE.md). The one device-proven write
// path is the FPS bubble + image-enhance overlay drawn into
// the captured display buffer behind the toggle (below).

// Threading: every entry below is safe to call concurrently
// from the flip hook, flip-event and input threads (one
// internal mutex serializes the state). The flip-hook
// observe-only entries (on_flip, probe_*) and overlay_on
// try-lock and fail closed when contended instead of
// stalling the submit thread. Pure helpers (build_id,
// bubble_target_index, blit_plan, gpu_probe_build_dcb) touch
// no state.
//
// Reset all bridge state (toggle OFF, empty preflight, default
// per-title config, zero calibration). Call from plugin_load.
void pne_nr_runtime_reset(void);
// Explicit off (quit/unload): clears neural
// AND overlay intent plus the combo level, so reconnect
// cannot desync against a stale combo_down.
void pne_nr_runtime_force_off(void);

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

// Combo-sample result flags.
enum PneNrComboFlags {
  PNE_NR_FLAG_ENABLED = 1,
  PNE_NR_FLAG_CHANGED = 2,
  PNE_NR_FLAG_FLUSH_CACHE = 4,
  PNE_NR_FLAG_PLAIN_FLIP = 8,
  // FPS bubble overlay on (toggled by the same Up+X press,
  // independent of the neural gates).
  PNE_NR_FLAG_OVERLAY_ON = 16
};
// Feed one combo-level sample (D-pad Up + Cross (X), plain
// press; the device layer reports only held/not-held plus a
// monotonic timestamp -- no pad ABI crosses this seam).
// Sample every input poll, not only on level change, so a
// debounced release is eventually accepted. One state
// machine: an accepted (debounced) press edge toggles the
// overlay intent; neural enabled is intent && preflight
// gates. Gate loss turns neural off but preserves intent;
// non-monotonic timestamps fail closed (intent cleared).
// Returns PneNrComboFlags bits.
uint32_t pne_nr_runtime_combo_sample(int combo_held,
                                     uint64_t timestamp_us);

// Per-title multiplier (1x..10x) from the config menu. Returns
// 1 when saved, 0 when rejected (invalid title/multiplier).
int pne_nr_runtime_set_multiplier(uint64_t title_key,
                                  uint32_t multiplier);
uint32_t pne_nr_runtime_multiplier(uint64_t title_key);
// Load the menu app's saved config store text
// (/data/GoldHEN/ps4_neural_engine_config.txt, read by the
// device layer). Fail-closed: null/empty/corrupt text keeps
// the current store (universal default after reset) and
// returns 0; a valid store replaces it and returns 1.
int pne_nr_runtime_load_config_text(const char* text,
                                    uint32_t length);
// Clear the saved store back to the universal default (the
// device layer calls this when the config file is absent or
// corrupt, so a stale earlier profile never survives it).
void pne_nr_runtime_reset_config(void);
uint32_t pne_nr_runtime_config_entries(void);
// Menu Frame Generator mode for the universal profile:
// 0 off, 1 x2, 2 automatic. FG decision evidence input
// (fg_synthesis_gate.h pne_fg_decision_blocker) and, since
// 0.22, the user-facing opt-in itself: main.c resolves
// x2/auto into synthesis+substitute opt-ins (x2 also
// own-flip) and Off disarms them again
// (pne_fg_opt_ins_resolve); every proof gate still applies
// before anything presents.
int pne_nr_runtime_fg_config_mode(void);
// Layout evidence for one exact surface: proven only when
// the base/Neo winner is locked for this surface signature
// (or the surface is linear, where layout is identity).
// layout_neo: 1 = Neo, 0 = base/linear.
typedef struct PneNrFgLayoutEvidence {
  int proven;
  int layout_neo;
  int locked;
  int winner;  // PNE_NR_LAYOUT_* diag values
} PneNrFgLayoutEvidence;
PneNrFgLayoutEvidence pne_nr_runtime_fg_layout_evidence(
    int32_t pixel_format, int32_t tiling_mode, uint32_t width,
    uint32_t height, uint32_t pitch);
// Score the layout from a displayed buffer (throttled,
// streak-locked like the bubble path) and return the
// evidence. identity_proven must be the caller's scanout
// identity proof for this buffer; without it nothing is read.
PneNrFgLayoutEvidence pne_nr_runtime_fg_layout_probe(
    const void* buffer, uint64_t buffer_bytes,
    int32_t pixel_format, int32_t tiling_mode, uint32_t width,
    uint32_t height, uint32_t pitch, int identity_proven);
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

// FPS bubble model for the title. Rasterizing into staging
// is pne_nr_runtime_rasterize_overlay; drawing into the
// captured display buffer is pne_nr_runtime_draw_bubble.
PneNrFpsOverlay pne_nr_runtime_fps_overlay(uint64_t title_key,
                                           uint32_t frame_time_us);

// --- Observe-only device preparation (no dispatch) ---

// Parse the 20 embedded .sb register blocks, assess scratch,
// and plan the device arena + whole-frame submission budget.
// Returns shaders parsed (20 expected); 0 on any failure, in
// which case every submit blocker stays set. Idempotent;
// call after reset from plugin_load. Plans only: no memory is
// allocated and nothing is submitted.
uint32_t pne_nr_runtime_prepare(void);
// 1 when prepare() succeeded and no shader needs scratch.
int pne_nr_runtime_scratch_clear(void);
// Planned arena size in bytes (0 before prepare).
uint64_t pne_nr_runtime_arena_bytes(void);
// Device layer reports the garlic arena it actually allocated
// and mapped; only then are arena/fence qualified and the EOP
// fence plan built at base+fence_offset. Returns 1 accepted.
int pne_nr_runtime_set_arena_base(uint64_t base_addr);
// Device evidence for the hook-submit gate (AreSubmitsAllowed
// query, reentrancy/ordering/queue-full proofs). All zero by
// default = observe-only.
void pne_nr_runtime_set_submit_evidence(int submits_allowed,
                                        int hook_reentrancy_proven,
                                        int flip_ordering_proven,
                                        int queue_full_fallback_proven);
// SubmitBlocker bitmask (gnm_submit_gate.h); may_submit is 1
// only with zero blockers. The dispatch path must also hold
// the single-flight guard across its submit.
uint32_t pne_nr_runtime_submit_blockers(void);
int pne_nr_runtime_may_submit(void);
int pne_nr_runtime_submit_guard_acquire(void);
void pne_nr_runtime_submit_guard_release(void);

// --- Minimal GPU proof probe (gnm_gpu_probe.h) ---
// One-shot, behind the Up+X toggle: pre-staged by the
// plugin input thread, submitted post-flip from the submit
// hook when it sees AreSubmitsAllowed==1 (the input thread
// only ever sampled 0; gpu_hook_submit.h): direct GNM
// submit imports
// (runtime module/dlsym resolved 0/3 on device), allocate/map
// a garlic arena, submit a fence-only
// DCB of our own and poll the EOP label. No shader dispatch,
// no title/display buffer access. Step codes are raw driver
// returns; kPneNrGpuProbeStepNotRun marks a step never run.
#define PNE_NR_GPU_PROBE_STEP_NOT_RUN 0x7fffffff
typedef struct PneNrGpuProbeResult {
  uint32_t resolved_mask;  // GpuProbeSymbol bits
  int32_t submits_allowed;  // raw AreSubmitsAllowed return
  int32_t alloc_result;
  int32_t map_result;
  int cpu_rw_ok;
  int32_t submit_result;
  int32_t submit_done_result;
  int label_seen;
  uint32_t elapsed_us;
  uint64_t arena_base;  // never logged; qualifies the arena
  // 1 only when this DCB was submitted post-flip from the
  // submit hook (gpu_hook_submit.h). With label_seen it is
  // the hook-submit proof; any other context leaves the
  // hook_submit blocker set.
  int submitted_from_hook;
} PneNrGpuProbeResult;
// 1 exactly once per reset; later calls return 0.
int pne_nr_runtime_gpu_probe_begin(void);
// Record the probe outcome; returns the GpuProbeBlocker mask
// still blocking a GPU enhance dispatch. Descriptor and
// hook-submit bits are evidence-fed (self-test report /
// hook-submitted fence label), never structural. A proven arena +
// fence qualifies arena/fence in the submit gate and a
// positive AreSubmitsAllowed answer is recorded; hook
// reentrancy/ordering/queue-full stay unproven, so
// may_submit stays 0.
uint32_t pne_nr_runtime_gpu_probe_report(
    const PneNrGpuProbeResult* result);
uint32_t pne_nr_runtime_gpu_probe_blockers(void);
// GPU image-enhance dispatch plan, ready behind its gate:
// computed only from the saved profile + captured surface,
// never submitted here. ready=1 requires zero blockers:
// probe-proven arena/fence/submit in this load, the
// image_enhance .sb embedded (it is), an exact own-surface
// self-test pass qualifying the raw-buffer descriptor ABI,
// and a hook-submitted fence label proving hook submit.
// Until that same-load device evidence is reported, ready
// stays 0 and blockers name why; the CPU enhance write
// stays disabled (running-slice artifact on device).
// pixel_count/groups cover the RAW surface
// (pitch x padded height): image_enhance is pointwise on
// the raw scan, tiling-permutation invariant, so covering
// only width x height would miss visible pixels whose raw
// offset lies in the padding tail. Bits 0..6 mirror
// GpuProbeBlocker.
enum PneNrGpuEnhanceBlocker {
  PNE_NR_GPU_BLOCK_SYMBOLS = 1u << 0,
  PNE_NR_GPU_BLOCK_SUBMITS = 1u << 1,
  PNE_NR_GPU_BLOCK_ARENA = 1u << 2,
  PNE_NR_GPU_BLOCK_FENCE = 1u << 3,
  PNE_NR_GPU_BLOCK_SHADER_ABSENT = 1u << 4,
  PNE_NR_GPU_BLOCK_DESCRIPTOR = 1u << 5,
  PNE_NR_GPU_BLOCK_HOOK_SUBMIT = 1u << 6,
  PNE_NR_GPU_BLOCK_OVERLAY_OFF = 1u << 7,
  PNE_NR_GPU_BLOCK_SURFACE = 1u << 8
};
typedef struct PneNrGpuEnhancePlan {
  int ready;
  uint32_t blockers;
  uint32_t groups_x;  // ceil(width/8), shader local 8x8
  uint32_t groups_y;  // ceil(height/8)
  uint64_t pixel_count;
  int ten_bit;  // A2R10G10B10 vs A8R8G8B8
  uint32_t veil_reduction, vibrance, clarity, deep_blacks;
  int32_t color_temperature;
  uint32_t multiplier;  // own-neural relevance 1..10
} PneNrGpuEnhancePlan;
int pne_nr_runtime_gpu_enhance_plan(int32_t pixel_format,
    int32_t tiling_mode, uint32_t width, uint32_t height,
    uint32_t pitch, PneNrGpuEnhancePlan* out);
// Build the 6-dword fence DCB for the probe arena label.
// Returns 1 on success, 0 fail-closed (bad address/value).
int pne_nr_runtime_gpu_probe_build_dcb(uint64_t label_gpu_addr,
                                       uint32_t out_dwords[6]);

// Own-surface image_enhance dispatch self-test
// (gnm_enhance_dispatch.h): first real compute dispatch, on
// a 64x64 surface in our own arena, never the display
// buffer. Prepare is one-shot and fail-closed unless the
// fence probe already proved arena+submit+fence in this
// load and the embedded .sb parses with the evidenced
// shape (8x8x1, indirect table at SGPR2, no scratch).
typedef struct PneNrGpuEnhanceSelfTest {
  const uint8_t* code_data;  // GCN code inside the .sb
  uint32_t code_bytes;
  uint64_t code_offset;     // in arena, 256-aligned
  uint64_t table_offset;    // descriptor table in arena
  uint64_t surface_offset;  // 64x64 A2R10G10B10 in arena
  uint32_t stage_registers[7];   // for sceGnmSetCsShader
  uint32_t descriptor[4];        // V# at table offset 0
  uint32_t user_data_dcb[10];    // SET_SH_REG USER_DATA_2..9
  uint32_t groups_x, groups_y;   // dispatch dims (8x8)
  uint32_t pixel_count;
} PneNrGpuEnhanceSelfTest;
int pne_nr_runtime_gpu_enhance_selftest_prepare(
    uint64_t arena_base, PneNrGpuEnhanceSelfTest* out);
// Same prepare, naming the exact first failure for klog
// (blocker may be NULL): fence unproven, arena shape, shader
// absent/parse/shape, or which DCB piece failed to build.
// A bare skipped=gate left the console run ambiguous.
int pne_nr_runtime_gpu_enhance_selftest_prepare_ex(
    uint64_t arena_base, PneNrGpuEnhanceSelfTest* out,
    const char** blocker);
// Fill the self-test surface with the pattern and verify it
// after the fence: returns mismatch count vs the CPU
// reference; first mismatch index/expected/got via out
// params (any may be NULL). On success (or a null surface)
// the out params are still written: first_index is
// pixel_count ("no first mismatch"), expected/got are 0 --
// a failed verify never leaves stale values behind for the
// next call's log line. Pure helpers, no state.
void pne_nr_runtime_gpu_enhance_selftest_fill(uint32_t* surface);
uint32_t pne_nr_runtime_gpu_enhance_selftest_verify(
    const uint32_t* surface, uint32_t* first_index,
    uint32_t* first_expected, uint32_t* first_got);
// Report the own-surface self-test outcome (raw evidence,
// recomputed fail-closed here, never a caller-asserted
// bool): submit/done 0, fence label seen, exactly 4096
// pixels checked, mismatches=0 and descriptor table below
// 4 GiB qualify the descriptor; submitted_from_hook with
// the label also proves hook submit. Returns the blocker
// mask after the report. A failed report clears nothing
// and latches nothing: the bits stay named in the plan.
uint32_t pne_nr_runtime_gpu_enhance_selftest_report(
    int32_t submit_result, int32_t done_result, int label_seen,
    uint32_t pixels_checked, uint32_t mismatches,
    uint64_t descriptor_table_addr, int submitted_from_hook);
// Display-surface dispatch staging: the self-test path
// pointed at a captured display buffer. Requires the plan
// ready (zero blockers: same-load fence + descriptor +
// hook-submit evidence, overlay on, qualified surface),
// effects enabled with a non-zero param set, and a display
// address whose raw surface fits the 44-bit V# base.
// Descriptor is the same raw uint32 V# the self-test
// qualified, over pitch x padded-height bytes; user-data
// carries the menu params (or preset) and raw pixel count;
// groups cover the raw surface. Staging only: submit
// ordering vs scanout is gated in gpu_display_enhance.h
// and the caller owns the DCB encode/submit. On failure
// *out is untouched and *blocker (if non-NULL) names why.
typedef struct PneNrGpuEnhanceDisplay {
  uint32_t descriptor[4];      // V# over raw display bytes
  uint32_t user_data_dcb[10];  // SET_SH_REG USER_DATA_2..9
  uint32_t groups_x, groups_y; // cover raw pixel_count
  uint32_t pixel_count;        // pitch x padded height
  uint64_t surface_bytes;
  int ten_bit;
} PneNrGpuEnhanceDisplay;
int pne_nr_runtime_gpu_enhance_display_prepare(
    uint64_t table_addr, uint64_t display_addr,
    int32_t pixel_format, int32_t tiling_mode, uint32_t width,
    uint32_t height, uint32_t pitch,
    PneNrGpuEnhanceDisplay* out, const char** blocker);

// Flip pacing recorded from on_flip metadata (observe-only
// stage-8 evidence). valid=0 until >=120 flips with sane
// intervals are recorded.
typedef struct PneNrPacing {
  int valid;
  uint32_t sample_count;
  uint32_t frame_time_p50_us;
  uint32_t frame_time_p95_us;
  uint32_t frame_time_max_us;
  uint32_t distinct_buffers;
  int repeated_buffer_seen;
} PneNrPacing;
PneNrPacing pne_nr_runtime_pacing(void);

// Fence-measured calibration samples from the device. Apply
// qualifies them (>=8, spread <=4x) and only then sets the
// scheduler cost + tile budget for the given frame budget;
// unqualified keeps cost zero (plain flip). Returns qualified.
void pne_nr_runtime_add_calibration_sample(uint32_t budget_units,
                                           uint32_t elapsed_us);
int pne_nr_runtime_apply_calibration(uint32_t frame_time_p95_us,
                                     uint32_t reserve_us);

// Per-title config menu state behind the bridge. Action:
// 0 none, 1 up, 2 down, 3 left, 4 right, 5 confirm, 6 back.
enum PneNrMenuFlags {
  PNE_NR_MENU_FLAG_OPEN = 1,
  PNE_NR_MENU_FLAG_SAVED = 2,
  PNE_NR_MENU_FLAG_FLUSH_CACHE = 4,
  PNE_NR_MENU_FLAG_PLAIN_FLIP = 8
};
int pne_nr_runtime_menu_open(uint64_t title_key);
uint32_t pne_nr_runtime_menu_action(uint32_t action);
int pne_nr_runtime_menu_is_open(void);
// Serialize the config store (after a menu save) for the
// device layer to persist to the menu app's config path.
// Returns bytes needed incl. the NUL terminator (0 =
// invalid store); persist return-1 text bytes, never the
// NUL -- a trailing NUL in the file reads back corrupt.
uint32_t pne_nr_runtime_serialize_config(char* out,
                                         uint32_t capacity);
// Rasterize menu (when open) or FPS bubble into RGBA8 staging.
// Returns pixels written; blit into the title frame still
// needs the qualified adapter (see blit plan below).
uint32_t pne_nr_runtime_rasterize_overlay(uint64_t title_key,
                                          uint32_t frame_time_us,
                                          uint8_t* pixels,
                                          uint32_t width,
                                          uint32_t height,
                                          uint32_t stride_bytes);
// DMA blit plan for staging -> frame. Tiled/checkerboard
// frames (frame_linear=0) are rejected until stage 8
// qualifies their layout. Returns 1 and fills packets/dwords.
int pne_nr_runtime_blit_plan(uint32_t width_px, uint32_t height_px,
                             uint32_t staging_pitch_bytes,
                             uint32_t frame_pitch_bytes,
                             int frame_linear,
                             uint32_t* packets_out,
                             uint32_t* cmdbuf_dwords_out);

// Read-only flip-hook probe: metadata the hook already
// receives; GPU addresses never cross (only null counts).
// Returns 1 when the caller should log the summary (first
// valid flip, then every 600). No image write derives from it.
typedef struct PneNrFlipProbe {
  uint64_t flips, invalid_samples;
  uint32_t submit_count_min, submit_count_max;
  uint64_t dcb_total_min, dcb_total_max;
  uint64_t ccb_total_min, ccb_total_max;
  uint32_t dcb_max_bytes, ccb_max_bytes;
  uint64_t null_gpu_addr_flips, zero_size_flips, truncated_flips;
  uint32_t video_out_handle_first;
  uint64_t video_out_handle_changes;
  uint32_t display_index_max;
  uint64_t display_index_mask, repeated_display_index;
  uint32_t flip_mode_first;
  uint64_t flip_mode_changes, flip_arg_changes;
  int64_t flip_arg_first, flip_arg_last;
} PneNrFlipProbe;
int pne_nr_runtime_probe_flip(uint64_t timestamp_us,
    uint32_t submit_count, uint64_t dcb_total_bytes,
    uint32_t dcb_max_bytes, uint64_t ccb_total_bytes,
    uint32_t ccb_max_bytes, uint32_t null_gpu_addr_count,
    uint32_t zero_size_count, uint32_t video_out_handle,
    uint32_t display_buffer_index, uint32_t flip_mode,
    int64_t flip_arg, int arrays_truncated,
    PneNrFlipProbe* summary_out);

typedef struct PneNrDisplayBufferProbe {
  uint64_t registrations, invalid, failed, attribute_changes;
} PneNrDisplayBufferProbe;
int pne_nr_runtime_probe_display_buffers(int32_t handle,
    int32_t start_index, int32_t buffer_num,
    uint32_t null_address_count, int attribute_present,
    int32_t pixel_format, int32_t tiling_mode, int32_t aspect_ratio,
    uint32_t width, uint32_t height, uint32_t pitch_in_pixel,
    uint32_t option, int32_t result,
    PneNrDisplayBufferProbe* summary_out);

// Monotonic microsecond clock from the device layer (main.c
// wraps sceKernelGetProcessTimeCounter); NULL fails the
// enhance pass closed (bubble layout/draw still proceed).
typedef uint64_t (*PneNrClockUsFn)(void);
// Draw FPS bubble into a captured display buffer (first visible
// effect). Fail-closed on format/tiling/geometry. The pointwise
// enhance pass is tiling-permutation invariant, so it runs on a
// qualified surface without layout detection; only the bubble
// needs the tiled layout (base vs Neo), which must win by a
// clear margin on 3 consistent flips, then locks: scoring
// stops and the bubble draws every flip until the surface
// signature changes or the overlay is toggled back on.
// Layout scoring is throttled while unlocked (at most one
// scoring run per 15 unlocked attempts): a full score costs
// ~6ms on host, several times that on the PS4 CPU, and
// content where the layouts tie would otherwise pay it on
// every flip forever without ever locking.
// Returns bubble pixels written (0 = no bubble, including
// overlay toggled off; enhance may still have run, see diag).
// Returns 0 with DISPLAY_IDENTITY_UNPROVEN until main.c
// authorizes the write after registration + identity +
// layout + scanout-event + GPU-fence evidence in one load
// (bubble_gate.h); authorization defaults off and resets.
// event_us is the flip-event instant in the now_us clock
// (0 = unknown): diag.draw_delay_us measures event to
// draw-start, the scanout-race quantity -- a fast blit that
// starts milliseconds after the event still tears. draw_us
// covers the whole bridge-side draw on EVERY return path
// (lock wait + layout + enhance + raster + blit, and the
// early overlay-off/bad-buffer/unauthorized/unqualified/
// layout-blocked exits), not just a successful blit: the
// expensive flips are exactly the ones that used to leave
// draw_last_us stale. A partial blit returns 0 with reason
// DRAW_PARTIAL and never counts as a drawn frame.
uint32_t pne_nr_runtime_draw_bubble(void* buffer, uint64_t buffer_bytes,
    int32_t pixel_format, int32_t tiling_mode, uint32_t width,
    uint32_t height, uint32_t pitch, uint32_t frame_time_us,
    uint64_t event_us, PneNrClockUsFn now_us);
// Flip-thread draw (0.25): bubble first, decoupled from the
// menu; raster/span caches are PREBUILT off the flip thread
// (pne_nr_runtime_overlay_prebuild from the input thread) and
// this entry only blits them -- it never rasterizes, never
// builds spans and never holds the state lock during a blit
// (snapshot, unlock, blit, relock for diag). The menu is
// refused whole (never partial) when pending<2 (mitigation:
// no per-target GPU-completion proof exists yet), the cache
// is unbuilt, or the calibrated estimate cannot finish
// inside the draw budget before deadline_us (the target's
// estimated scanout instant). A measured menu blit that blows
// the budget disables the CPU menu draw for the session; the
// bubble is unaffected. pending/deadline_us come from
// GetFlipStatus + cadence in main.c; deadline 0 refuses menu.
typedef struct PneNrOverlayDrawBudget {
  int32_t pending;       // numFlipPending at the flip event
  int32_t gpu_pending;   // numGpuFlipPending (diag/mitigation)
  uint64_t deadline_us;  // target scanout estimate, 0 unknown
  uint64_t interval_us;  // cadence interval, 0 unknown
} PneNrOverlayDrawBudget;
uint32_t pne_nr_runtime_draw_overlay(
    void* buffer, uint64_t buffer_bytes, int32_t pixel_format,
    int32_t tiling_mode, uint32_t width, uint32_t height,
    uint32_t pitch, uint32_t frame_time_us, uint64_t event_us,
    PneNrClockUsFn now_us,
    const PneNrOverlayDrawBudget* budget);
// Prebuild bubble raster+writes and (menu open) menu
// raster+spans for this surface/layout off the flip thread.
// Call from the input thread at menu open/navigation and
// periodically while the overlay is on. Returns 1 when the
// bubble cache is exact for the current shown values and the
// menu cache is exact or the menu is closed; 0 when layout is
// not locked yet (flip thread scoring still owns that proof)
// or a build failed closed. Builds hold no state lock.
int pne_nr_runtime_overlay_prebuild(
    int32_t pixel_format, int32_t tiling_mode, uint32_t width,
    uint32_t height, uint32_t pitch, uint32_t frame_time_us,
    PneNrClockUsFn now_us);
int pne_nr_runtime_overlay_on(void);
// Compile-time display-write gate shared with main.c so the
// submit hook and flip thread can be true passthrough /
// absent while it is 0 (device 2026-12-09: flicker + fan
// with per-flip hook work and a flip-event thread waking
// every flip for a bubble that cannot draw). Re-enable only
// with evidenced displayed-buffer identity in the same change.
#define PNE_NR_CPU_DISPLAY_WRITE_ENABLED 0
// Runtime authorization, default off. Only main.c may set it,
// only after pne_bubble_gate_ready() in the same load and
// registration generation; toggle-off/desync/unload clear it.
void pne_nr_runtime_set_bubble_write_authorized(int authorized);
// Report that a display buffer reached scanout, clearing
// its redraw mark (the title re-renders it after display,
// so the next queueing must redraw menu/bubble into it).
void pne_nr_runtime_overlay_buffer_displayed(void* buffer);
int pne_nr_runtime_display_write_enabled(void);
// Build identity logged at plugin_load and on every toggle
// edge so a klog capture proves WHICH plugin binary is
// running (2026-12-09: captures kept showing pre-fix values
// -- gpu_probe resolved=0, enhance_px~4000 -- with no way to
// tell a stale ring-buffer line / stale deploy from the new
// binary). The PRX Makefile injects the git HEAD as
// PNE_BUILD_ID; host/dev builds fall back to the release tag
// below, bumped whenever behavior changes.
const char* pne_nr_runtime_build_id(void);
// Coherent bubble target: index (relative to start_index) of
// the buffer a flip event just put on scanout, or -1 when the
// rotation/index is not qualified (fail-closed: draw
// nothing). Drawing from the flip-event thread into the
// just-displayed buffer during vblank mirrors the evidenced
// GoldHEN overlay plugin; drawing in the submit hook into
// the previously flipped buffer races active scanout and
// tears (device artifact 2026-12-09).
int32_t pne_nr_runtime_bubble_target_index(int32_t start_index,
    int32_t buffer_num, int32_t flipped_index);
// Image-enhance stats. The CPU write pass is DISABLED until
// the GPU dispatch proves: device 2026-12-09 showed both
// failure modes -- whole-frame coverage blocked the flip
// hook into slow-motion, and the budgeted rotating slice
// (~4500 px/flip at 4K) is a visibly running artifact.
// Stats therefore stay zero (enhance_px=0 in klog) while
// the bubble keeps drawing. Formula/params live on in
// display_overlay + the GPU plan above.
typedef struct PneNrEnhanceStats {
  uint32_t last_pixels;
  uint32_t budget_pixels;
  uint64_t total_pixels;
  uint32_t frames;
  uint32_t last_pass_us;
  uint32_t cap_us;
  uint64_t cursor;  // rotating raw-scan start of next pass
} PneNrEnhanceStats;
PneNrEnhanceStats pne_nr_runtime_enhance_stats(void);
// Why the last draw attempt did/did not draw, for klog
// diagnosis on device (no silent gate).
enum PneNrOverlayReason {
  PNE_NR_REASON_DRAWN = 0,
  PNE_NR_REASON_OVERLAY_OFF = 1,
  PNE_NR_REASON_BAD_BUFFER = 2,
  PNE_NR_REASON_SURFACE_UNQUALIFIED = 3,
  PNE_NR_REASON_LAYOUT_AMBIGUOUS = 4,  // margin too small
  PNE_NR_REASON_LAYOUT_STREAK = 5,     // streak < lock count
  PNE_NR_REASON_RASTER_FAILED = 6,
  PNE_NR_REASON_DRAW_WROTE_NOTHING = 7,
  // Displayed-buffer identity unproven (flip event carries
  // no evidenced index; FIFO pairing is an assumption):
  // CPU display write gated off, image untouched.
  PNE_NR_REASON_DISPLAY_IDENTITY_UNPROVEN = 8,
  // Blit stopped mid-bubble (truncated buffer / unpackable
  // pixel): some pixels landed but the bubble is incomplete,
  // so the attempt is a failure (returns 0, drawn_frames not
  // incremented); written_last keeps the partial count.
  PNE_NR_REASON_DRAW_PARTIAL = 9
};
// Layout winner values in the diagnosis below.
enum PneNrLayoutWinner {
  PNE_NR_LAYOUT_NONE = -1,
  PNE_NR_LAYOUT_BASE = 0,
  PNE_NR_LAYOUT_NEO = 1
};
typedef struct PneNrOverlayDiag {
  uint32_t reason;
  int overlay_on;
  int menu_open;
  uint64_t score_base;
  uint64_t score_neo;
  int layout_winner;  // PneNrLayoutWinner
  uint32_t layout_streak;
  int layout_locked;
  uint32_t enhance_last_pixels;
  uint32_t enhance_last_us;
  uint32_t enhance_budget_pixels;
  uint64_t enhance_cursor;
  uint32_t written_last;
  uint64_t attempts;
  uint64_t drawn_frames;
  uint32_t draw_last_us;  // whole bridge-side draw (layout+enhance+raster+blit)
  uint32_t draw_max_us;
  uint32_t blit_cached;  // last draw used precomputed offsets
  uint64_t raster_runs;  // times fps_bubble_rasterize ran
  // Redraw-only-on-change: actual menu/bubble blits vs
  // per-buffer skips (state already in that buffer).
  uint64_t menu_redraws;
  uint64_t bubble_redraws;
  uint64_t redraw_skips;
  uint64_t layout_scores;  // layout-scoring runs (throttled while unlocked)
  uint32_t draw_delay_last_us;  // flip-event instant to draw start
  uint32_t draw_delay_max_us;
  // Geometry of the last validated bubble draw, so the
  // bubble_drawn klog line proves which diameter actually
  // reached the screen (round-but-illegible at d=77/2160p
  // on build 77532b8 vs the readable default d=155/2160p).
  // 0 until a draw validates its geometry.
  uint32_t bubble_diameter_px;
  uint32_t bubble_frame_height_px;
  // 0.25 split timing/accounting: bubble vs menu, prebuild
  // raster/build (off flip thread) vs flip-thread blit, and
  // every refusal counted by name class. menu_cpu_disabled is
  // the session latch after a blown measured menu budget.
  uint32_t bubble_us;
  uint32_t menu_us;
  uint32_t raster_us;
  uint32_t build_us;
  uint32_t blit_us;
  uint32_t bubble_written_last;
  uint32_t menu_written_last;
  uint32_t menu_est_us;
  uint64_t menu_skips_budget;
  uint64_t menu_skips_pending;
  uint64_t menu_skips_cache;
  uint64_t bubble_skips;
  uint64_t prebuild_runs;
  int menu_cpu_disabled;
  const char* menu_blocker;
  const char* bubble_blocker;
} PneNrOverlayDiag;
PneNrOverlayDiag pne_nr_runtime_overlay_diag(void);

// --- FG synthesis wiring (fg_synthesis_gate.h) ---
//
// The own-flip attempt in main.c calls this before touching
// the generated surface. Default OFF: without the separate
// fg_synthesis opt-in the result is
// fg_synthesis_opt_in_missing, no pixel is read and the
// generated surface is untouched, so the existing raw-copy
// own-flip proof path is unchanged. With the opt-in on, the
// gate (fg_synthesis_gate.h) and then the host executor
// (frame_generator_executor_execute ->
// a2r10_synthesize_blocks) re-validate every proof; any
// missing proof leaves the surface untouched and main.c
// aborts the attempt instead of presenting a raw copy as
// generated. Synthesized content is written only into the
// owned generated surface. may_present_generated is
// propagated from the executor verdict: 1 only in substitute
// mode with complete evidence (opt-in, executed stage-1
// substitution proof, coherent pair, qualified surface,
// pacing, fallback) and a successful synthesis; midpoint
// mode and every blocked input keep it 0, and pending==0
// at the midpoint submit instant remains the planner's
// requirement, not this seam's to relax. In substitute mode
// the pair is the one-frame-delayed pipeline pair
// gen(N-2,N-1) for submit N (fg_pipeline.h):
// previous_present_us/current pair timestamps are N-2/N-1,
// generated_present_us is the substituted slot, and
// current_present_us is the real N half an interval later.
// synthesis_cost_us must be a
// console-measured cost (0 = uncalibrated, fail closed);
// measured_synthesis_us reports the actual run time via the
// caller's clock (0 when synthesis did not run or no clock),
// which is the calibration evidence a future device run
// feeds back -- never a host number.
typedef struct PneNrFgSynthesisInput {
  const void* previous;   // previous real frame pixels
  const void* current;    // current real frame pixels
  void* generated;        // owned generated surface pixels
  int32_t pixel_format;
  int32_t tiling_mode;    // synthesis requires 1 (linear)
  uint32_t width;
  uint32_t height;
  uint32_t pitch;         // pixels, >= width
  int32_t previous_index;
  int32_t current_index;
  int32_t generated_index;  // outside the game range
  int32_t game_start;  // absolute first game index
  uint32_t registered_count;  // game buffers in the range
  uint64_t generation;    // registration generation
  uint64_t previous_sequence;
  uint64_t current_sequence;  // must be previous + 1
  uint64_t previous_present_us;
  uint64_t generated_present_us;  // midpoint instant
  uint64_t current_present_us;
  uint64_t now_us;
  uint64_t submit_by_us;  // synthesis must finish by here
  uint64_t interval_us;
  uint32_t cadence_intervals;
  uint64_t cadence_jitter_us;
  uint64_t synthesis_cost_us;  // console-measured; 0 unknown
  int opt_in;
  int generated_owned;
  int pixels_coherent;
  int identity_proven;
  int layout_proven;
  int layout_neo;  // proven layout: 1 = Neo, 0 = base
  int decision_authorized;
  int own_flip_proven;
  int pacing_proven;
  int fallback_proven;
  int mode_substitute;  // 0 midpoint, 1 substitute-next-flip
  int substitute_opt_in;
  int substitute_executed_proven;
  int substitute_real_flip_after_proven;
  int32_t substituted_real_index;  // stage-1 proof real index
  PneNrClockUsFn clock_us;  // may be NULL
} PneNrFgSynthesisInput;
typedef struct PneNrFgSynthesisResult {
  int synthesized;          // generated surface holds FG frame
  int may_present_generated;  // substitute + complete proof only
  const char* blocker;      // "none" only when synthesized
  uint32_t presentation_blockers;  // FrameGenPresentationBlocker
  uint32_t blocks_total;
  uint32_t blocks_matched;
  uint32_t blocks_fallback;
  uint64_t measured_synthesis_us;
} PneNrFgSynthesisResult;
PneNrFgSynthesisResult pne_nr_runtime_fg_synthesize(
    const PneNrFgSynthesisInput* input);

// No-present synthesis-cost calibration (fg_synthesis_gate.h):
// runs the real 500/500 block synthesis once over the supplied
// pair into the owned surface and discards the content. It
// never arms or presents anything and may_present_generated
// is always 0; the only product is measured_us, the console
// cost evidence the synthesis gate requires (which synthesis
// itself could never produce while the gate blocked it for
// being unmeasured). Caller enforces one shot per load and
// overwrites the surface before any arm.
typedef struct PneNrFgCalibrationInput {
  const void* previous;
  const void* current;
  void* generated;  // owned surface; content discarded
  int32_t pixel_format;
  int32_t tiling_mode;  // 0 tiled (de-tile path), 1 linear
  int layout_proven;    // required for tiled calibration
  int layout_neo;
  uint32_t width;
  uint32_t height;
  uint32_t pitch;  // pixels, >= width
  int substitute_opt_in;
  int synthesis_opt_in;
  int stage1_proven;  // executed raw-copy proof closed
  int already_calibrated;
  PneNrClockUsFn clock_us;  // required: no clock, no cost
} PneNrFgCalibrationInput;
typedef struct PneNrFgCalibrationResult {
  int calibrated;             // synthesis ran and was timed
  int may_present_generated;  // always 0
  const char* blocker;        // "none" only when calibrated
  uint32_t blocks_total;
  uint32_t blocks_matched;
  uint32_t blocks_fallback;
  uint64_t measured_us;  // 0 unless calibrated
} PneNrFgCalibrationResult;
PneNrFgCalibrationResult pne_nr_runtime_fg_calibrate_cost(
    const PneNrFgCalibrationInput* input);

#ifdef __cplusplus
}
#endif
