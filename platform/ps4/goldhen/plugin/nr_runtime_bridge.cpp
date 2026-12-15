// Bridge implementation: owns the host-contract state the PRX
// carries. No allocation, no exceptions/RTTI (PRX flags), no
// device calls. See nr_runtime_bridge.h for the contract.
#include "nr_runtime_bridge.h"

#include <cstdlib>
#include <cstring>
#include <pthread.h>

#include "display_buffer_probe.h"
#include "display_overlay.h"
#include "dlszika_own_neural.h"
#include "flip_pacing_calibration.h"
#include "flip_probe.h"
#include "fg_synthesis_gate.h"
#include "fps_bubble_raster.h"
#include "frame_generator_executor.h"
#include "framebuffer_adapter.h"
#include "gnm_cs_backend.h"
#include "gnm_enhance_dispatch.h"
#include "gnm_device_layer.h"
#include "gnm_gpu_probe.h"
#include "gnm_submit_gate.h"
#include "neural_toggle.h"
#include "overlay_budget.h"
#include "plugin_runtime_contract.h"
#include "render_config_menu.h"
#include "shader_binaries.h"

namespace {

using namespace pne::gcn8;

constexpr std::uint32_t kMaxShaders = 32;
constexpr std::uint32_t kFlipRing = 512;
// Enhance pass limits (device slow-motion evidence 2026-12-09:
// 1044480 px/flip in the flip hook). Hard cap per flip in
// measured microseconds; budget starts tiny and is resized
// from measured pass time, at most doubling per flip.
constexpr std::uint32_t kEnhanceCapUs = 1500;
// CPU enhance write DISABLED until the GPU path proves:
// device 2026-12-09, rotating cursor at ~4500 px/flip on an
// 8.3M px surface is a visibly running enhanced slice
// (artifact across the screen and over the bubble), and no
// CPU budget fixes that -- covering the frame per flip is
// the slow-motion failure. Bubble still draws; stats stay
// zero so klog shows enhance_px=0. Re-enable only behind a
// proven GPU dispatch, never as a partial CPU slice.
constexpr bool kCpuEnhanceWriteEnabled = false;
// CPU display-buffer write DISABLED until the displayed
// buffer's identity is proven on device: the flip event
// carries no evidenced buffer index in this repo, so FIFO
// pairing is an assumption, not proof. Device 2026-12-09
// (builds 1ed5e57 and c8e477d): bubble invisible while the
// image flickered/darkened -- CPU glass writes landing in a
// buffer that was not the displayed one (or after scanout
// passed). No setter exists yet: re-enable only behind an
// evidenced identity source (event payload / flip status)
// or an ordered GPU DCB, never by flipping this alone
// without that proof in the same change.
constexpr bool kCpuDisplayWriteDefaultEnabled =
    PNE_NR_CPU_DISPLAY_WRITE_ENABLED != 0;
constexpr std::uint64_t kEnhanceInitialPx = 16384;
constexpr std::uint64_t kEnhanceMinPx = 1024;
constexpr std::uint32_t kLayoutStreakToLock = 3;
// Layout winner must beat the loser by >1.5%:
// win * 200 <= lose * 197.
constexpr std::uint64_t kLayoutMarginWinScale = 200;
constexpr std::uint64_t kLayoutMarginLoseScale = 197;
// Layout scoring throttle while unlocked: display_layout_score
// runs ~37k samples x 3 offset computations per mode (~222k
// offset computations, ~6ms on host, several times that on
// the PS4 CPU) and decide_layout ran it on EVERY flip until
// the layout locked. On content where the two layouts tie
// (uniform / white-noise frames score ~0.2% apart, far under
// the 1.5% margin) it never locked, so every flip burned
// ~6ms+ in the flip-event thread -- inside the same vblank
// race window as the bubble write -- and the bubble never
// drew. The layout depends only on surface+GPU, not on frame
// content, so re-sampling the same surface every flip adds
// no information: score at most once per 15 unlocked draw
// attempts (~0.25s at 60fps; lock still needs 3 consistent
// scored wins, so first draw lands within ~0.75s of toggle).
// Non-scored attempts defer the bubble with reason
// LAYOUT_STREAK and leave the streak untouched (paused,
// same as an ambiguous frame since the 2d26ce1 re-audit).
constexpr std::uint64_t kLayoutScoreEvery = 15;
// Menu-open fast path (device 2026-12-13, 0.21: the menu
// "took long to appear"): Up+X opens the menu on the same
// edge that starts a fresh overlay session, so the first
// menu draw waited out the throttle -- scores on attempts
// 1/16/31, first draw ~0.5 s at 60 fps, ~1 s at 30 fps.
// While the menu is open the user is explicitly waiting on
// it and pad input is suppressed, so score every flip until
// the layout locks -- but cap the fast scores per session:
// on tying content the layout never locks, and uncapped
// per-flip scoring is the exact burn the throttle exists to
// stop. Past the cap the 1-in-15 throttle resumes.
constexpr std::uint32_t kMenuLayoutFastScores = 6;
// Universal/Default title key: kUniversalTitleKey in
// render_config_menu.h (shared with the tray app tabs).
// Overlay staging geometry; heights above this are rejected
// before drawing (staging is sized for it).
constexpr std::uint32_t kBubbleStagingWidth = 512;
constexpr std::uint32_t kBubbleStagingHeight = 2160;
constexpr std::uint32_t kMaxOverlayHeight = kBubbleStagingHeight;
constexpr std::uint32_t kFlipProbeLogInterval = 600;
constexpr std::uint32_t kMenuActionMax = 6;  // back
// Multiplier crosses to the host store as uint8; anything
// wider is rejected instead of truncating.
constexpr std::uint32_t kMaxMultiplierInput = 255;
constexpr std::uint64_t kMicrosecondsPerSecond = 1000000ull;
// Arena/submission capacity choices for our own allocation,
// not ABI: 1M-dword command-buffer budget, one indirect
// table page per stage, 256x256 RGBA8 staging.
constexpr std::uint32_t kCmdbufCapacityDwords = 1u << 20;
constexpr std::uint64_t kTableBytesPerStage = 4096;
constexpr std::uint64_t kArenaStagingBytes = 256ull * 256 * 4;
// Arena base must be 256-byte aligned (code offset / pgmlo).
constexpr std::uint64_t kArenaBaseAlignMask = 0xffu;
// Nonzero fence sequence, so a stale label never reads done.
constexpr std::uint64_t kFenceSequence = 1;

struct BridgeState {
  PluginPreflightInput preflight{};
  NeuralToggleState toggle{};
  NeuralToggleConfig toggle_config{};
  RenderConfigStore configs{};
  RenderMenuState menu{};
  FpsCounterState fps{};
  std::uint32_t cost_per_budget_unit_us = 0;  // uncalibrated
  std::uint32_t tile_budget = 0;
  // Observe-only device preparation (prepare()).
  bool prepared = false;
  std::uint32_t parsed_shaders = 0;
  SbCsRegisters regs[kMaxShaders]{};
  ScratchAssessment scratch{};
  SubmissionPlan submission{};
  DeviceArenaLayout arena{};
  FencePlan fence{};
  std::uint64_t arena_base = 0;
  bool arena_qualified = false;
  bool fence_qualified = false;
  bool submits_allowed = false;
  bool hook_reentrancy_proven = false;
  bool flip_ordering_proven = false;
  bool queue_full_fallback_proven = false;
  SubmitFlightGuard flight_guard{};
  // Minimal GPU proof probe (one-shot, input thread).
  GpuProbeGate gpu_probe_gate{};
  bool enhance_selftest_attempted = false;
  // Same-load device evidence for the two formerly
  // structural blockers; fed only by the probe/self-test
  // reports below, reset with the bridge state.
  GpuProbeSteps gpu_probe_steps{};
  bool descriptor_qualified = false;
  bool hook_submit_proven = false;
  GpuProbeVerdict gpu_probe_verdict =
      evaluate_gpu_probe(GpuProbeSteps{});
  // Flip pacing ring (observe-only stage-8 evidence).
  FlipSample flips[kFlipRing]{};
  std::uint32_t flip_head = 0;
  std::uint32_t flip_count = 0;
  CalibrationSample calibration[kMaxCalibrationSamples]{};
  FlipProbeState flip_probe{};
  DisplayBufferState display_probe{};
  std::uint32_t calibration_count = 0;
  // Single user-intent state machine: overlay_on IS the
  // toggled intent (bubble visible); neural enabled is
  // intent && gates, derived in combo_sample/set_preflight.
  // There is no second combo tracker: edge/debounce state
  // lives only in NeuralToggleState (toggle.combo_down).
  bool overlay_on = false;
  bool bubble_write_authorized = kCpuDisplayWriteDefaultEnabled;
  int layout_winner = PNE_NR_LAYOUT_NONE;
  std::uint32_t layout_streak = 0;
  // Once the winner is consistent the layout locks and scoring
  // stops (dense scoring every flip was pure hook cost); the
  // signature guards against geometry/format changes.
  bool layout_locked = false;
  DisplaySurface locked_surface{};
  // Image-enhance CPU pass budget (pixels/flip), sized from
  // measured pass time under kEnhanceCapUs.
  std::uint64_t enhance_budget = 0;
  std::uint32_t enhance_last_pixels = 0;
  std::uint32_t enhance_last_us = 0;
  std::uint64_t enhance_total_pixels = 0;
  std::uint32_t enhance_frames = 0;
  // Rotating raw-scan cursor: device evidence 2026-12-09
  // (locked=1, drawn~2995, enhance only ~3-4k px/flip at the
  // 1500us cap) showed the fixed start=0 slice enhanced the
  // same raw band every flip -- a visible artifact with no
  // whole-image improvement. The cursor advances by the
  // pixels actually processed and wraps, so coverage rotates
  // over the whole surface across flips instead of a fixed
  // band. Honest limit: at ~3-4k px/flip a 4K surface needs
  // ~2000+ flips for one full pass and each displayed frame
  // still gets only that slice; CPU in the flip hook cannot
  // enhance 4K per frame. Whole-frame improvement needs the
  // GPU compute path, which stays gated (gnm_submit_gate:
  // arena/fence/hook-reentrancy/flip-ordering unproven, and
  // no enhance shader exists in the embedded set).
  std::uint64_t enhance_cursor = 0;
  DisplaySurface enhance_surface{};
  // Overlay draw diagnosis (klog): last gate outcome.
  std::uint32_t diag_reason = PNE_NR_REASON_OVERLAY_OFF;
  std::uint32_t diag_blit_cached = 0;  // last draw used cached offsets
  std::uint64_t diag_score_base = 0;
  std::uint64_t diag_score_neo = 0;
  // Layout-scoring runs (throttled while unlocked, see
  // kLayoutScoreEvery) and unlocked decide_layout calls, so
  // the klog proves the throttle is what it is and a
  // never-locking surface is diagnosable as scoring-bound
  // rather than draw-bound.
  std::uint64_t layout_score_calls = 0;
  // Fast (unthrottled) layout scores spent this overlay
  // session while the menu is open; see kMenuLayoutFastScores.
  std::uint32_t layout_fast_scores = 0;
  std::uint64_t diag_layout_scores = 0;
  std::uint32_t diag_draw_delay_last_us = 0;
  std::uint32_t diag_draw_delay_max_us = 0;
  std::uint32_t diag_bubble_diameter_px = 0;
  std::uint32_t diag_bubble_frame_height_px = 0;
  std::uint32_t diag_written_last = 0;
  std::uint64_t diag_attempts = 0;
  std::uint64_t diag_drawn_frames = 0;
  std::uint32_t diag_draw_last_us = 0;
  std::uint32_t diag_draw_max_us = 0;
  // Raster runs: times fps_bubble_rasterize actually ran.
  // Attempts minus this is the raster-cache hit count; on
  // device the v15 key (raw tenths) re-rasterized nearly
  // every flip, so this counter is the klog proof the
  // displayed-values key below really hits.
  std::uint64_t diag_raster_runs = 0;
  // Redraw-only-on-change proof (device 0.21: menu blit
  // 941124 px, draw_us=6.8ms every flip into every pending
  // buffer): actual menu/bubble blits vs per-buffer skips
  // where the shown state was already in that buffer.
  std::uint64_t diag_menu_redraws = 0;
  std::uint64_t diag_bubble_redraws = 0;
  std::uint64_t diag_redraw_skips = 0;
  // 0.25 split timing/accounting (overlay_budget.h): bubble
  // vs menu blit, prebuild raster/build off the flip thread,
  // refusals by class, calibrated cost models and the
  // session latch that disables the CPU menu draw after a
  // measured blown budget (bubble unaffected).
  std::uint32_t diag_bubble_us = 0;
  std::uint32_t diag_menu_us = 0;
  std::uint32_t diag_raster_us = 0;
  std::uint32_t diag_build_us = 0;
  std::uint32_t diag_blit_us = 0;
  std::uint32_t diag_bubble_written_last = 0;
  std::uint32_t diag_menu_written_last = 0;
  std::uint32_t diag_menu_est_us = 0;
  std::uint64_t diag_menu_skips_budget = 0;
  std::uint64_t diag_menu_skips_pending = 0;
  std::uint64_t diag_menu_skips_cache = 0;
  std::uint64_t diag_bubble_skips = 0;
  std::uint64_t diag_prebuild_runs = 0;
  bool menu_cpu_disabled = false;
  // Overlay session count (1-based once begun) + epoch:
  // epoch bumps on every session begin/end/reset so a draw
  // or prebuild that started in a dead session cannot apply
  // marks/latches/diag into the next one (0.26).
  std::uint32_t overlay_sessions = 0;
  std::uint64_t session_epoch = 0;
  const char* diag_menu_blocker = "menu_closed";
  const char* diag_bubble_blocker = "none";
  PneOverlayCostModel bubble_cost = pne_overlay_cost_init();
  PneOverlayCostModel menu_cost = pne_overlay_cost_init();
  // FG synthesis executor replay/metrics state
  // (frame_generator_executor.h): persists across attempts
  // within a load so the same pair cannot synthesize twice;
  // reset (plugin_load) starts it empty with the rest.
  FrameGenExecutorState fg_executor{};
  // FG de-tile scratch (logical prev/current/generated),
  // allocated once at calibration/synthesis and reused:
  // steady-state cost is de-tile+synthesis+re-tile, not the
  // one-time allocation. Freed on reset; a failed allocation
  // blocks by name, never synthesizes on tiled storage.
  std::uint32_t* fg_scratch[3] = {nullptr, nullptr, nullptr};
  std::uint64_t fg_scratch_bytes = 0;
};

BridgeState g_state{};

// Every g_state access is serialized by this mutex: the flip
// hook, flip-event thread, input thread and plugin load/unload
// all reach the bridge concurrently. pthread_mutex is the
// primitive already used in this same PRX (github_client.cpp
// g_lock, PTHREAD_MUTEX_INITIALIZER); no std::mutex/libc++
// threading surface is assumed. Internal helpers below assume
// the lock is held; only the extern "C" entries acquire it.
// The flip-hook observe-only entries (on_flip, probe_*) and
// overlay_on try-lock and fail closed when contended (e.g. a
// bubble draw in progress) instead of stalling the game's
// submit thread; dropped observations are the documented cost.
pthread_mutex_t g_state_mutex = PTHREAD_MUTEX_INITIALIZER;

// Lock-free mirror of g_state.menu.open for readers that must
// never block or fail closed on contention: the input
// thread's navigation gate and the pad detours (game threads).
// The old menu_is_open try-locked and reported "closed"
// whenever the flip thread held the state lock -- which,
// while the menu panel (up to 960x1240 px of span stores per
// flip) is drawing, is most of every frame. Each false
// "closed" reset the input thread's navigation latch, so
// D-pad presses were eaten indefinitely (device 2026-12-13,
// 0.21: buttons acted on the game, menu never navigated).
// Every menu.open mutation re-syncs this mirror under the
// state lock (sync_menu_open_mirror); readers load it
// atomically and always get the true open state.
volatile int g_menu_open_mirror = 0;  // __atomic, no <atomic> (STL threading breaks PRX)
void sync_menu_open_mirror() {
  __atomic_store_n(&g_menu_open_mirror,
                   g_state.menu.open ? 1 : 0, __ATOMIC_RELEASE);
}

struct StateLock {
  bool locked;
  explicit StateLock(bool try_only = false)
      : locked(try_only
                   ? pthread_mutex_trylock(&g_state_mutex) == 0
                   : (pthread_mutex_lock(&g_state_mutex), true)) {}
  ~StateLock() {
    if (locked) pthread_mutex_unlock(&g_state_mutex);
  }
  StateLock(const StateLock&) = delete;
  StateLock& operator=(const StateLock&) = delete;
};

// C ABI booleans cross as int; convert in exactly one place.
// Cache mutex (0.25): guards the bubble/menu raster+span
// caches only. The flip thread blits under this lock WITHOUT
// the state lock (snapshot, unlock, blit, relock for diag),
// and the input thread prebuilds under it without the state
// lock, so neither raster/span building nor the panel blend
// can stall menu navigation or the combo sampler. Lock order
// is state -> cache only in reset (plugin_load, single
// thread); no path takes cache -> state.
pthread_mutex_t g_cache_mutex = PTHREAD_MUTEX_INITIALIZER;
struct CacheLock {
  bool locked;
  // Flip thread try-locks (0.26): a cold prebuild build on
  // the input thread must never block a flip; the frame is
  // skipped as cache_busy instead. Prebuild/reset block.
  explicit CacheLock(bool try_only = false)
      : locked(try_only
                   ? pthread_mutex_trylock(&g_cache_mutex) == 0
                   : (pthread_mutex_lock(&g_cache_mutex), true)) {}
  ~CacheLock() {
    if (locked) pthread_mutex_unlock(&g_cache_mutex);
  }
  CacheLock(const CacheLock&) = delete;
  CacheLock& operator=(const CacheLock&) = delete;
};

bool from_c_bool(int value) { return value != 0; }
int to_c_bool(bool value) { return value ? 1 : 0; }
std::uint32_t flag_if(bool condition, std::uint32_t flag) {
  return condition ? flag : 0;
}

bool scratch_clear() {
  return g_state.prepared && !g_state.scratch.dispatch_blocked;
}

TitleRenderConfig title_config(std::uint64_t title_key) {
  return render_config_for_title(&g_state.configs, title_key);
}

FpsOverlay update_fps_overlay(std::uint64_t title_key,
                              std::uint32_t frame_time_us) {
  return fps_counter_update(&g_state.fps, title_config(title_key),
                            frame_time_us);
}

// Fresh overlay session (maybe a different title): requalify
// the layout and restart the enhance budget tiny.
void begin_overlay_session() {
  ++g_state.overlay_sessions;
  ++g_state.session_epoch;
  // Keep a locked layout across sessions (0.26): scoring
  // under the state lock on every Up+X was part of the
  // freeze; decide_layout revalidates the surface and only
  // rescores when geometry/format actually changed.
  if (!g_state.layout_locked) {
    g_state.layout_winner = PNE_NR_LAYOUT_NONE;
    g_state.layout_streak = 0;
  }
  g_state.layout_fast_scores = 0;
  g_state.enhance_budget = kEnhanceInitialPx;
  g_state.enhance_cursor = 0;
  // Blown-budget latch: reset only once the menu cost model
  // is calibrated (then the budget decision refuses safely).
  // Resetting it uncalibrated repeated the unbounded first
  // blit every session (0.26).
  // 0.27: latch resets every session unconditionally; a
  // blown blit must not silently disable the menu forever.
  g_state.menu_cpu_disabled = false;
}

// Observe-only pacing evidence, recorded regardless of gates.
void record_pacing_sample(std::uint64_t process_counter,
                          std::uint64_t counter_frequency_hz,
                          std::uint32_t display_buffer_index) {
  if (counter_frequency_hz == 0) return;
  FlipSample sample{};
  sample.timestamp_us =
      process_counter * kMicrosecondsPerSecond / counter_frequency_hz;
  sample.display_buffer_index = display_buffer_index;
  g_state.flips[g_state.flip_head] = sample;
  g_state.flip_head = (g_state.flip_head + 1) % kFlipRing;
  if (g_state.flip_count < kFlipRing) ++g_state.flip_count;
}

// Adapt the C clock seam to the host contract's ctx clock.
std::uint64_t clock_trampoline(void* ctx) noexcept {
  const PneNrClockUsFn fn = reinterpret_cast<PneNrClockUsFn>(ctx);
  return fn ? fn() : 0;
}

bool gates_ok() {
  return evaluate_plugin_preflight(g_state.preflight).neural_allowed;
}

// Derive neural enabled from intent + gates. Gate loss turns
// neural off but preserves intent (the bubble is independent
// of the neural gates); gates returning while intent is on
// re-enable neural without a second press. Explicit
// force_off/reset are the only paths that clear intent.
void sync_neural_to_intent() {
  g_state.toggle.enabled = g_state.overlay_on && gates_ok();
}

bool set_arena_base_locked(std::uint64_t base_addr) {
  if (!g_state.prepared || base_addr == 0 ||
      (base_addr & kArenaBaseAlignMask) != 0)
    return false;
  FencePlan fence{};
  if (build_fence_plan(base_addr + g_state.arena.fence_offset,
                       kFenceSequence, &fence) !=
      GnmDeviceError::none)
    return false;
  g_state.fence = fence;
  g_state.arena_base = base_addr;
  g_state.arena_qualified = true;
  g_state.fence_qualified = true;
  return true;
}

SubmitGateVerdict submit_verdict() {
  SubmitGateEvidence ev{};
  ev.preflight_green = gates_ok();
  ev.activation_confirmed =
      g_state.preflight.user_confirmed_activation;
  ev.scratch_clear = scratch_clear();
  ev.arena_qualified = g_state.arena_qualified;
  ev.fence_qualified = g_state.fence_qualified;
  ev.submits_allowed = g_state.submits_allowed;
  ev.hook_reentrancy_proven = g_state.hook_reentrancy_proven;
  ev.flip_ordering_proven = g_state.flip_ordering_proven;
  ev.queue_full_fallback_proven =
      g_state.queue_full_fallback_proven;
  return evaluate_submit_gate(ev, g_state.flight_guard);
}

// --- Probe summary copies (host state -> C ABI struct) ---

void fill_flip_probe_summary(const FlipProbeState& s,
                             PneNrFlipProbe* out) {
  *out = PneNrFlipProbe{};
  out->flips = s.flips;
  out->invalid_samples = s.invalid_samples;
  out->submit_count_min = s.submit_count_min;
  out->submit_count_max = s.submit_count_max;
  out->dcb_total_min = s.dcb_total_min;
  out->dcb_total_max = s.dcb_total_max;
  out->ccb_total_min = s.ccb_total_min;
  out->ccb_total_max = s.ccb_total_max;
  out->dcb_max_bytes = s.dcb_max_bytes;
  out->ccb_max_bytes = s.ccb_max_bytes;
  out->null_gpu_addr_flips = s.null_gpu_addr_flips;
  out->zero_size_flips = s.zero_size_flips;
  out->truncated_flips = s.truncated_flips;
  out->video_out_handle_first = s.video_out_handle_first;
  out->video_out_handle_changes = s.video_out_handle_changes;
  out->display_index_max = s.display_index_max;
  out->display_index_mask = s.display_index_mask;
  out->repeated_display_index = s.repeated_display_index;
  out->flip_mode_first = s.flip_mode_first;
  out->flip_mode_changes = s.flip_mode_changes;
  out->flip_arg_changes = s.flip_arg_changes;
  out->flip_arg_first = s.flip_arg_first;
  out->flip_arg_last = s.flip_arg_last;
}

void fill_display_probe_summary(const DisplayBufferState& state,
                                PneNrDisplayBufferProbe* out) {
  *out = PneNrDisplayBufferProbe{};
  out->registrations = state.registrations;
  out->invalid = state.invalid;
  out->failed = state.failed;
  out->attribute_changes = state.attribute_changes;
}

// --- Overlay draw helpers (draw_bubble orchestration) ---

struct LayoutDecision {
  bool blocked;  // bubble deferred; enhance still runs
  DisplayGpuMode gpu;
};

bool same_surface(const DisplaySurface& a, const DisplaySurface& b) {
  return a.pixel_format == b.pixel_format &&
         a.tiling_mode == b.tiling_mode && a.width == b.width &&
         a.height == b.height && a.pitch == b.pitch;
}

DisplayGpuMode gpu_for_winner(int winner) {
  return winner == PNE_NR_LAYOUT_NEO ? DisplayGpuMode::neo
                                     : DisplayGpuMode::base;
}

// Base vs Neo tiled-layout decision, scored BEFORE the
// enhance pass: the budgeted raw scan enhances only part of
// the surface and would corrupt the smoothness scores. A
// blocked layout defers only the bubble. Linear surfaces
// need no detection (offset math ignores the GPU mode).
// 0.26: scoring (~222k offset computations) never runs
// under the state lock. layout_plan_locked (lock held)
// decides locked/throttled/score-needed and reserves the
// throttle slot; the caller scores with no lock held, then
// layout_apply_score_locked (lock held, epoch revalidated
// by the caller) folds the scores into streak/lock state.
struct LayoutPlan {
  bool score = false;
  LayoutDecision decision{true, DisplayGpuMode::neo};
};
LayoutPlan layout_plan_locked(const DisplaySurface& surf) {
  if (surf.tiling_mode != 0)
    return LayoutPlan{false, LayoutDecision{false, DisplayGpuMode::neo}};
  if (g_state.layout_locked &&
      same_surface(g_state.locked_surface, surf)) {
    // Locked: no more scoring cost, bubble draws through
    // the proven layout every flip.
    return LayoutPlan{false, LayoutDecision{
        false, gpu_for_winner(g_state.layout_winner)}};
  }
  g_state.layout_locked = false;
  // Throttled scoring (see kLayoutScoreEvery): the layout
  // depends only on surface+GPU, so score at most once per
  // kLayoutScoreEvery unlocked attempts. A non-scored attempt
  // defers the bubble and pauses the streak; it must not
  // reset it. Menu open: score every flip until lock or the
  // fast-score cap (kMenuLayoutFastScores).
  const bool fast_score =
      g_state.menu.open &&
      g_state.layout_fast_scores < kMenuLayoutFastScores;
  if (!fast_score &&
      ++g_state.layout_score_calls % kLayoutScoreEvery != 1) {
    g_state.diag_reason = PNE_NR_REASON_LAYOUT_STREAK;
    return LayoutPlan{false, LayoutDecision{
        true, gpu_for_winner(g_state.layout_winner)}};
  }
  if (fast_score) ++g_state.layout_fast_scores;
  ++g_state.diag_layout_scores;
  return LayoutPlan{true, LayoutDecision{true, DisplayGpuMode::neo}};
}
LayoutDecision layout_apply_score_locked(
    const DisplaySurface& surf, std::uint64_t score_base,
    std::uint64_t score_neo) {
  g_state.diag_score_base = score_base;
  g_state.diag_score_neo = score_neo;
  constexpr std::uint64_t kInvalidScore = ~std::uint64_t{0};
  if (score_base == kInvalidScore || score_neo == kInvalidScore) {
    g_state.diag_reason = PNE_NR_REASON_LAYOUT_AMBIGUOUS;
    return LayoutDecision{true, DisplayGpuMode::neo};  // streak paused
  }
  const int winner =
      score_neo < score_base ? PNE_NR_LAYOUT_NEO : PNE_NR_LAYOUT_BASE;
  const std::uint64_t win = winner == PNE_NR_LAYOUT_NEO ? score_neo
                                                        : score_base;
  const std::uint64_t lose = winner == PNE_NR_LAYOUT_NEO ? score_base
                                                         : score_neo;
  // Fail-closed but attainable: winner must beat the loser by
  // >1.5% on 3 consistent flips; an ambiguous frame only
  // pauses the streak, only a clear opposite winner restarts
  // it. Pure noise (~0.3% separation) never locks.
  if (lose == 0 ||
      win * kLayoutMarginWinScale > lose * kLayoutMarginLoseScale) {
    g_state.diag_reason = PNE_NR_REASON_LAYOUT_AMBIGUOUS;
    return LayoutDecision{true, gpu_for_winner(winner)};
  }
  if (winner == g_state.layout_winner)
    ++g_state.layout_streak;
  else {
    g_state.layout_winner = winner;
    g_state.layout_streak = 1;
  }
  if (g_state.layout_streak >= kLayoutStreakToLock) {
    g_state.layout_locked = true;
    g_state.locked_surface = surf;
    return LayoutDecision{false, gpu_for_winner(winner)};
  }
  g_state.diag_reason = PNE_NR_REASON_LAYOUT_STREAK;
  return LayoutDecision{true, gpu_for_winner(winner)};
}

// Layout evidence for FG: locked winner for this exact
// surface, or linear identity. Caller holds the state lock
// (or is inside a locked entry below).
PneNrFgLayoutEvidence fg_layout_evidence_locked(
    const DisplaySurface& surf) {
  PneNrFgLayoutEvidence out{};
  out.winner = g_state.layout_winner;
  out.locked = g_state.layout_locked ? 1 : 0;
  if (!display_surface_qualified(surf)) return out;
  if (surf.tiling_mode == 1) {
    out.proven = 1;
    out.layout_neo = 0;
    return out;
  }
  if (g_state.layout_locked &&
      same_surface(g_state.locked_surface, surf) &&
      g_state.layout_winner != PNE_NR_LAYOUT_NONE) {
    out.proven = 1;
    out.layout_neo =
        g_state.layout_winner == PNE_NR_LAYOUT_NEO ? 1 : 0;
  }
  return out;
}

// Ensure de-tile scratch for pitch*height logical pixels.
// Caller holds the state lock. False = allocation failure
// (named blocker at the call site, surface untouched).
bool fg_scratch_ensure(std::uint64_t bytes) {
  if (!bytes) return false;
  if (g_state.fg_scratch_bytes >= bytes &&
      g_state.fg_scratch[0] && g_state.fg_scratch[1] &&
      g_state.fg_scratch[2])
    return true;
  for (int i = 0; i < 3; ++i) {
    std::free(g_state.fg_scratch[i]);
    g_state.fg_scratch[i] = nullptr;
  }
  g_state.fg_scratch_bytes = 0;
  for (int i = 0; i < 3; ++i) {
    g_state.fg_scratch[i] = static_cast<std::uint32_t*>(
        std::malloc(static_cast<std::size_t>(bytes)));
    if (!g_state.fg_scratch[i]) {
      for (int j = 0; j < 3; ++j) {
        std::free(g_state.fg_scratch[j]);
        g_state.fg_scratch[j] = nullptr;
      }
      return false;
    }
  }
  g_state.fg_scratch_bytes = bytes;
  return true;
}
void fg_scratch_free() {
  for (int i = 0; i < 3; ++i) {
    std::free(g_state.fg_scratch[i]);
    g_state.fg_scratch[i] = nullptr;
  }
  g_state.fg_scratch_bytes = 0;
}

// Real image alteration (bubble drawn after, so it is not
// enhanced): menu enhance fields, or the menu preset when
// the title has none saved. Pointwise math is invariant to
// the tiling permutation, so this must NOT be gated on
// base/Neo layout detection -- that coupling silently
// blocked both effects on device (real detailed frames
// score only ~1.05x apart, never the old 2x margin).
void run_enhance_pass(const DisplaySurface& surf,
                      std::uint8_t* buffer,
                      std::uint64_t buffer_bytes,
                      PneNrClockUsFn now_us) {
  if (!kCpuEnhanceWriteEnabled) {
    (void)surf; (void)buffer; (void)buffer_bytes; (void)now_us;
    g_state.enhance_last_pixels = 0;
    g_state.enhance_last_us = 0;
    return;
  }
  TitleRenderConfig config =
      render_config_for_title(&g_state.configs, kUniversalTitleKey);
  if (!config.effects_enabled) {
    // Master effects switch OFF (menu EFFECTS row): no
    // effect pass runs; menu/bubble are unaffected.
    g_state.enhance_last_pixels = 0;
    g_state.enhance_last_us = 0;
    return;
  }
  if (!config.veil_reduction && !config.vibrance &&
      !config.clarity && !config.deep_blacks &&
      !config.color_temperature)
    apply_image_enhance_preset(&config);
  const DisplayEnhanceParams params{config.veil_reduction,
      config.vibrance, config.clarity, config.deep_blacks,
      config.color_temperature, config.multiplier};
  const std::uint64_t full_pixels = display_surface_bytes(surf) / 4;
  if (!g_state.enhance_budget)
    g_state.enhance_budget = kEnhanceInitialPx;
  std::uint64_t budget = g_state.enhance_budget;
  if (budget > full_pixels) budget = full_pixels;
  // Rotating coverage (see enhance_cursor): restart on a
  // surface change, wrap at the end within the same flip so
  // the budget adaptation never sees a truncated tail pass.
  if (!same_surface(g_state.enhance_surface, surf)) {
    g_state.enhance_surface = surf;
    g_state.enhance_cursor = 0;
  }
  if (full_pixels && g_state.enhance_cursor >= full_pixels)
    g_state.enhance_cursor = 0;
  // Hard-capped by measured pass time; no clock = no pass
  // (fail-closed), bubble layout/draw unaffected.
  std::uint32_t elapsed_us = 0;
  std::uint32_t processed = 0;
  while (now_us && full_pixels && processed < budget &&
         elapsed_us < kEnhanceCapUs) {
    const std::uint64_t remaining = full_pixels - g_state.enhance_cursor;
    std::uint64_t segment = budget - processed;
    if (segment > remaining) segment = remaining;
    std::uint32_t segment_us = 0;
    const std::uint32_t done = display_enhance_buffer_timed(
        surf, buffer, buffer_bytes, params, g_state.enhance_cursor,
        segment, kEnhanceCapUs - elapsed_us, clock_trampoline,
        reinterpret_cast<void*>(now_us), &segment_us);
    elapsed_us += segment_us;
    processed += done;
    g_state.enhance_cursor += done;
    if (g_state.enhance_cursor >= full_pixels)
      g_state.enhance_cursor = 0;
    if (!done) break;  // cap hit or unqualified: fail-closed
  }
  g_state.enhance_last_pixels = processed;
  g_state.enhance_last_us = elapsed_us;
  g_state.enhance_total_pixels += g_state.enhance_last_pixels;
  if (g_state.enhance_last_pixels) ++g_state.enhance_frames;
  // Resize from measured cost only (never frame time, which
  // the pass itself inflates): aim the next pass at the cap,
  // shrink immediately, grow at most 2x per flip.
  std::uint64_t next_budget;
  if (!now_us) {
    next_budget = kEnhanceInitialPx;
  } else if (!g_state.enhance_last_pixels) {
    next_budget = kEnhanceMinPx;
  } else if (!elapsed_us) {
    next_budget = budget * 2;
  } else {
    next_budget = static_cast<std::uint64_t>(
                      g_state.enhance_last_pixels) *
                  kEnhanceCapUs / elapsed_us;
    if (next_budget > budget * 2) next_budget = budget * 2;
  }
  if (next_budget < kEnhanceMinPx) next_budget = kEnhanceMinPx;
  if (next_budget > full_pixels) next_budget = full_pixels;
  g_state.enhance_budget = next_budget;
}

// Cached sorted bubble writes (see display_overlay.h).
// Row-major cached offsets still took 197644 us on device
// for 4513 pixels: staging order jumps between display
// macro-tiles, so each volatile store was isolated. The
// exact opaque (offset, packed) pairs are sorted ascending
// once per raster/layout; the per-flip blit is then one
// coalescible ascending store stream, no staging/destination
// read and no blend/pack. Max bubble side: 2160px height *
// 144 permille (largest size) = 311px.
constexpr std::uint32_t kBubbleBlitMaxSide = 312;
struct BubbleBlitCache {
  bool valid = false;
  DisplaySurface surf{};
  DisplayGpuMode gpu = DisplayGpuMode::neo;
  std::uint32_t x0 = 0, y0 = 0, side = 0;
  std::uint64_t raster_generation = 0;
  std::uint32_t count = 0;
  BubbleDisplayedValues shown{};
  std::uint32_t height = 0;
  DisplayOverlayWrite writes[kBubbleBlitMaxSide *
                             kBubbleBlitMaxSide]{};
};
BubbleBlitCache g_bubble_blit_cache;  // g_cache_mutex

// Raster cache: fps_bubble_rasterize is a pure function of
// the overlay + staging size, and its inputs (FPS digits,
// temperature) change rarely, yet it ran every flip before
// the draw -- another ~300us of the scanout race on host,
// far more on the PS4 CPU. Skip clear+rasterize when the
// key matches; the staging buffer keeps the last raster.
//
// The key MUST be the values the raster actually draws
// (fps_bubble_displayed_values): the v15 key stored the raw
// tenths (fps_x10, temperature_c_x10), which the EMA jitters
// on nearly every flip while the shown digits ("60", "72C")
// do not move -- so the cache almost never hit and the
// raster ran every flip anyway. Keying on the shown integers
// is exact, not an approximation: equal displayed values
// rasterize byte-identically (see test_fps_bubble_raster).
struct BubbleRasterKey {
  BubbleDisplayedValues shown{};
  std::uint32_t height = 0;
  bool operator==(const BubbleRasterKey& o) const {
    return shown == o.shown && height == o.height;
  }
};
BubbleRasterKey g_bubble_raster_key{};
bool g_bubble_raster_valid = false;  // g_cache_mutex
// Non-transparent staging pixels in the cached raster's box:
// the exact count a complete blit must write. Computed once
// at raster time (scanning the box per flip would add the
// very pre-blit work the scanout race cannot afford), so a
// blit that stops mid-bubble is detected as partial instead
// of counting as a drawn frame.
std::uint32_t g_bubble_expected_written = 0;
std::uint64_t g_bubble_raster_generation = 0;


// In-game customization menu (Deniz, 2026-12-13: the menu
// must also appear in game on Up+X). Same left-side card as
// the menu app, rasterized into panel-sized staging and
// blitted through cached sorted spans (run-length form of
// the bubble's sorted writes) into the pending display
// buffers -- never the scanout buffer, same target rule as
// the bubble. Raster+span build runs only when the shown
// menu state changes; per flip is the span store stream.
// Panel cap matches render_menu_panel_geometry (960x1440).
// Spans/staging are static BSS, never malloc: device
// 2026-12-14 (0.23, klog35) attempts=867 drawn=0
// reason=6 (RASTER_FAILED) raster=0 -- every draw died
// before the rasterizer, and panel geometry at 3840x2160
// is host-proven, leaving the allocation as the only
// pre-raster failure: panel_px/2 spans (691200 x 24 B =
// 16.6 MB) plus 5.5 MB staging malloc'd inside the game
// process. Measured span runs for the real panel are
// <=39106 across all themes/submenus at 3840x2160 and
// 1920x1080, base and Neo (host probe; asserted in
// test_display_overlay), so 65536 cached spans keep
// >1.6x margin. The builder's capacity must hold the
// pre-merge run count (~354k), so spans are built in
// 128-row bands into a 65536-span temp and only merged
// spans are cached (display_overlay_build_spans_banded);
// an over-capacity raster still fails closed. BSS is
// mapped by the loader with the PRX, so no game-heap
// allocation can fail the menu.
constexpr std::uint32_t kMenuPanelMaxW = 960;
constexpr std::uint32_t kMenuPanelMaxH = 1440;
constexpr std::uint32_t kMenuSpanCapacity = 65536;
constexpr std::uint32_t kMenuSpanBandRows = 128;
struct MenuBlitCache {
  bool valid = false;
  DisplaySurface surf{};
  DisplayGpuMode gpu = DisplayGpuMode::neo;
  std::uint64_t state_key = 0;
  std::uint32_t span_count = 0;
  std::uint32_t pixel_count = 0;
  std::uint32_t alpha_pixels = 0;
  std::uint32_t opaque_pixels = 0;
  std::uint64_t max_end = 0;  // validated span end, O(1) check
  DisplayOverlaySpan spans[kMenuSpanCapacity];
  DisplayOverlaySpan spans_temp[kMenuSpanCapacity];
  std::uint8_t staging_px[kMenuPanelMaxW * kMenuPanelMaxH * 4];
};
MenuBlitCache g_menu_blit_cache;  // g_cache_mutex
std::uint64_t menu_state_key(const RenderMenuState& menu) noexcept {
  // FNV-1a over everything the raster shows: cursor row,
  // themes submenu state, and every row's value text (which
  // covers pending config + theme). Equal key = identical
  // raster, so the span cache is exact.
  std::uint64_t h = 14695981039346656037ull;
  auto mix = [&h](std::uint64_t v) {
    h ^= v;
    h *= 1099511628211ull;
  };
  mix(static_cast<std::uint8_t>(menu.row));
  mix(menu.tabs_enabled ? 1 : 0);
  mix(static_cast<std::uint8_t>(menu.tab));
  mix(menu.per_game_list_open ? 1 : 0);
  mix(menu.per_game_cursor);
  const std::uint32_t per_game_count =
      menu.per_game_count < kMaxTitleRenderConfigs
          ? menu.per_game_count
          : static_cast<std::uint32_t>(kMaxTitleRenderConfigs);
  mix(per_game_count);
  for (std::uint32_t i = 0; i < per_game_count; ++i)
    mix(menu.per_game_keys[i]);
  mix(menu.title_editor_open ? 1 : 0);
  mix(menu.title_editor_cursor);
  for (std::uint32_t i = 0; i < 9; ++i)
    mix(static_cast<std::uint8_t>(menu.title_editor[i]));
  mix(menu.title_key);
  mix(menu.themes_open ? 1 : 0);
  mix(menu.theme_cursor);
  mix(static_cast<std::uint8_t>(menu.saved.menu_theme));
  for (std::uint32_t r = 0;
       r < static_cast<std::uint32_t>(RenderMenuRow::count);
       ++r) {
    char value[24];
    if (render_menu_row_value_text(
            menu.pending, static_cast<RenderMenuRow>(r), value,
            sizeof(value)))
      for (std::uint32_t i = 0; value[i]; ++i)
        mix(static_cast<std::uint8_t>(value[i]));
    mix(0xff);
  }
  return h;
}

// --- 0.25 prebuild/blit split ---
// Raster + span/write building runs ONLY in prebuild (input
// thread, or the legacy inline entry used by host tests);
// the flip-thread draw only blits prebuilt caches. Device
// 0.24 proved building on the flip thread is the failure:
// one menu raster+span build+blend took 906ms, starved the
// flip thread and recycled the target ~9x mid-draw.
// Callers hold g_cache_mutex for every function below; none
// touches g_state (diag is reported through the out struct
// and applied by the caller under the state lock).
struct OverlayBuildTiming {
  std::uint32_t raster_us = 0;
  std::uint32_t build_us = 0;
  std::uint64_t raster_runs = 0;
};
std::uint32_t elapsed_us(PneNrClockUsFn now_us,
                         std::uint64_t begin) {
  if (!now_us || !begin) return 0;
  const std::uint64_t end = now_us();
  const std::uint64_t dt = end >= begin ? end - begin : 0;
  return dt > 0xffffffffull ? 0xffffffffu
                            : static_cast<std::uint32_t>(dt);
}

bool build_menu_cache(const DisplaySurface& surf,
                      DisplayGpuMode gpu,
                      const RenderMenuState& menu,
                      std::uint64_t key, PneNrClockUsFn now_us,
                      OverlayBuildTiming* timing) {
  RenderMenuPanel panel{};
  if (!render_menu_panel_geometry(surf.width, surf.height,
                                  &panel))
    return false;
  MenuBlitCache& cache = g_menu_blit_cache;
  if (cache.valid && same_surface(cache.surf, surf) &&
      cache.gpu == gpu && cache.state_key == key)
    return true;
  const std::uint32_t panel_px = panel.w * panel.h;
  cache.valid = false;
  cache.span_count = 0;
  cache.pixel_count = 0;
  cache.max_end = 0;
  if (panel.w > kMenuPanelMaxW || panel.h > kMenuPanelMaxH)
    return false;
  const std::uint64_t raster_t0 = now_us ? now_us() : 0;
  std::memset(cache.staging_px, 0, panel_px * 4);
  Rgba8Staging staging{cache.staging_px, panel.w, panel.h,
                       panel.w * 4};
  ++timing->raster_runs;
  const std::uint32_t written =
      render_menu_rasterize_panel(menu, &staging, surf.width,
                                  surf.height);
  timing->raster_us += elapsed_us(now_us, raster_t0);
  if (!written) return false;
  const std::uint64_t build_t0 = now_us ? now_us() : 0;
  const bool built = display_overlay_build_spans_banded(
      surf, gpu, staging, 0, 0, panel.w, panel.h, panel.x,
      panel.y, kMenuSpanBandRows, cache.spans_temp,
      kMenuSpanCapacity, cache.spans, kMenuSpanCapacity,
      &cache.span_count, &cache.pixel_count);
  timing->build_us += elapsed_us(now_us, build_t0);
  if (!built || cache.pixel_count != written ||
      cache.span_count == 0)
    return false;
  // Banded spans are not globally ascending in tiled
  // layout; max end is a build-time scan, still O(1)
  // per draw afterwards. Alpha/opaque split feeds the
  // calibrated budget estimate (overlay_budget.h).
  cache.max_end = 0;
  cache.alpha_pixels = 0;
  cache.opaque_pixels = 0;
  for (std::uint32_t i = 0; i < cache.span_count; ++i) {
    const std::uint64_t end =
        static_cast<std::uint64_t>(cache.spans[i].offset) +
        static_cast<std::uint64_t>(cache.spans[i].count) * 4;
    if (end > cache.max_end) cache.max_end = end;
    if (cache.spans[i].alpha == 255)
      cache.opaque_pixels += cache.spans[i].count;
    else
      cache.alpha_pixels += cache.spans[i].count;
  }
  cache.surf = surf;
  cache.gpu = gpu;
  cache.state_key = key;
  cache.valid = true;
  return true;
}

bool menu_cache_ready(const DisplaySurface& surf,
                      DisplayGpuMode gpu, std::uint64_t key) {
  const MenuBlitCache& cache = g_menu_blit_cache;
  return cache.valid && same_surface(cache.surf, surf) &&
         cache.gpu == gpu && cache.state_key == key &&
         cache.span_count != 0;
}

// Rasterize the bubble into staging and build its sorted
// opaque writes. Only the bubble's bounding rows are
// cleared/scanned. See BubbleRasterKey/BubbleBlitCache notes
// above for why the caches are exact.
FpsOverlay bubble_overlay_for_draw(std::uint32_t frame_time_us) {
  TitleRenderConfig config =
      render_config_for_title(&g_state.configs, kUniversalTitleKey);
  config.fps_counter = true;
  // Simple bubble on device (Deniz, 2026-12-12: the lens
  // bubble deformed in gameplay; "make it simple"): force
  // the solid style regardless of the saved style. Size is
  // the default index, not the smallest: at the smallest
  // size the round bubble's numbers were illegible on
  // device (2026-12-13, build 77532b8: d=77 at 2160p, font
  // scale 3). The default diameter (d=155 at 2160p,
  // ~18.6k px) is affordable now that the blit is sorted
  // paired writes into queued pending buffers, not the
  // scanout buffer. Toggle/gates are unchanged. Temperature
  // stays unknown (no qualified sensor path in this repo):
  // temperature_known=false, the raster draws "--".
  config.bubble_style = BubbleStyle::simple;
  config.bubble_size_index = kBubbleSizeDefaultIndex;
  return fps_counter_update(&g_state.fps, config, frame_time_us);
}

bool build_bubble_cache(const DisplaySurface& surf,
                        DisplayGpuMode gpu,
                        std::uint32_t height,
                        const FpsOverlay& overlay,
                        PneNrClockUsFn now_us,
                        OverlayBuildTiming* timing) {
  const std::uint32_t margin =
      height * overlay.margin_permille / 1000;
  std::uint32_t d = height * overlay.diameter_permille / 1000;
  if (d < 8) d = 8;
  if (d > kBubbleBlitMaxSide ||
      margin + d > kBubbleStagingWidth || margin + d > height)
    return false;
  static std::uint8_t staging_px[kBubbleStagingWidth *
                                 kBubbleStagingHeight * 4];
  const BubbleRasterKey rkey{fps_bubble_displayed_values(overlay),
                             height};
  if (!g_bubble_raster_valid || !(g_bubble_raster_key == rkey)) {
    const std::uint64_t raster_t0 = now_us ? now_us() : 0;
    for (std::uint32_t row = 0; row < d; ++row)
      std::memset(staging_px +
                      ((margin + row) * kBubbleStagingWidth +
                       margin) * 4,
                  0, d * 4);
    Rgba8Staging fresh{staging_px, kBubbleStagingWidth, height,
                       kBubbleStagingWidth * 4};
    ++timing->raster_runs;
    if (!fps_bubble_rasterize(overlay, &fresh)) {
      g_bubble_raster_valid = false;
      g_bubble_expected_written = 0;
      timing->raster_us += elapsed_us(now_us, raster_t0);
      return false;
    }
    std::uint32_t expected = 0;
    for (std::uint32_t row = 0; row < d; ++row)
      for (std::uint32_t col = 0; col < d; ++col)
        if (staging_px[((margin + row) * kBubbleStagingWidth +
                        margin + col) * 4 + 3] != 0)
          ++expected;
    g_bubble_expected_written = expected;
    ++g_bubble_raster_generation;
    g_bubble_raster_key = rkey;
    g_bubble_raster_valid = true;
    timing->raster_us += elapsed_us(now_us, raster_t0);
  }
  Rgba8Staging staging{staging_px, kBubbleStagingWidth, height,
                       kBubbleStagingWidth * 4};
  // Bubble lives in the top-right corner (Deniz spec
  // 2026-12-13); staging keeps it at (margin,margin) and
  // the sorted writes carry the display origin.
  const std::uint32_t bubble_display_x =
      surf.width > margin + d ? surf.width - margin - d : 0;
  BubbleBlitCache& cache = g_bubble_blit_cache;
  if (!cache.valid || !same_surface(cache.surf, surf) ||
      cache.gpu != gpu || cache.x0 != bubble_display_x ||
      cache.y0 != margin || cache.side != d ||
      cache.raster_generation != g_bubble_raster_generation) {
    const std::uint64_t build_t0 = now_us ? now_us() : 0;
    cache.valid = false;
    cache.count = 0;
    const bool built = display_overlay_build_sorted_writes(
        surf, gpu, staging, margin, margin, d, d,
        bubble_display_x, margin, cache.writes,
        kBubbleBlitMaxSide * kBubbleBlitMaxSide, &cache.count);
    timing->build_us += elapsed_us(now_us, build_t0);
    if (!built || cache.count != g_bubble_expected_written)
      return false;
    cache.surf = surf;
    cache.gpu = gpu;
    cache.x0 = bubble_display_x;
    cache.y0 = margin;
    cache.side = d;
    cache.raster_generation = g_bubble_raster_generation;
    cache.shown = rkey.shown;
    cache.height = height;
    cache.valid = true;
  }
  return true;
}

// Bubble cache usable for this surface/geometry. Exact shown
// values are preferred, but a same-geometry cache with the
// previous FPS digits still draws (digits lag one prebuild
// cycle) instead of flickering the bubble out for a frame
// whenever the shown FPS changes between prebuilds.
bool bubble_cache_ready(const DisplaySurface& surf,
                        DisplayGpuMode gpu, std::uint32_t height,
                        const BubbleDisplayedValues& shown) {
  const BubbleBlitCache& cache = g_bubble_blit_cache;
  if (!cache.valid || !same_surface(cache.surf, surf) ||
      cache.gpu != gpu || cache.height != height ||
      cache.count == 0)
    return false;
  const std::uint32_t margin =
      height * shown.margin_permille / 1000;
  std::uint32_t d = height * shown.diameter_permille / 1000;
  if (d < 8) d = 8;
  const std::uint32_t bubble_display_x =
      surf.width > margin + d ? surf.width - margin - d : 0;
  return cache.x0 == bubble_display_x && cache.y0 == margin &&
         cache.side == d;
}

// Per-buffer redraw marks: what shown state each display
// buffer already carries. Device 0.21 redrew the whole
// menu into every pending buffer on every flip, although a
// queued buffer cannot be re-rendered by the title until it
// has been displayed -- so the same menu state in the same
// buffer never needs a second blit, and an FPS-digit change
// needs only the bubble, not the menu. A mark is cleared
// when main.c reports the buffer reached scanout
// (pne_nr_runtime_overlay_buffer_displayed): after display
// the title re-renders it, so the next queueing redraws.
// Menu (left) and bubble (top-right, Deniz spec) draw
// together, bubble FIRST and decoupled (0.25): a menu
// refusal/failure never skips the bubble.
struct OverlayBufferMark {
  void* buffer = nullptr;
  DisplaySurface surf{};
  DisplayGpuMode gpu = DisplayGpuMode::neo;
  bool menu_valid = false;
  std::uint64_t menu_key = 0;
  std::uint32_t menu_pixels = 0;
  bool bubble_valid = false;
  BubbleDisplayedValues bubble_shown{};
  std::uint32_t bubble_height = 0;
  std::uint32_t bubble_pixels = 0;
};
OverlayBufferMark g_overlay_marks[16];  // state lock
void clear_overlay_marks() {
  for (auto& m : g_overlay_marks) m = OverlayBufferMark{};
}
OverlayBufferMark* overlay_mark_for(void* buffer) {
  OverlayBufferMark* free_slot = nullptr;
  for (auto& m : g_overlay_marks) {
    if (m.buffer == buffer) return &m;
    if (!m.buffer && !free_slot) free_slot = &m;
  }
  if (free_slot) free_slot->buffer = buffer;
  return free_slot;  // null: table full, redraw every time
}

// Snapshot taken under the state lock; the blit runs from it
// without the state lock (cache lock only).
struct OverlayDrawSnapshot {
  DisplaySurface surf{};
  DisplayGpuMode gpu = DisplayGpuMode::neo;
  std::uint8_t* buffer = nullptr;
  std::uint64_t buffer_bytes = 0;
  std::uint32_t height = 0;
  FpsOverlay overlay{};
  BubbleDisplayedValues shown{};
  bool menu_open = false;
  RenderMenuState menu{};
  std::uint64_t menu_key = 0;
  bool mark_found = false;
  OverlayBufferMark mark{};
  bool force = false;
  bool menu_cpu_disabled = false;
  std::uint32_t session = 0;
  std::uint64_t epoch = 0;
  PneOverlayCostModel bubble_cost = pne_overlay_cost_init();
  PneOverlayCostModel menu_cost = pne_overlay_cost_init();
  std::uint32_t frame_interval_us = 0;  // measured pacing
};
struct OverlayDrawResult {
  std::uint32_t bubble_written = 0;
  std::uint32_t menu_written = 0;
  std::uint32_t bubble_us = 0;
  std::uint32_t menu_us = 0;
  std::uint32_t menu_est_us = 0;
  bool bubble_blitted = false;
  bool menu_blitted = false;
  bool bubble_mark_skip = false;
  bool menu_mark_skip = false;
  bool bubble_failed = false;
  bool menu_failed = false;
  bool menu_budget_blown = false;
  bool menu_slice_blitted = false;
  std::uint32_t menu_slice_written = 0;
  std::uint32_t menu_slice_us = 0;
  std::uint32_t menu_slice_alpha_px = 0;
  std::uint32_t menu_slice_opaque_px = 0;
  std::uint32_t menu_slice_spans = 0;
  bool cache_busy = false;
  BubbleDisplayedValues bubble_shown_drawn{};
  std::uint32_t menu_alpha_px = 0;
  std::uint32_t menu_opaque_px = 0;
  std::uint32_t menu_spans = 0;
  const char* bubble_blocker = "none";
  const char* menu_blocker = "menu_closed";
  OverlayBuildTiming build{};
};

// Blit phase: cache lock held by caller, NO state lock.
// Bubble first; menu decision after the bubble so its
// deadline estimate starts from the real post-bubble time.
OverlayDrawResult blit_overlay_snapshot(
    const OverlayDrawSnapshot& snap, bool build_inline,
    const PneNrOverlayDrawBudget& budget, PneNrClockUsFn now_us) {
  OverlayDrawResult r;
  const bool menu_needed =
      snap.menu_open &&
      (snap.force || !snap.mark_found || !snap.mark.menu_valid ||
       snap.mark.menu_key != snap.menu_key);
  const bool bubble_needed =
      snap.force || !snap.mark_found || !snap.mark.bubble_valid ||
      !(snap.mark.bubble_shown == snap.shown) ||
      snap.mark.bubble_height != snap.height;
  {
    // 0.27 fail-visible fallback: build exact caches inline
    // on a miss, flip thread included. Measured device cost
    // is raster ~1.2ms + span build ~5.9ms once per state
    // change (0.26 klog), not the 906ms RMW blend of 0.24.
    // Depending solely on the input-thread prebuild meant
    // cache_unbuilt could zero drawing indefinitely; now a
    // miss self-heals in the same flip. A failed build is
    // retried at most once per second per key so a broken
    // raster cannot burn every flip.
    static std::uint64_t last_fail_key = 0;
    static std::uint64_t last_fail_us = 0;
    const std::uint64_t now = now_us ? now_us() : 0;
    const bool retry_ok = !now || !last_fail_us ||
        snap.menu_key != last_fail_key ||
        now - last_fail_us >= 1000000ull;
    bool ok = true;
    // build_* short-circuit internally on an exact cache;
    // calling them whenever needed keeps digit/state
    // changes rebuilding (geometry-only ready is not exact).
    if (bubble_needed)
      ok = build_bubble_cache(snap.surf, snap.gpu, snap.height,
                              snap.overlay, now_us, &r.build) && ok;
    if (menu_needed && retry_ok)  // degrade-never-disable
      ok = build_menu_cache(snap.surf, snap.gpu, snap.menu,
                            snap.menu_key, now_us, &r.build) && ok;
    if (!ok && now) {
      last_fail_key = snap.menu_key;
      last_fail_us = now;
    }
    (void)build_inline;
  }
  const bool bubble_ready =
      bubble_cache_ready(snap.surf, snap.gpu, snap.height,
                         snap.shown);
  const bool menu_ready =
      menu_cache_ready(snap.surf, snap.gpu, snap.menu_key);
  PneOverlayDrawInput in{};
  in.menu_open = snap.menu_open ? 1 : 0;
  in.bubble_cache_ready = bubble_ready ? 1 : 0;
  in.menu_cache_ready = menu_ready ? 1 : 0;
  in.menu_cpu_disabled = snap.menu_cpu_disabled ? 1 : 0;
  in.pending = budget.pending;
  in.now_us = now_us ? now_us() : 0;
  in.deadline_us = budget.deadline_us;
  in.bubble_opaque_px =
      bubble_ready ? g_bubble_blit_cache.count : 0;
  in.bubble_spans = bubble_ready ? g_bubble_blit_cache.count : 0;
  in.menu_alpha_px = menu_ready ? g_menu_blit_cache.alpha_pixels
                                : 0;
  in.menu_opaque_px =
      menu_ready ? g_menu_blit_cache.opaque_pixels : 0;
  in.menu_spans = menu_ready ? g_menu_blit_cache.span_count : 0;
  in.bubble_cost = &snap.bubble_cost;
  in.menu_cost = &snap.menu_cost;
  in.session = snap.session;
  in.frame_interval_us = snap.frame_interval_us;
  PneOverlayDrawDecision decision = pne_overlay_decide(&in);
  r.menu_est_us =
      decision.menu_est_us > 0xffffffffull
          ? 0xffffffffu
          : static_cast<std::uint32_t>(decision.menu_est_us);
  r.bubble_blocker = decision.bubble_blocker;
  r.menu_blocker = decision.menu_blocker;
  // Bubble first, own budget: menu state cannot skip it.
  if (!bubble_needed) {
    r.bubble_mark_skip = true;
    r.bubble_written = snap.mark.bubble_pixels;
    r.bubble_shown_drawn = snap.mark.bubble_shown;
    r.bubble_blocker = "none";
  } else if (decision.draw_bubble) {
    const std::uint64_t t0 = now_us ? now_us() : 0;
    const std::uint32_t w = display_overlay_draw_sorted_writes(
        snap.surf, snap.buffer, snap.buffer_bytes,
        g_bubble_blit_cache.writes, g_bubble_blit_cache.count);
    r.bubble_us = elapsed_us(now_us, t0);
    if (!w || w != g_bubble_blit_cache.count) {
      r.bubble_failed = true;
      r.bubble_blocker = "bubble_blit_failed";
    } else {
      r.bubble_blitted = true;
      r.bubble_written = w;
      r.bubble_shown_drawn = g_bubble_blit_cache.shown;
    }
  }
  // Menu second: re-decide with real post-bubble time
  // (0.26). The pre-bubble decision must not authorize a
  // menu blit whose deadline the bubble already consumed.
  in.now_us = now_us ? now_us() : in.now_us;
  decision = pne_overlay_decide(&in);
  r.menu_est_us =
      decision.menu_est_us > 0xffffffffull
          ? 0xffffffffu
          : static_cast<std::uint32_t>(decision.menu_est_us);
  r.menu_blocker = decision.menu_blocker;
  if (snap.menu_open && !menu_needed) {
    r.menu_mark_skip = true;
    r.menu_written = snap.mark.menu_pixels;
    r.menu_blocker = "none";
  } else if (decision.draw_menu_slice) {
    // Calibration band slice: first spans (banded build
    // order = top bands) up to the pixel cap. Measured by
    // the caller into the cost model; never marked drawn.
    if (g_menu_blit_cache.max_end > snap.buffer_bytes) {
      r.menu_failed = true;
      r.menu_blocker = "menu_buffer_too_small";
    } else {
      std::uint32_t slice_spans = 0;
      std::uint64_t slice_px = 0;
      const std::uint64_t slice_cap = decision.menu_slice_px
          ? decision.menu_slice_px : PNE_OVERLAY_MENU_SLICE_PX;
      while (slice_spans < g_menu_blit_cache.span_count &&
             slice_px + g_menu_blit_cache.spans[slice_spans].count <=
                 slice_cap) {
        slice_px += g_menu_blit_cache.spans[slice_spans].count;
        ++slice_spans;
      }
      if (slice_spans == 0) {
        r.menu_blocker = "menu_slice_empty";
      } else {
        const std::uint64_t t0 = now_us ? now_us() : 0;
        const std::uint32_t w =
            display_overlay_draw_sorted_spans_unchecked(
                snap.buffer, g_menu_blit_cache.spans, slice_spans);
        r.menu_slice_us = elapsed_us(now_us, t0);
        r.menu_us = r.menu_slice_us;
        if (!w || w != slice_px) {
          r.menu_failed = true;
          r.menu_blocker = "menu_slice_blit_failed";
        } else {
          r.menu_slice_blitted = true;
          r.menu_slice_written = w;
          r.menu_slice_spans = slice_spans;
          for (std::uint32_t i = 0; i < slice_spans; ++i) {
            if (g_menu_blit_cache.spans[i].alpha == 255)
              r.menu_slice_opaque_px +=
                  g_menu_blit_cache.spans[i].count;
            else
              r.menu_slice_alpha_px +=
                  g_menu_blit_cache.spans[i].count;
          }
          r.menu_blocker = "menu_degraded_slice_pacing";
          const std::uint64_t finish = now_us ? now_us() : 0;
          if (now_us && pne_overlay_menu_budget_blown(
                            r.menu_slice_us, finish,
                            budget.deadline_us)) {
            r.menu_budget_blown = true;
            r.menu_blocker = "menu_degraded_slice_pacing";
          }
        }
      }
    }
  } else if (decision.draw_menu) {
    if (g_menu_blit_cache.max_end > snap.buffer_bytes) {
      r.menu_failed = true;
      r.menu_blocker = "menu_buffer_too_small";
    } else {
      const std::uint64_t t0 = now_us ? now_us() : 0;
      const std::uint32_t w =
          display_overlay_draw_sorted_spans_unchecked(
              snap.buffer, g_menu_blit_cache.spans,
              g_menu_blit_cache.span_count);
      r.menu_us = elapsed_us(now_us, t0);
      const std::uint64_t finish = now_us ? now_us() : 0;
      if (!w || w != g_menu_blit_cache.pixel_count) {
        r.menu_failed = true;
        r.menu_blocker = "menu_blit_failed";
      } else {
        r.menu_blitted = true;
        r.menu_written = w;
        r.menu_alpha_px = g_menu_blit_cache.alpha_pixels;
        r.menu_opaque_px = g_menu_blit_cache.opaque_pixels;
        r.menu_spans = g_menu_blit_cache.span_count;
      }
      // Measured blown budget latches the session disable
      // even when the blit completed: repeating it is the
      // 0.24 starvation failure. Only a real clock judges.
      if (now_us && pne_overlay_menu_budget_blown(
                        r.menu_us, finish, budget.deadline_us)) {
        r.menu_budget_blown = true;
        r.menu_blocker = "menu_degraded_slice_pacing";
      }
    }
  }
  return r;
}
}  // namespace

extern "C" {

void pne_nr_runtime_reset(void) {
  StateLock lock;
  fg_scratch_free();
  const std::uint64_t epoch = g_state.session_epoch + 1;
  g_state = BridgeState{};
  g_state.session_epoch = epoch;
  sync_menu_open_mirror();
  // The bubble caches live outside BridgeState (globals); a
  // reset that left them would keep drawing a stale raster
  // while diag_raster_runs restarts at 0. Both rebuild on
  // demand from their keys, so clearing them is exact.
  // (cache globals cleared under CacheLock below)
  // Never assign BubbleBlitCache{} here: the writes array
  // is ~778 KiB, so the value-initialized temporary lives
  // on the caller's stack and overflowed plugin_load
  // (device crash 3347cc0, after flicker_guard). Clearing
  // the validity fields is exact: rebuild is key-driven
  // and overwrites count/writes before any use.
  CacheLock cache_lock;
  // 0.26: every cache-guarded global clears inside the
  // cache lock, never before it (a concurrent blit/prebuild
  // could observe torn raster state).
  g_bubble_raster_valid = false;
  g_bubble_expected_written = 0;
  g_bubble_raster_generation = 0;
  g_bubble_raster_key = BubbleRasterKey{};
  g_bubble_blit_cache.valid = false;
  g_menu_blit_cache.valid = false;
  g_menu_blit_cache.span_count = 0;
  g_menu_blit_cache.pixel_count = 0;
  g_bubble_blit_cache.count = 0;
  g_bubble_blit_cache.raster_generation = 0;
  g_bubble_blit_cache.side = 0;
  clear_overlay_marks();
}

// Explicit off for quit/unload: clears BOTH
// neural and overlay intent and the combo level, so the next
// held sample after reconnect is a fresh press edge (subject
// to debounce) instead of desyncing against a stale
// combo_down the device layer already forgot.
void pne_nr_runtime_force_off(void) {
  StateLock lock;
  (void)neural_toggle_force_off(&g_state.toggle);
  g_state.toggle.combo_down = false;
  g_state.overlay_on = false;
  g_state.menu.open = false;
  g_state.menu.themes_open = false;
  sync_menu_open_mirror();
  g_state.bubble_write_authorized = false;
  g_state.diag_reason = PNE_NR_REASON_OVERLAY_OFF;
  ++g_state.session_epoch;
  clear_overlay_marks();
}

void pne_nr_runtime_set_preflight(int plugin_loaded,
                                  int firmware_identified,
                                  int title_adapter_present,
                                  int readback_fence_qualified,
                                  int gnm_backend_present,
                                  uint32_t embedded_shader_count,
                                  int embedded_hashes_verified,
                                  int user_confirmed_activation) {
  StateLock lock;
  PluginPreflightInput in{};
  in.goldhen_plugin_loaded = from_c_bool(plugin_loaded);
  in.firmware_identified = from_c_bool(firmware_identified);
  in.title_adapter_present = from_c_bool(title_adapter_present);
  in.readback_fence_qualified = from_c_bool(readback_fence_qualified);
  in.gnm_backend_present = from_c_bool(gnm_backend_present);
  in.embedded_shader_count = embedded_shader_count;
  in.embedded_hashes_verified = from_c_bool(embedded_hashes_verified);
  // Derived from the stage registry, never caller-asserted:
  // block_upsample is semantically incomplete today.
  in.shader_semantics_complete =
      all_registered_stage_semantics_complete();
  in.user_confirmed_activation =
      from_c_bool(user_confirmed_activation);
  g_state.preflight = in;
  // Gate loss turns neural off immediately; intent (bubble)
  // is preserved, and returning gates re-enable neural.
  sync_neural_to_intent();
}

uint32_t pne_nr_runtime_blockers(void) {
  StateLock lock;
  return evaluate_plugin_preflight(g_state.preflight).blockers;
}

void pne_nr_runtime_set_calibration(uint32_t cost_per_budget_unit_us,
                                    uint32_t tile_budget) {
  StateLock lock;
  g_state.cost_per_budget_unit_us = cost_per_budget_unit_us;
  g_state.tile_budget = tile_budget;
}

uint32_t pne_nr_runtime_combo_sample(int combo_held,
                                     uint64_t timestamp_us) {
  StateLock lock;
  const bool held = from_c_bool(combo_held);
  const bool was_intent = g_state.overlay_on;
  const bool was_combo_down = g_state.toggle.combo_down;
  const bool non_monotonic =
      timestamp_us < g_state.toggle.last_timestamp_us;
  const NeuralToggleVerdict v = neural_toggle_update(
      &g_state.toggle, g_state.toggle_config, held, gates_ok(),
      timestamp_us);
  if (non_monotonic) {
    // Fail closed: an untrusted clock clears intent too, not
    // just neural (neural_toggle_update already forced off).
    // The menu closes with it: an open menu over a dead
    // overlay would keep pad input suppressed with no draw.
    g_state.overlay_on = false;
    g_state.menu.open = false;
    g_state.menu.themes_open = false;
  } else if (held && !was_combo_down &&
             g_state.toggle.combo_down) {
    // Accepted press edge: neural_toggle_update took the
    // transition (not bounce), so this is the one place
    // intent toggles. A bounced press leaves combo_down
    // unchanged and toggles nothing; a held combo toggles
    // once. Overlay intent is not gate-blocked (bubble works
    // observe-only); neural is derived below.
    g_state.overlay_on = !g_state.overlay_on;
    if (g_state.overlay_on) {
      begin_overlay_session();
      // Up+X in game opens the customization menu (Deniz,
      // 2026-12-13); closing it (O / CLOSE row) returns to
      // the bubble, Up+X again turns the overlay off.
      (void)render_menu_open(&g_state.menu, &g_state.configs,
                             kUniversalTitleKey);
    } else {
      g_state.menu.open = false;
      g_state.menu.themes_open = false;
      ++g_state.session_epoch;
      clear_overlay_marks();
    }
  }
  sync_neural_to_intent();
  sync_menu_open_mirror();
  const bool intent_changed = g_state.overlay_on != was_intent;
  return flag_if(g_state.toggle.enabled, PNE_NR_FLAG_ENABLED) |
         flag_if(v.changed || intent_changed,
                 PNE_NR_FLAG_CHANGED) |
         flag_if(g_state.overlay_on, PNE_NR_FLAG_OVERLAY_ON) |
         flag_if(v.flush_temporal_cache ||
                     (was_intent && !g_state.overlay_on),
                 PNE_NR_FLAG_FLUSH_CACHE) |
         flag_if(!g_state.toggle.enabled, PNE_NR_FLAG_PLAIN_FLIP);
}

int pne_nr_runtime_set_multiplier(uint64_t title_key,
                                  uint32_t multiplier) {
  StateLock lock;
  if (multiplier > kMaxMultiplierInput) return 0;
  return to_c_bool(render_config_set(
      &g_state.configs, title_key,
      static_cast<std::uint8_t>(multiplier)));
}

uint32_t pne_nr_runtime_multiplier(uint64_t title_key) {
  StateLock lock;
  return title_config(title_key).multiplier;
}

int pne_nr_runtime_load_config_text(const char* text,
                                    uint32_t length) {
  if (!text || length == 0) return 0;
  // Parse into a scratch store: corrupt text must not clear
  // a working profile (deserialize clears its target).
  RenderConfigStore parsed{};
  if (!render_config_store_deserialize(&parsed, text, length))
    return 0;
  StateLock lock;
  g_state.configs = parsed;
  return 1;
}

void pne_nr_runtime_reset_config(void) {
  StateLock lock;
  g_state.configs = RenderConfigStore{};
}

uint32_t pne_nr_runtime_config_entries(void) {
  StateLock lock;
  return static_cast<uint32_t>(g_state.configs.count);
}
int pne_nr_runtime_fg_config_mode(void) {
  StateLock lock;
  return static_cast<int>(
      title_config(kUniversalTitleKey).frame_generator);
}
PneNrFgLayoutEvidence pne_nr_runtime_fg_layout_evidence(
    int32_t pixel_format, int32_t tiling_mode, uint32_t width,
    uint32_t height, uint32_t pitch) {
  StateLock lock;
  const DisplaySurface surf{pixel_format, tiling_mode, width,
                            height, pitch};
  return fg_layout_evidence_locked(surf);
}
PneNrFgLayoutEvidence pne_nr_runtime_fg_layout_probe(
    const void* buffer, uint64_t buffer_bytes,
    int32_t pixel_format, int32_t tiling_mode, uint32_t width,
    uint32_t height, uint32_t pitch, int identity_proven) {
  const DisplaySurface surf{pixel_format, tiling_mode, width,
                            height, pitch};
  LayoutPlan plan;
  std::uint64_t epoch = 0;
  {
    StateLock lock;
    PneNrFgLayoutEvidence out = fg_layout_evidence_locked(surf);
    if (out.proven || !identity_proven || !buffer ||
        !display_surface_qualified(surf) || tiling_mode != 0)
      return out;
    plan = layout_plan_locked(surf);
    epoch = g_state.session_epoch;
  }
  if (!plan.score) {
    StateLock lock;
    return fg_layout_evidence_locked(surf);
  }
  // Score with no lock held (0.26); apply only if the
  // session did not change under us.
  const std::uint64_t score_base = display_layout_score(
      surf, DisplayGpuMode::base,
      static_cast<const std::uint8_t*>(buffer), buffer_bytes);
  const std::uint64_t score_neo = display_layout_score(
      surf, DisplayGpuMode::neo,
      static_cast<const std::uint8_t*>(buffer), buffer_bytes);
  StateLock lock;
  if (epoch == g_state.session_epoch)
    (void)layout_apply_score_locked(surf, score_base, score_neo);
  return fg_layout_evidence_locked(surf);
}

int pne_nr_runtime_set_fps_counter(uint64_t title_key, int enabled) {
  StateLock lock;
  TitleRenderConfig config = title_config(title_key);
  config.title_key = title_key;
  config.fps_counter = from_c_bool(enabled);
  return to_c_bool(render_config_set(&g_state.configs, config));
}

int pne_nr_runtime_on_flip(uint64_t process_counter,
                           uint64_t counter_frequency_hz,
                           uint32_t display_buffer_index,
                           uint32_t submit_count, int recording,
                           uint64_t title_key) {
  StateLock lock(true);
  if (!lock.locked) return 0;  // contended: fail closed
  ScaffoldFlipMetadata meta{};
  meta.process_counter = process_counter;
  meta.counter_frequency_hz = counter_frequency_hz;
  meta.display_buffer_index = display_buffer_index;
  meta.submit_count = submit_count;
  meta.recording_enabled = from_c_bool(recording);
  PluginFlipObservation observation{};
  if (!scaffold_flip_to_observation(meta, &observation)) return 0;
  record_pacing_sample(process_counter, counter_frequency_hz,
                       display_buffer_index);
  if (!gates_ok() || !g_state.toggle.enabled) return 0;

  FbAdapterConfig base{};
  base.schedule.budget = g_state.tile_budget;
  base.cost_per_budget_unit_us = g_state.cost_per_budget_unit_us;
  const EffectiveRenderConfig effective = resolve_render_config(
      base, title_config(title_key), g_state.toggle,
      /*menu_open=*/false);
  return to_c_bool(!effective.plain_flip &&
                   effective.neural_allowed);
}

PneNrFpsOverlay pne_nr_runtime_fps_overlay(uint64_t title_key,
                                           uint32_t frame_time_us) {
  StateLock lock;
  const FpsOverlay overlay =
      update_fps_overlay(title_key, frame_time_us);
  PneNrFpsOverlay out{};
  out.visible = to_c_bool(overlay.visible);
  out.margin_permille = overlay.margin_permille;
  out.diameter_permille = overlay.diameter_permille;
  out.fps_x10 = overlay.fps_x10;
  out.frame_time_us = overlay.frame_time_us;
  return out;
}

// --- Observe-only device preparation ---

uint32_t pne_nr_runtime_prepare(void) {
  StateLock lock;
  if (g_state.prepared) return g_state.parsed_shaders;
  std::size_t count = 0;
  const ShaderBinary* const* binaries = get_shader_binaries(&count);
  if (!binaries || count == 0 || count > kMaxShaders) return 0;
  std::uint64_t code_bytes = 0;
  for (std::size_t i = 0; i < count; ++i) {
    const ShaderBinary* b = binaries[i];
    if (!b || !b->data || b->size == 0) return 0;
    if (parse_sb_cs_registers(b->data, b->size,
                              &g_state.regs[i]) !=
        GnmCsError::none)
      return 0;
    code_bytes += g_state.regs[i].code_bytes;
  }
  if (assess_scratch(g_state.regs, count, &g_state.scratch) !=
      ScratchError::none)
    return 0;
  // Whole-frame submission budget; scratch use blocks here
  // (unqualified) exactly as it blocks the submit gate.
  if (build_submission_plan(
          static_cast<std::uint32_t>(count), kCmdbufCapacityDwords,
          g_state.scratch.max_scratch_bytes_per_thread,
          /*scratch_qualified=*/false, &g_state.submission) !=
      GnmDeviceError::none)
    return 0;
  DeviceArenaRequest req{};
  req.cmdbuf_bytes = g_state.submission.dcb_size_bytes;
  req.code_bytes = code_bytes;
  req.table_bytes = count * kTableBytesPerStage;
  req.staging_bytes = kArenaStagingBytes;
  if (build_device_arena(req, &g_state.arena) !=
      GnmDeviceError::none)
    return 0;
  g_state.parsed_shaders = static_cast<std::uint32_t>(count);
  g_state.prepared = true;
  return g_state.parsed_shaders;
}

int pne_nr_runtime_scratch_clear(void) {
  StateLock lock;
  return to_c_bool(scratch_clear());
}

uint64_t pne_nr_runtime_arena_bytes(void) {
  StateLock lock;
  return g_state.prepared ? g_state.arena.total_bytes : 0;
}

int pne_nr_runtime_set_arena_base(uint64_t base_addr) {
  StateLock lock;
  return to_c_bool(set_arena_base_locked(base_addr));
}

void pne_nr_runtime_set_submit_evidence(
    int submits_allowed, int hook_reentrancy_proven,
    int flip_ordering_proven, int queue_full_fallback_proven) {
  StateLock lock;
  g_state.submits_allowed = from_c_bool(submits_allowed);
  g_state.hook_reentrancy_proven = from_c_bool(hook_reentrancy_proven);
  g_state.flip_ordering_proven = from_c_bool(flip_ordering_proven);
  g_state.queue_full_fallback_proven =
      from_c_bool(queue_full_fallback_proven);
}

uint32_t pne_nr_runtime_submit_blockers(void) {
  StateLock lock;
  return submit_verdict().blockers;
}

int pne_nr_runtime_may_submit(void) {
  StateLock lock;
  return to_c_bool(submit_verdict().may_submit_own_dcb);
}

int pne_nr_runtime_submit_guard_acquire(void) {
  StateLock lock;
  return to_c_bool(submit_guard_try_acquire(&g_state.flight_guard));
}

void pne_nr_runtime_submit_guard_release(void) {
  StateLock lock;
  submit_guard_release(&g_state.flight_guard);
}

int pne_nr_runtime_gpu_probe_begin(void) {
  StateLock lock;
  return to_c_bool(gpu_probe_gate_try_begin(&g_state.gpu_probe_gate));
}

uint32_t pne_nr_runtime_gpu_probe_report(
    const PneNrGpuProbeResult* result) {
  StateLock lock;
  if (!result) return g_state.gpu_probe_verdict.blockers;
  GpuProbeSteps steps{};
  steps.resolved_mask = result->resolved_mask;
  steps.submits_allowed = result->submits_allowed;
  steps.alloc_result = result->alloc_result;
  steps.map_result = result->map_result;
  steps.cpu_rw_ok = from_c_bool(result->cpu_rw_ok);
  steps.submit_result = result->submit_result;
  steps.submit_done_result = result->submit_done_result;
  steps.label_seen = from_c_bool(result->label_seen);
  steps.elapsed_us = result->elapsed_us;
  // A hook-submitted fence DCB whose label the GPU wrote is
  // the hook-submit proof; descriptor evidence reported
  // earlier in this load survives the probe re-evaluation.
  if (from_c_bool(result->submitted_from_hook) &&
      steps.label_seen && steps.submit_result == 0 &&
      (steps.submit_done_result == 0 ||
       steps.submit_done_result == kGpuProbeStepNotRun))
    g_state.hook_submit_proven = true;
  steps.descriptor_qualified = g_state.descriptor_qualified;
  steps.hook_submit_proven = g_state.hook_submit_proven;
  g_state.gpu_probe_steps = steps;
  g_state.gpu_probe_verdict = evaluate_gpu_probe(steps);
  // allowed=0 on device (2026-12-09, input thread, one
  // sample) left submit NOT_RUN; do not latch that as a
  // permanent verdict -- next ON edge may retry.
  (void)gpu_probe_gate_rearm_if_not_submitted(
      &g_state.gpu_probe_gate, steps);
  if (result->submits_allowed == 1) g_state.submits_allowed = true;
  // Only a fence the GPU actually wrote qualifies the arena;
  // a merely allocated arena stays unqualified.
  if ((g_state.gpu_probe_verdict.proven_mask &
       kGpuProbeProvenFence) != 0)
    (void)set_arena_base_locked(result->arena_base);
  return g_state.gpu_probe_verdict.blockers;
}

uint32_t pne_nr_runtime_gpu_probe_blockers(void) {
  StateLock lock;
  return g_state.gpu_probe_verdict.blockers;
}

int pne_nr_runtime_gpu_enhance_plan(int32_t pixel_format,
    int32_t tiling_mode, uint32_t width, uint32_t height,
    uint32_t pitch, PneNrGpuEnhancePlan* out) {
  StateLock lock;
  if (!out) return 0;
  *out = PneNrGpuEnhancePlan{};
  std::uint32_t blockers = g_state.gpu_probe_verdict.blockers;
  // The enhance .sb joins the embedded set only through
  // tools/embed_shader_binaries.py from a green shader
  // artifact; until then this bit stays set by evidence,
  // not by assumption.
  if (find_shader_binary("image_enhance") != nullptr)
    blockers &= ~static_cast<std::uint32_t>(
        kGpuProbeBlockerEnhanceShaderAbsent);
  if (!g_state.overlay_on)
    blockers |= PNE_NR_GPU_BLOCK_OVERLAY_OFF;
  const DisplaySurface surf{pixel_format, tiling_mode, width,
                            height, pitch};
  if (!display_surface_qualified(surf))
    blockers |= PNE_NR_GPU_BLOCK_SURFACE;
  TitleRenderConfig config =
      render_config_for_title(&g_state.configs,
                              kUniversalTitleKey);
  if (!config.veil_reduction && !config.vibrance &&
      !config.clarity && !config.deep_blacks &&
      !config.color_temperature)
    apply_image_enhance_preset(&config);
  out->blockers = blockers;
  // Raw-surface coverage (see header): pitch x padded
  // height, the same extent display_surface_bytes and the
  // CPU enhance scan use. Unqualified surfaces report 0.
  const std::uint64_t raw_pixels =
      display_surface_bytes(surf) / 4;
  const std::uint32_t padded_h = pitch
      ? static_cast<std::uint32_t>(raw_pixels / pitch) : 0;
  out->groups_x = (pitch + 7) / 8;
  out->groups_y = (padded_h + 7) / 8;
  out->pixel_count = raw_pixels;
  out->ten_bit = to_c_bool(
      pixel_format == static_cast<std::int32_t>(0x88000000u));
  out->veil_reduction = config.veil_reduction;
  out->vibrance = config.vibrance;
  out->clarity = config.clarity;
  out->deep_blacks = config.deep_blacks;
  out->color_temperature = config.color_temperature;
  out->multiplier = config.multiplier;
  out->ready = to_c_bool(blockers == 0);
  return out->ready;
}

int pne_nr_runtime_gpu_probe_build_dcb(uint64_t label_gpu_addr,
                                       uint32_t out_dwords[6]) {
  return to_c_bool(build_gpu_probe_fence_dcb(
                       label_gpu_addr, kGpuProbeFenceValue,
                       out_dwords) == GpuProbeError::none);
}

int pne_nr_runtime_gpu_enhance_selftest_prepare_ex(
    uint64_t arena_base, PneNrGpuEnhanceSelfTest* out,
    const char** blocker) {
  StateLock lock;
  auto fail = [&](const char* reason) {
    if (blocker) *blocker = reason;
    return 0;
  };
  if (blocker) *blocker = "none";
  if (!out) return fail("gpu_selftest_output_missing");
  if (g_state.enhance_selftest_attempted)
    return fail("gpu_selftest_already_attempted");
  // Only behind a fence the GPU actually wrote in this load.
  if ((g_state.gpu_probe_verdict.proven_mask &
       kGpuProbeProvenFence) == 0)
    return fail("gpu_selftest_fence_unproven");
  if (arena_base == 0 || (arena_base & 0xffu) != 0)
    return fail("gpu_selftest_arena_invalid");
  const ShaderBinary* shader = find_shader_binary("image_enhance");
  if (!shader || !shader->data)
    return fail("gpu_selftest_shader_absent");
  SbCsRegisters regs{};
  if (parse_sb_cs_registers(shader->data, shader->size, &regs) !=
      GnmCsError::none)
    return fail("gpu_selftest_shader_parse_failed");
  // Evidenced shape only: 8x8x1, indirect table at SGPR2,
  // no scratch (scratch programming is unqualified).
  if (regs.num_thread_x != 8 || regs.num_thread_y != 8 ||
      regs.num_thread_z != 1 || !regs.needs_indirect_table ||
      regs.table_start_register != 2 || regs.scratch_bytes != 0)
    return fail("gpu_selftest_shader_shape_unqualified");
  // Registry metadata must agree with the parsed blob
  // (trailer CRC verified inside the parser): a registry
  // row pointing at different bytes than it describes must
  // not dispatch.
  if (regs.crc32 != shader->crc32 ||
      shader->threadgroup_x != regs.num_thread_x ||
      shader->threadgroup_y != regs.num_thread_y ||
      shader->threadgroup_z != regs.num_thread_z ||
      shader->scratch_bytes_per_thread != regs.scratch_bytes)
    return fail("gpu_selftest_shader_registry_mismatch");
  // Arena layout bound: code at +4096, descriptor table at
  // +8192. Code larger than its slot would be memcpy'd over
  // the table/surface by the caller.
  if (regs.code_bytes == 0 ||
      regs.code_bytes > kEnhanceSelfTestTableOffset -
                            kEnhanceSelfTestCodeOffset)
    return fail("gpu_selftest_code_too_large");
  // Build into a LOCAL staged struct: every failure path
  // below used to return 0 after *out had already been
  // half-filled (code_data/code_bytes/offsets/groups/
  // pixel_count set, stage registers/descriptor/user-data
  // DCB partially built), so a caller reusing the struct --
  // or the device global g_gpu_enhance_t -- saw a plausible
  // but unbuilt self-test after a failed prepare. A failed
  // prepare now leaves *out byte-identical to the caller's
  // struct; only a fully built staging is committed, and
  // the one-shot latch is set only on success, so a failed
  // attempt stays retryable.
  PneNrGpuEnhanceSelfTest staged{};
  staged.code_data = shader->data + regs.code_offset;
  staged.code_bytes = regs.code_bytes;
  staged.code_offset = kEnhanceSelfTestCodeOffset;
  staged.table_offset = kEnhanceSelfTestTableOffset;
  staged.surface_offset = kEnhanceSelfTestSurfaceOffset;
  staged.groups_x = kEnhanceSelfTestGroupsX;
  staged.groups_y = kEnhanceSelfTestGroupsY;
  staged.pixel_count = kEnhanceSelfTestPixels;
  if (build_cs_stage_registers(
          regs, arena_base + kEnhanceSelfTestCodeOffset,
          staged.stage_registers) != GnmCsError::none)
    return fail("gpu_selftest_stage_registers_failed");
  if (build_enhance_buffer_descriptor(
          arena_base + kEnhanceSelfTestSurfaceOffset,
          kEnhanceSelfTestPixels * 4u, staged.descriptor) !=
      EnhanceDispatchError::none)
    return fail("gpu_selftest_descriptor_build_failed");
  if (build_enhance_user_data_dcb(
          arena_base + kEnhanceSelfTestTableOffset,
          staged.user_data_dcb) != EnhanceDispatchError::none)
    return fail("gpu_selftest_user_data_build_failed");
  *out = staged;
  g_state.enhance_selftest_attempted = true;
  return 1;
}

int pne_nr_runtime_gpu_enhance_selftest_prepare(
    uint64_t arena_base, PneNrGpuEnhanceSelfTest* out) {
  return pne_nr_runtime_gpu_enhance_selftest_prepare_ex(
      arena_base, out, nullptr);
}

void pne_nr_runtime_gpu_enhance_selftest_fill(uint32_t* surface) {
  if (!surface) return;
  for (std::uint32_t i = 0; i < kEnhanceSelfTestPixels; ++i)
    surface[i] = enhance_selftest_pattern_pixel(i);
}

uint32_t pne_nr_runtime_gpu_enhance_selftest_verify(
    const uint32_t* surface, uint32_t* first_index,
    uint32_t* first_expected, uint32_t* first_got) {
  // Defined on every path: no first mismatch exists on
  // success (or on a null surface), so the out params get
  // the sentinel first_index == pixel_count ("none") with
  // zero expected/got -- never the caller's stale values
  // from a previous failed verify, and never a 0 that
  // reads as "pixel 0 mismatched".
  auto write_first = [&](std::uint32_t index,
                         std::uint32_t expected,
                         std::uint32_t got) {
    if (first_index) *first_index = index;
    if (first_expected) *first_expected = expected;
    if (first_got) *first_got = got;
  };
  if (!surface) {
    write_first(kEnhanceSelfTestPixels, 0, 0);
    return kEnhanceSelfTestPixels;
  }
  const DisplayEnhanceParams params{
      static_cast<std::uint8_t>(kEnhanceSelfTestVeil),
      static_cast<std::uint8_t>(kEnhanceSelfTestVibrance),
      static_cast<std::uint8_t>(kEnhanceSelfTestClarity),
      static_cast<std::uint8_t>(kEnhanceSelfTestDeepBlacks),
      static_cast<std::int8_t>(kEnhanceSelfTestTemperature),
      static_cast<std::uint8_t>(kEnhanceSelfTestMultiplier)};
  std::uint32_t mismatches = 0;
  for (std::uint32_t i = 0; i < kEnhanceSelfTestPixels; ++i) {
    const std::uint32_t expected = display_enhance_packed_pixel(
        static_cast<std::int32_t>(0x88000000u),
        enhance_selftest_pattern_pixel(i), params);
    if (surface[i] != expected) {
      if (mismatches == 0) {
        write_first(i, expected, surface[i]);
      }
      ++mismatches;
    }
  }
  if (mismatches == 0)
    write_first(kEnhanceSelfTestPixels, 0, 0);
  return mismatches;
}

uint32_t pne_nr_runtime_gpu_enhance_selftest_report(
    int32_t submit_result, int32_t done_result, int label_seen,
    uint32_t pixels_checked, uint32_t mismatches,
    uint64_t descriptor_table_addr, int submitted_from_hook) {
  StateLock lock;
  // Exact-pass recomputation (mirror of
  // pne_descriptor_qualified): any deviation leaves the
  // descriptor bit set, named in the plan.
  const bool qualified = submit_result == 0 &&
      (done_result == 0 ||
       done_result == kGpuProbeStepNotRun) &&
      from_c_bool(label_seen) &&
      pixels_checked == kEnhanceSelfTestPixels &&
      mismatches == 0 && descriptor_table_addr != 0 &&
      descriptor_table_addr + 16u <= 0x100000000ull;
  if (qualified) g_state.descriptor_qualified = true;
  if (qualified && from_c_bool(submitted_from_hook))
    g_state.hook_submit_proven = true;
  GpuProbeSteps steps = g_state.gpu_probe_steps;
  steps.descriptor_qualified = g_state.descriptor_qualified;
  steps.hook_submit_proven = g_state.hook_submit_proven;
  g_state.gpu_probe_steps = steps;
  g_state.gpu_probe_verdict = evaluate_gpu_probe(steps);
  return g_state.gpu_probe_verdict.blockers;
}

int pne_nr_runtime_gpu_enhance_display_prepare(
    uint64_t table_addr, uint64_t display_addr,
    int32_t pixel_format, int32_t tiling_mode, uint32_t width,
    uint32_t height, uint32_t pitch,
    PneNrGpuEnhanceDisplay* out, const char** blocker) {
  StateLock lock;
  auto fail = [&](const char* reason) {
    if (blocker) *blocker = reason;
    return 0;
  };
  if (blocker) *blocker = "none";
  if (!out) return fail("gpu_display_output_missing");
  // Plan gate first: descriptor/hook-submit/fence/overlay/
  // surface blockers all named by the plan bits; staging a
  // display dispatch behind any of them is refused here,
  // not left to the caller's discipline. The plan call
  // re-takes the state lock, so evaluate its inputs inline
  // instead of calling it under this lock.
  const DisplaySurface surf{pixel_format, tiling_mode, width,
                            height, pitch};
  if (!display_surface_qualified(surf))
    return fail("gpu_display_surface_unqualified");
  if (!g_state.overlay_on)
    return fail("gpu_display_overlay_off");
  std::uint32_t blockers = g_state.gpu_probe_verdict.blockers;
  if (find_shader_binary("image_enhance") != nullptr)
    blockers &= ~static_cast<std::uint32_t>(
        kGpuProbeBlockerEnhanceShaderAbsent);
  if (blockers & kGpuProbeBlockerDisplayDescriptorUnqualified)
    return fail("display_descriptor_unqualified");
  if (blockers & kGpuProbeBlockerHookSubmitUnproven)
    return fail("hook_submit_unproven");
  if (blockers != 0) return fail("gpu_display_plan_not_ready");
  TitleRenderConfig config =
      render_config_for_title(&g_state.configs,
                              kUniversalTitleKey);
  if (!config.effects_enabled)
    return fail("gpu_display_effects_off");
  if (!config.veil_reduction && !config.vibrance &&
      !config.clarity && !config.deep_blacks &&
      !config.color_temperature)
    apply_image_enhance_preset(&config);
  const std::uint64_t surface_bytes =
      display_surface_bytes(surf);
  const std::uint64_t raw_pixels = surface_bytes / 4;
  if (raw_pixels == 0 || raw_pixels > 0xffffffffull ||
      surface_bytes > 0xffffffffull)
    return fail("gpu_display_surface_too_large");
  // Build into a local staging: a failed prepare leaves
  // *out byte-identical (same discipline as self-test).
  PneNrGpuEnhanceDisplay staged{};
  if (build_enhance_buffer_descriptor(
          display_addr,
          static_cast<std::uint32_t>(surface_bytes),
          staged.descriptor) != EnhanceDispatchError::none)
    return fail("gpu_display_descriptor_build_failed");
  const EnhancePushParams params{config.veil_reduction,
      config.vibrance, config.clarity, config.deep_blacks,
      config.color_temperature, config.multiplier};
  const bool ten_bit =
      pixel_format == static_cast<std::int32_t>(0x88000000u);
  if (build_enhance_user_data_dcb_ex(
          table_addr, ten_bit,
          static_cast<std::uint32_t>(raw_pixels), params,
          staged.user_data_dcb) != EnhanceDispatchError::none)
    return fail("gpu_display_user_data_build_failed");
  const std::uint32_t padded_h =
      static_cast<std::uint32_t>(raw_pixels / pitch);
  staged.groups_x = (pitch + 7) / 8;
  staged.groups_y = (padded_h + 7) / 8;
  staged.pixel_count =
      static_cast<std::uint32_t>(raw_pixels);
  staged.surface_bytes = surface_bytes;
  staged.ten_bit = to_c_bool(ten_bit);
  *out = staged;
  return 1;
}

PneNrPacing pne_nr_runtime_pacing(void) {
  StateLock lock;
  PneNrPacing out{};
  if (g_state.flip_count < kMinPacingFlips) return out;
  // Chronological copy out of the ring.
  FlipSample ordered[kFlipRing];
  const std::uint32_t n = g_state.flip_count;
  const std::uint32_t start =
      (g_state.flip_head + kFlipRing - n) % kFlipRing;
  for (std::uint32_t i = 0; i < n; ++i)
    ordered[i] = g_state.flips[(start + i) % kFlipRing];
  FlipPacing pacing{};
  if (analyze_flip_pacing(ordered, n, &pacing) !=
      PacingError::none)
    return out;
  out.valid = 1;
  out.sample_count = pacing.sample_count;
  out.frame_time_p50_us = pacing.frame_time_p50_us;
  out.frame_time_p95_us = pacing.frame_time_p95_us;
  out.frame_time_max_us = pacing.frame_time_max_us;
  out.distinct_buffers = pacing.distinct_buffers;
  out.repeated_buffer_seen = to_c_bool(pacing.repeated_buffer_seen);
  return out;
}

void pne_nr_runtime_add_calibration_sample(uint32_t budget_units,
                                           uint32_t elapsed_us) {
  StateLock lock;
  if (g_state.calibration_count >= kMaxCalibrationSamples)
    return;
  g_state.calibration[g_state.calibration_count++] =
      CalibrationSample{budget_units, elapsed_us};
}

int pne_nr_runtime_apply_calibration(uint32_t frame_time_p95_us,
                                     uint32_t reserve_us) {
  StateLock lock;
  CostCalibration cal{};
  if (calibrate_cost(g_state.calibration,
                     g_state.calibration_count, &cal) !=
          CalibrationError::none ||
      !cal.qualified)
    return 0;
  const std::uint32_t budget =
      budget_units_for_frame(cal, frame_time_p95_us, reserve_us);
  if (budget == 0) return 0;
  g_state.cost_per_budget_unit_us = cal.cost_per_budget_unit_us;
  g_state.tile_budget = budget;
  return 1;
}

int pne_nr_runtime_menu_open(uint64_t title_key) {
  StateLock lock;
  const bool opened =
      render_menu_open(&g_state.menu, &g_state.configs, title_key);
  sync_menu_open_mirror();
  return to_c_bool(opened);
}

uint32_t pne_nr_runtime_menu_action(uint32_t action) {
  StateLock lock;
  if (action > kMenuActionMax) return PNE_NR_MENU_FLAG_PLAIN_FLIP;
  const RenderMenuVerdict v = render_menu_update(
      &g_state.menu, &g_state.configs,
      static_cast<RenderMenuAction>(action));
  sync_menu_open_mirror();
  return flag_if(v.open, PNE_NR_MENU_FLAG_OPEN) |
         flag_if(v.saved, PNE_NR_MENU_FLAG_SAVED) |
         flag_if(v.flush_temporal_cache,
                 PNE_NR_MENU_FLAG_FLUSH_CACHE) |
         flag_if(v.plain_flip, PNE_NR_MENU_FLAG_PLAIN_FLIP);
}

int pne_nr_runtime_menu_is_open(void) {
  // Lock-free mirror (see g_menu_open_mirror): the old
  // try-lock reported "closed" under flip-thread contention
  // and starved menu navigation. Safe from any thread,
  // including the pad detours on game threads.
  return __atomic_load_n(&g_menu_open_mirror, __ATOMIC_ACQUIRE)
             ? 1
             : 0;
}
uint32_t pne_nr_runtime_serialize_config(char* out,
                                         uint32_t capacity) {
  if (!out || capacity == 0) return 0;
  StateLock lock;
  return static_cast<uint32_t>(render_config_store_serialize(
      &g_state.configs, out, capacity));
}
uint32_t pne_nr_runtime_rasterize_overlay(uint64_t title_key,
                                          uint32_t frame_time_us,
                                          uint8_t* pixels,
                                          uint32_t width,
                                          uint32_t height,
                                          uint32_t stride_bytes) {
  StateLock lock;
  Rgba8Staging staging{pixels, width, height, stride_bytes};
  std::uint32_t total = 0;
  if (g_state.menu.open) {
    total = render_menu_rasterize(g_state.menu, &staging);
    if (!total) return 0;
  }
  // Bubble top-right, also with the menu open (left panel):
  // rasterize into a right-anchored view of the staging.
  const FpsOverlay overlay = bubble_overlay_for_draw(frame_time_us);
  (void)title_key;
  const std::uint32_t margin =
      height * overlay.margin_permille / 1000;
  std::uint32_t d = height * overlay.diameter_permille / 1000;
  if (d < 8) d = 8;
  if (!pixels || width < margin + d) return total;
  Rgba8Staging right{pixels + (width - margin - d) * 4,
                     margin + d, height, stride_bytes};
  return total + fps_bubble_rasterize(overlay, &right);
}

int pne_nr_runtime_blit_plan(uint32_t width_px, uint32_t height_px,
                             uint32_t staging_pitch_bytes,
                             uint32_t frame_pitch_bytes,
                             int frame_linear,
                             uint32_t* packets_out,
                             uint32_t* cmdbuf_dwords_out) {
  BlitPlan plan{};
  if (build_blit_plan(width_px, height_px, staging_pitch_bytes,
                      frame_pitch_bytes, from_c_bool(frame_linear),
                      &plan) != GnmDeviceError::none)
    return 0;
  if (packets_out) *packets_out = plan.packets;
  if (cmdbuf_dwords_out) *cmdbuf_dwords_out = plan.cmdbuf_dwords;
  return 1;
}

int pne_nr_runtime_probe_flip(uint64_t timestamp_us,
    uint32_t submit_count, uint64_t dcb_total_bytes,
    uint32_t dcb_max_bytes, uint64_t ccb_total_bytes,
    uint32_t ccb_max_bytes, uint32_t null_gpu_addr_count,
    uint32_t zero_size_count, uint32_t video_out_handle,
    uint32_t display_buffer_index, uint32_t flip_mode,
    int64_t flip_arg, int arrays_truncated,
    PneNrFlipProbe* summary_out) {
  StateLock lock(true);
  if (!lock.locked) return 0;  // contended: fail closed
  FlipProbeSample in{};
  in.timestamp_us = timestamp_us;
  in.submit_count = submit_count;
  in.dcb_total_bytes = dcb_total_bytes;
  in.dcb_max_bytes = dcb_max_bytes;
  in.ccb_total_bytes = ccb_total_bytes;
  in.ccb_max_bytes = ccb_max_bytes;
  in.null_gpu_addr_count = null_gpu_addr_count;
  in.zero_size_count = zero_size_count;
  in.video_out_handle = video_out_handle;
  in.display_buffer_index = display_buffer_index;
  in.flip_mode = flip_mode;
  in.flip_arg = flip_arg;
  in.arrays_truncated = from_c_bool(arrays_truncated);
  const bool log = flip_probe_observe(&g_state.flip_probe, in,
                                      kFlipProbeLogInterval);
  if (log && summary_out)
    fill_flip_probe_summary(g_state.flip_probe, summary_out);
  return to_c_bool(log);
}

int pne_nr_runtime_probe_display_buffers(int32_t handle,
    int32_t start_index, int32_t buffer_num,
    uint32_t null_address_count, int attribute_present,
    int32_t pixel_format, int32_t tiling_mode, int32_t aspect_ratio,
    uint32_t width, uint32_t height, uint32_t pitch_in_pixel,
    uint32_t option, int32_t result,
    PneNrDisplayBufferProbe* summary_out) {
  StateLock lock(true);
  if (!lock.locked) return 0;  // contended: fail closed
  DisplayBufferSample in{};
  in.handle = handle;
  in.start_index = start_index;
  in.buffer_num = buffer_num;
  in.null_address_count = null_address_count;
  in.attribute_present = from_c_bool(attribute_present);
  in.pixel_format = pixel_format;
  in.tiling_mode = tiling_mode;
  in.aspect_ratio = aspect_ratio;
  in.width = width;
  in.height = height;
  in.pitch_in_pixel = pitch_in_pixel;
  in.option = option;
  in.result = result;
  const bool log = display_buffer_observe(&g_state.display_probe, in);
  if (log && summary_out)
    fill_display_probe_summary(g_state.display_probe, summary_out);
  return to_c_bool(log);
}

void pne_nr_runtime_set_bubble_write_authorized(int authorized) {
  StateLock lock;
  g_state.bubble_write_authorized = authorized != 0;
}
// The buffer reached scanout: after display the title
// re-renders it, so its redraw mark must not skip the next
// queueing's menu/bubble blit. Called by the flip thread
// for currentBuffer on every flip event.
void pne_nr_runtime_overlay_buffer_displayed(void* buffer) {
  if (!buffer) return;
  StateLock lock;
  for (auto& mark : g_overlay_marks)
    if (mark.buffer == buffer) mark = OverlayBufferMark{};
}
int pne_nr_runtime_display_write_enabled(void) {
  StateLock lock(true);
  return lock.locked && g_state.bubble_write_authorized ? 1 : 0;
}
int pne_nr_runtime_overlay_on(void) {
  StateLock lock(true);
  // Contended (draw/toggle in progress): report off so the
  // caller skips this frame instead of stalling or racing.
  return lock.locked && g_state.overlay_on ? 1 : 0;
}
// Shared draw implementation. build_inline=true is the
// legacy entry (host tests/app): caches build on the calling
// thread. build_inline=false is the flip-thread entry: it
// only blits caches prebuilt by the input thread, bubble
// first and decoupled, under the budget/deadline decision.
// 0.26: layout scoring runs with no lock held, the cache
// lock is try-only on this path (cache_busy skip, never a
// blocked flip), and marks/latches apply only if the
// session epoch is unchanged after the blit.
static uint32_t draw_overlay_impl(
    void* buffer, uint64_t buffer_bytes, int32_t pixel_format,
    int32_t tiling_mode, uint32_t width, uint32_t height,
    uint32_t pitch, uint32_t frame_time_us, uint64_t event_us,
    PneNrClockUsFn now_us, const PneNrOverlayDrawBudget& budget,
    bool build_inline) {
  const std::uint64_t draw_t0 = now_us ? now_us() : 0;
  const DisplaySurface surf{pixel_format, tiling_mode, width,
                            height, pitch};
  OverlayDrawSnapshot snap;
  snap.surf = surf;
  snap.buffer = static_cast<std::uint8_t*>(buffer);
  snap.buffer_bytes = buffer_bytes;
  snap.height = height;
  LayoutPlan plan;
  {
    StateLock lock;
    ++g_state.diag_attempts;
    g_state.diag_written_last = 0;
    g_state.diag_bubble_written_last = 0;
    g_state.diag_menu_written_last = 0;
    g_state.diag_blit_cached = 0;
    const auto finish_locked = [&](std::uint32_t written) {
      if (now_us && draw_t0) {
        const std::uint64_t dt = elapsed_us(now_us, draw_t0);
        g_state.diag_draw_last_us = dt;
        if (dt > g_state.diag_draw_max_us)
          g_state.diag_draw_max_us = dt;
      }
      return written;
    };
    if (now_us && event_us != 0 && draw_t0 >= event_us) {
      const std::uint64_t delay = draw_t0 - event_us;
      g_state.diag_draw_delay_last_us =
          delay > 0xffffffffull
              ? 0xffffffffu
              : static_cast<std::uint32_t>(delay);
      if (g_state.diag_draw_delay_last_us >
          g_state.diag_draw_delay_max_us)
        g_state.diag_draw_delay_max_us =
            g_state.diag_draw_delay_last_us;
    }
    if (!g_state.overlay_on) {
      g_state.diag_reason = PNE_NR_REASON_OVERLAY_OFF;
      return finish_locked(0);
    }
    if (!buffer || height > kMaxOverlayHeight) {
      g_state.diag_reason = PNE_NR_REASON_BAD_BUFFER;
      return finish_locked(0);
    }
    if (!g_state.bubble_write_authorized) {
      g_state.diag_reason =
          PNE_NR_REASON_DISPLAY_IDENTITY_UNPROVEN;
      return finish_locked(0);
    }
    if (!display_surface_qualified(surf)) {
      g_state.diag_reason = PNE_NR_REASON_SURFACE_UNQUALIFIED;
      return finish_locked(0);
    }
    if (buffer_bytes < display_surface_bytes(surf)) {
      g_state.diag_reason = PNE_NR_REASON_DRAW_WROTE_NOTHING;
      return finish_locked(0);
    }
    snap.epoch = g_state.session_epoch;
    snap.session = g_state.overlay_sessions;
    plan = layout_plan_locked(surf);
    if (!plan.score && plan.decision.blocked)
      return finish_locked(0);
  }
  LayoutDecision layout = plan.decision;
  if (plan.score) {
    // Score with NO lock held (0.26): the state lock must
    // never be held across ~222k offset computations on
    // the Up+X path.
    const std::uint64_t score_base = display_layout_score(
        surf, DisplayGpuMode::base, snap.buffer, buffer_bytes);
    const std::uint64_t score_neo = display_layout_score(
        surf, DisplayGpuMode::neo, snap.buffer, buffer_bytes);
    StateLock lock;
    if (snap.epoch != g_state.session_epoch ||
        !g_state.overlay_on)
      return 0;  // session changed while scoring
    layout = layout_apply_score_locked(surf, score_base,
                                       score_neo);
    if (layout.blocked) return 0;
  }
  {
    StateLock lock;
    if (snap.epoch != g_state.session_epoch ||
        !g_state.overlay_on)
      return 0;
    run_enhance_pass(surf, snap.buffer, buffer_bytes, now_us);
    snap.gpu = layout.gpu;
    snap.overlay = bubble_overlay_for_draw(frame_time_us);
    snap.shown = fps_bubble_displayed_values(snap.overlay);
    snap.menu_open = g_state.menu.open;
    snap.menu = g_state.menu;
    snap.menu_key = snap.menu_open ? menu_state_key(snap.menu) : 0;
    OverlayBufferMark* mark = overlay_mark_for(buffer);
    snap.mark_found = mark != nullptr;
    if (mark) snap.mark = *mark;
    snap.force = !mark || g_state.enhance_last_pixels > 0 ||
                 !same_surface(snap.mark.surf, surf) ||
                 snap.mark.gpu != layout.gpu;
    snap.menu_cpu_disabled = g_state.menu_cpu_disabled;
    snap.bubble_cost = g_state.bubble_cost;
    snap.menu_cost = g_state.menu_cost;
    snap.frame_interval_us = frame_time_us;
    std::uint32_t d =
        height * snap.shown.diameter_permille / 1000;
    if (d < 8) d = 8;
    g_state.diag_bubble_diameter_px = d;
    g_state.diag_bubble_frame_height_px = height;
  }
  // Blit without the state lock; cache lock is try-only so
  // a cold prebuild on the input thread skips this frame
  // (cache_busy) instead of blocking the flip thread.
  OverlayDrawResult result;
  {
    CacheLock cache_lock(true);
    if (!cache_lock.locked) {
      result.cache_busy = true;
      result.bubble_blocker = "cache_busy";
      result.menu_blocker =
          snap.menu_open ? "cache_busy" : "menu_closed";
    } else {
      result = blit_overlay_snapshot(snap, build_inline, budget,
                                     now_us);
    }
  }
  const std::uint32_t total =
      result.bubble_written + result.menu_written;
  {
    StateLock lock;
    if (snap.epoch != g_state.session_epoch) return total;
    g_state.diag_raster_runs += result.build.raster_runs;
    if (result.build.raster_us)
      g_state.diag_raster_us = result.build.raster_us;
    if (result.build.build_us)
      g_state.diag_build_us = result.build.build_us;
    g_state.diag_bubble_us = result.bubble_us;
    g_state.diag_menu_us = result.menu_us;
    g_state.diag_blit_us = result.bubble_us + result.menu_us;
    g_state.diag_bubble_written_last = result.bubble_written;
    g_state.diag_menu_written_last = result.menu_written;
    g_state.diag_menu_est_us = result.menu_est_us;
    g_state.diag_bubble_blocker = result.bubble_blocker;
    g_state.diag_menu_blocker = result.menu_blocker;
    if (result.bubble_blitted) {
      ++g_state.diag_bubble_redraws;
      pne_overlay_cost_calibrate(
          &g_state.bubble_cost, 0, result.bubble_written,
          result.bubble_written, result.bubble_us);
    }
    if (result.menu_blitted) {
      ++g_state.diag_menu_redraws;
      pne_overlay_cost_calibrate(
          &g_state.menu_cost, result.menu_alpha_px,
          result.menu_opaque_px, result.menu_spans,
          result.menu_us);
    }
    if (result.menu_slice_blitted) {
      // The capped slice is the calibration sample for the
      // whole-menu estimate; it never marks the buffer.
      pne_overlay_cost_calibrate(
          &g_state.menu_cost, result.menu_slice_alpha_px,
          result.menu_slice_opaque_px, result.menu_slice_spans,
          result.menu_slice_us);
    }
    if (result.bubble_mark_skip) ++g_state.diag_redraw_skips;
    if (result.menu_mark_skip) ++g_state.diag_redraw_skips;
    if (!result.bubble_written && !result.bubble_mark_skip)
      ++g_state.diag_bubble_skips;
    if (snap.menu_open && !result.menu_written &&
        !result.menu_slice_blitted && !result.menu_mark_skip) {
      if (result.menu_blocker &&
          (std::strstr(result.menu_blocker, "pending") ||
           std::strstr(result.menu_blocker, "deadline")))
        ++g_state.diag_menu_skips_pending;
      else if (result.menu_blocker &&
               std::strstr(result.menu_blocker, "cache"))
        ++g_state.diag_menu_skips_cache;
      else
        ++g_state.diag_menu_skips_budget;
    }
    // Degrade-never-disable: a blown measured blit already
    // recalibrated menu_cost above; the next decision draws
    // a pacing-sized slice. No session latch is set.
    (void)result.menu_budget_blown;
    if (OverlayBufferMark* mark = overlay_mark_for(buffer)) {
      if (result.bubble_written) {
        mark->bubble_valid = true;
        mark->bubble_shown = result.bubble_shown_drawn;
        mark->bubble_height = snap.height;
        mark->bubble_pixels = result.bubble_written;
      }
      if (snap.menu_open && result.menu_written) {
        mark->menu_valid = true;
        mark->menu_key = snap.menu_key;
        mark->menu_pixels = result.menu_written;
      } else if (!snap.menu_open) {
        mark->menu_valid = false;
        mark->menu_pixels = 0;
      }
      mark->surf = snap.surf;
      mark->gpu = snap.gpu;
    }
    g_state.diag_blit_cached = result.cache_busy ? 0 : 1;
    g_state.diag_written_last = total;
    if (result.bubble_written) {
      g_state.diag_reason = PNE_NR_REASON_DRAWN;
      ++g_state.diag_drawn_frames;
    } else if (result.bubble_failed || result.menu_failed) {
      g_state.diag_reason = PNE_NR_REASON_DRAW_PARTIAL;
    } else {
      g_state.diag_reason = PNE_NR_REASON_RASTER_FAILED;
    }
    if (now_us && draw_t0) {
      const std::uint64_t dt = elapsed_us(now_us, draw_t0);
      g_state.diag_draw_last_us = dt;
      if (dt > g_state.diag_draw_max_us)
        g_state.diag_draw_max_us = dt;
    }
  }
  return total;
}

uint32_t pne_nr_runtime_draw_overlay(
    void* buffer, uint64_t buffer_bytes, int32_t pixel_format,
    int32_t tiling_mode, uint32_t width, uint32_t height,
    uint32_t pitch, uint32_t frame_time_us, uint64_t event_us,
    PneNrClockUsFn now_us,
    const PneNrOverlayDrawBudget* budget) {
  const PneNrOverlayDrawBudget empty{0, 0, 0, 0};
  return draw_overlay_impl(buffer, buffer_bytes, pixel_format,
                           tiling_mode, width, height, pitch,
                           frame_time_us, event_us, now_us,
                           budget ? *budget : empty, false);
}

uint32_t pne_nr_runtime_draw_bubble(void* buffer,
    uint64_t buffer_bytes, int32_t pixel_format,
    int32_t tiling_mode, uint32_t width, uint32_t height,
    uint32_t pitch, uint32_t frame_time_us, uint64_t event_us,
    PneNrClockUsFn now_us) {
  // Legacy inline entry (host tests/app): builds caches on
  // the calling thread and assumes a queued target two
  // intervals out. The flip thread uses draw_overlay with
  // real pending/deadline evidence and prebuilt caches.
  PneNrOverlayDrawBudget budget{2, 0, 0,
                                frame_time_us ? frame_time_us
                                              : 33333};
  if (now_us)
    budget.deadline_us = now_us() + 2 * budget.interval_us;
  return draw_overlay_impl(buffer, buffer_bytes, pixel_format,
                           tiling_mode, width, height, pitch,
                           frame_time_us, event_us, now_us,
                           budget, true);
}

int pne_nr_runtime_overlay_prebuild(
    int32_t pixel_format, int32_t tiling_mode, uint32_t width,
    uint32_t height, uint32_t pitch, uint32_t frame_time_us,
    PneNrClockUsFn now_us) {
  const DisplaySurface surf{pixel_format, tiling_mode, width,
                            height, pitch};
  if (!display_surface_qualified(surf) ||
      height > kMaxOverlayHeight)
    return 0;
  OverlayDrawSnapshot snap;
  {
    StateLock lock;
    if (!g_state.overlay_on) return 0;
    // Layout proof stays with flip-thread scoring: prebuild
    // only builds through a locked layout (or linear, where
    // layout is identity). Guessing base/Neo here would
    // cache spans for the wrong permutation.
    if (tiling_mode == 0 &&
        !(g_state.layout_locked &&
          same_surface(g_state.locked_surface, surf)))
      return 0;
    snap.surf = surf;
    snap.gpu = tiling_mode == 0
                   ? gpu_for_winner(g_state.layout_winner)
                   : DisplayGpuMode::neo;
    snap.height = height;
    snap.overlay = bubble_overlay_for_draw(frame_time_us);
    snap.menu_open = g_state.menu.open;
    snap.menu = g_state.menu;
    snap.menu_key = snap.menu_open ? menu_state_key(snap.menu) : 0;
    snap.menu_cpu_disabled = g_state.menu_cpu_disabled;
    snap.session = g_state.overlay_sessions;
    snap.epoch = g_state.session_epoch;
  }
  OverlayBuildTiming timing;
  bool bubble_ok = false;
  bool menu_ok = !snap.menu_open || snap.menu_cpu_disabled;
  {
    CacheLock cache_lock;
    bubble_ok = build_bubble_cache(snap.surf, snap.gpu,
                                   snap.height, snap.overlay,
                                   now_us, &timing);
    if (snap.menu_open && !snap.menu_cpu_disabled)
      menu_ok = build_menu_cache(snap.surf, snap.gpu, snap.menu,
                                 snap.menu_key, now_us, &timing);
  }
  {
    StateLock lock;
    if (snap.epoch != g_state.session_epoch) return 0;
    ++g_state.diag_prebuild_runs;
    g_state.diag_raster_runs += timing.raster_runs;
    if (timing.raster_us) g_state.diag_raster_us = timing.raster_us;
    if (timing.build_us) g_state.diag_build_us = timing.build_us;
  }
  return bubble_ok && menu_ok ? 1 : 0;
}
PneNrOverlayDiag pne_nr_runtime_overlay_diag(void) {
  StateLock lock;
  PneNrOverlayDiag out{};
  out.reason = g_state.diag_reason;
  out.overlay_on = g_state.overlay_on ? 1 : 0;
  out.menu_open = g_state.menu.open ? 1 : 0;
  out.score_base = g_state.diag_score_base;
  out.score_neo = g_state.diag_score_neo;
  out.layout_winner = g_state.layout_winner;
  out.layout_streak = g_state.layout_streak;
  out.layout_locked = g_state.layout_locked ? 1 : 0;
  out.enhance_last_pixels = g_state.enhance_last_pixels;
  out.enhance_last_us = g_state.enhance_last_us;
  out.enhance_budget_pixels =
      static_cast<uint32_t>(g_state.enhance_budget);
  out.enhance_cursor = g_state.enhance_cursor;
  out.written_last = g_state.diag_written_last;
  out.attempts = g_state.diag_attempts;
  out.drawn_frames = g_state.diag_drawn_frames;
  out.draw_last_us = g_state.diag_draw_last_us;
  out.draw_max_us = g_state.diag_draw_max_us;
  out.blit_cached = g_state.diag_blit_cached;
  out.raster_runs = g_state.diag_raster_runs;
  out.menu_redraws = g_state.diag_menu_redraws;
  out.bubble_redraws = g_state.diag_bubble_redraws;
  out.redraw_skips = g_state.diag_redraw_skips;
  out.layout_scores = g_state.diag_layout_scores;
  out.draw_delay_last_us = g_state.diag_draw_delay_last_us;
  out.draw_delay_max_us = g_state.diag_draw_delay_max_us;
  out.bubble_diameter_px = g_state.diag_bubble_diameter_px;
  out.bubble_frame_height_px =
      g_state.diag_bubble_frame_height_px;
  out.bubble_us = g_state.diag_bubble_us;
  out.menu_us = g_state.diag_menu_us;
  out.raster_us = g_state.diag_raster_us;
  out.build_us = g_state.diag_build_us;
  out.blit_us = g_state.diag_blit_us;
  out.bubble_written_last = g_state.diag_bubble_written_last;
  out.menu_written_last = g_state.diag_menu_written_last;
  out.menu_est_us = g_state.diag_menu_est_us;
  out.menu_skips_budget = g_state.diag_menu_skips_budget;
  out.menu_skips_pending = g_state.diag_menu_skips_pending;
  out.menu_skips_cache = g_state.diag_menu_skips_cache;
  out.bubble_skips = g_state.diag_bubble_skips;
  out.prebuild_runs = g_state.diag_prebuild_runs;
  out.menu_cpu_disabled = g_state.menu_cpu_disabled ? 1 : 0;
  out.menu_blocker = g_state.diag_menu_blocker;
  out.bubble_blocker = g_state.diag_bubble_blocker;
  return out;
}
const char* pne_nr_runtime_build_id(void) {
#ifdef PNE_BUILD_ID
  return PNE_BUILD_ID;
#else
  return "2026-12-09-threadsafe-toggle-v2";
#endif
}
int32_t pne_nr_runtime_bubble_target_index(int32_t start_index,
    int32_t buffer_num, int32_t flipped_index) {
  if (start_index < 0 || buffer_num < 2) return -1;
  const int32_t rel = flipped_index - start_index;
  return (rel >= 0 && rel < buffer_num) ? rel : -1;
}
PneNrEnhanceStats pne_nr_runtime_enhance_stats(void) {
  StateLock lock;
  PneNrEnhanceStats out{};
  out.last_pixels = g_state.enhance_last_pixels;
  out.budget_pixels = static_cast<uint32_t>(g_state.enhance_budget);
  out.total_pixels = g_state.enhance_total_pixels;
  out.frames = g_state.enhance_frames;
  out.last_pass_us = g_state.enhance_last_us;
  out.cap_us = kEnhanceCapUs;
  out.cursor = g_state.enhance_cursor;
  return out;
}
PneNrFgSynthesisResult pne_nr_runtime_fg_synthesize(
    const PneNrFgSynthesisInput* input) {
  PneNrFgSynthesisResult out{};
  out.blocker = "fg_synthesis_input_missing";
  if (!input) return out;
  // Gate first, before any pixel is read: default-off and
  // every unproven input stop here with the generated
  // surface untouched (fg_synthesis_gate.h).
  const PneFgSynthesisGateInput gate{
      input->opt_in,
      input->pixel_format,
      input->tiling_mode,
      input->width,
      input->height,
      input->pitch,
      input->previous != nullptr &&
          input->previous != input->current &&
          input->previous_index != input->current_index,
      input->pixels_coherent,
      input->identity_proven,
      input->layout_proven,
      input->decision_authorized,
      input->own_flip_proven,
      input->pacing_proven,
      input->fallback_proven,
      input->mode_substitute,
      input->substitute_opt_in,
      input->substitute_executed_proven,
      input->substitute_real_flip_after_proven,
      input->cadence_intervals,
      input->cadence_jitter_us,
      input->interval_us,
      input->now_us,
      input->submit_by_us,
      input->synthesis_cost_us};
  const char* gate_blocker = pne_fg_synthesis_gate_blocker(&gate);
  if (gate_blocker[0] != 'n' || gate_blocker[1] != 'o' ||
      gate_blocker[2] != 'n' || gate_blocker[3] != 'e') {
    out.blocker = gate_blocker;
    return out;
  }
  if (!input->current || !input->generated ||
      !input->generated_owned) {
    out.blocker = "fg_synthesis_generated_surface_missing";
    return out;
  }
  // Assemble the presentation evidence exactly as supplied;
  // the executor re-runs the presentation gate and never
  // trusts this assembly. Offset stays 0: no motion estimate
  // crosses this seam yet, so block matching searches around
  // the zero predictor and poor blocks take the global blend.
  const DisplaySurface raw_surface{input->pixel_format,
                                   input->tiling_mode,
                                   input->width,
                                   input->height,
                                   input->pitch};
  // Tiled storage synthesizes in logical space: de-tile the
  // pair, run the executor on row-major scratch, re-tile the
  // result into the owned surface. Presentation evidence
  // describes the logical surface the executor actually
  // judged; indices/generation are unchanged.
  const bool tiled = input->tiling_mode == 0;
  const DisplaySurface surface{input->pixel_format,
                               tiled ? 1 : input->tiling_mode,
                               input->width,
                               input->height,
                               input->pitch};
  FrameGenExecutorInput exec{};
  auto& pres = exec.presentation;
  pres.mode = input->mode_substitute
                  ? FrameGenPresentationMode::substitute_next_flip
                  : FrameGenPresentationMode::midpoint;
  pres.substitute.opt_in = from_c_bool(input->substitute_opt_in);
  pres.substitute.executed_proven =
      from_c_bool(input->substitute_executed_proven);
  pres.substitute.pacing_proven =
      from_c_bool(input->pacing_proven);
  pres.substitute.real_flip_after_proven =
      from_c_bool(input->substitute_real_flip_after_proven);
  pres.substitute.proof_generation = input->generation;
  pres.substitute.substituted_real_index =
      input->substituted_real_index;
  pres.decision.generate = from_c_bool(input->decision_authorized);
  pres.decision.plain_flip = !pres.decision.generate;
  pres.decision.previous_weight_permille = 500;
  pres.decision.current_weight_permille = 500;
  pres.decision.frame_interval_us =
      static_cast<std::uint32_t>(input->interval_us);
  pres.decision.presentation_interval_us =
      static_cast<std::uint32_t>(input->interval_us / 2);
  pres.identity.scanout_identity_proven =
      from_c_bool(input->identity_proven);
  pres.identity.layout_proven = from_c_bool(input->layout_proven);
  pres.identity.layout = input->layout_neo ? DisplayGpuMode::neo
                                           : DisplayGpuMode::base;
  pres.identity.registration_generation = input->generation;
  pres.identity.registered_start_index = input->game_start;
  pres.identity.registered_buffer_count = input->registered_count;
  pres.identity.display_buffer_index = input->current_index;
  pres.identity.surface = surface;
  pres.capture.previous = {from_c_bool(input->pixels_coherent),
                           from_c_bool(input->pixels_coherent),
                           input->previous_sequence,
                           input->previous_present_us,
                           input->previous_index,
                           input->generation,
                           surface};
  pres.capture.current = {from_c_bool(input->pixels_coherent),
                          from_c_bool(input->pixels_coherent),
                          input->current_sequence,
                          input->previous_present_us +
                              input->interval_us,
                          input->current_index,
                          input->generation,
                          surface};
  pres.generated_surface.owned =
      from_c_bool(input->generated_owned);
  pres.generated_surface.buffer_index = input->generated_index;
  pres.generated_surface.registration_generation =
      input->generation;
  pres.generated_surface.surface = surface;
  pres.own_flip.flip_proven = from_c_bool(input->own_flip_proven);
  pres.own_flip.pacing_proven = from_c_bool(input->pacing_proven);
  pres.own_flip.proof_generation = input->generation;
  pres.own_flip.now_us = input->now_us;
  pres.own_flip.previous_present_us = input->previous_present_us;
  pres.own_flip.generated_present_us =
      input->generated_present_us;
  pres.own_flip.current_present_us = input->current_present_us;
  pres.fallback.plain_flip_fallback_proven =
      from_c_bool(input->fallback_proven);
  pres.fallback.proof_generation = input->generation;
  pres.fallback.fallback_decision_by_us = input->submit_by_us;
  exec.pixels_coherent = from_c_bool(input->pixels_coherent);
  exec.previous = {static_cast<const std::uint32_t*>(
                       input->previous),
                   input->width, input->height, input->pitch};
  exec.current = {static_cast<const std::uint32_t*>(
                      input->current),
                  input->width, input->height, input->pitch};
  exec.generated = {static_cast<std::uint32_t*>(input->generated),
                    input->width, input->height, input->pitch};
  exec.now_us = input->now_us;
  exec.synthesis_cost_us = input->synthesis_cost_us;
  exec.cadence_intervals = input->cadence_intervals;
  exec.cadence_jitter_us = input->cadence_jitter_us;
  // The gate already proved the calibrated cost fits before
  // submit_by, so holding the bridge lock across synthesis
  // is bounded by that same half-interval budget; flip-hook
  // entries try-lock and fail closed meanwhile.
  const std::uint64_t begin_us =
      input->clock_us ? input->clock_us() : 0;
  FrameGenExecutorOutcome outcome;
  const char* detile_blocker = nullptr;
  {
    StateLock lock;
    if (tiled) {
      const std::uint64_t logical_bytes =
          static_cast<std::uint64_t>(input->pitch) *
          input->height * 4u;
      const std::uint64_t raw_bytes =
          display_surface_bytes(raw_surface);
      const DisplayGpuMode gpu = input->layout_neo
                                     ? DisplayGpuMode::neo
                                     : DisplayGpuMode::base;
      if (!fg_scratch_ensure(logical_bytes)) {
        detile_blocker = "fg_synthesis_scratch_unavailable";
      } else if (!display_detile_frame(
                     raw_surface, gpu,
                     static_cast<const std::uint8_t*>(
                         input->previous),
                     raw_bytes, g_state.fg_scratch[0],
                     logical_bytes) ||
                 !display_detile_frame(
                     raw_surface, gpu,
                     static_cast<const std::uint8_t*>(
                         input->current),
                     raw_bytes, g_state.fg_scratch[1],
                     logical_bytes)) {
        detile_blocker = "fg_synthesis_detile_failed";
      } else {
        exec.previous.pixels = g_state.fg_scratch[0];
        exec.current.pixels = g_state.fg_scratch[1];
        exec.generated.pixels = g_state.fg_scratch[2];
      }
    }
    if (!detile_blocker) {
      outcome = frame_generator_executor_execute(
          &g_state.fg_executor, exec);
      if (outcome.synthesized) {
        // Generated frame gets the same own DLSZIKA neural
        // relevance pass as real frames. Logical scratch
        // when tiled; owned generated surface when linear.
        TitleRenderConfig config = render_config_for_title(
            &g_state.configs, kUniversalTitleKey);
        if (config.effects_enabled) {
          std::uint32_t* generated_pixels = tiled
              ? g_state.fg_scratch[2]
              : static_cast<std::uint32_t*>(input->generated);
          DlszikaOwnStats neural_stats{};
          const std::uint64_t neural_pixels =
              dlszika_own_neural_frame(
                  input->pixel_format, generated_pixels,
                  static_cast<std::uint64_t>(input->pitch) *
                      input->height,
                  config.multiplier, &neural_stats);
          if (!neural_pixels ||
              neural_stats.changed == 0) {
            outcome.synthesized = false;
            outcome.may_present_generated = false;
            detile_blocker = "fg_own_neural_failed";
          }
        }
      }
      if (tiled && outcome.synthesized) {
        const std::uint64_t logical_bytes =
            static_cast<std::uint64_t>(input->pitch) *
            input->height * 4u;
        const DisplayGpuMode gpu = input->layout_neo
                                       ? DisplayGpuMode::neo
                                       : DisplayGpuMode::base;
        if (!display_retile_frame(
                raw_surface, gpu, g_state.fg_scratch[2],
                logical_bytes,
                static_cast<std::uint8_t*>(input->generated),
                display_surface_bytes(raw_surface))) {
          // Generated surface untouched (retile validates
          // before storing); synthesized content must not be
          // claimed presentable from scratch.
          outcome.synthesized = false;
          outcome.may_present_generated = false;
          detile_blocker = "fg_synthesis_retile_failed";
        }
      }
    }
  }
  if (detile_blocker) {
    out.blocker = detile_blocker;
    return out;
  }
  const std::uint64_t end_us =
      input->clock_us ? input->clock_us() : 0;
  out.synthesized = to_c_bool(outcome.synthesized);
  // Propagate the executor verdict only: substitute mode
  // with zero presentation blockers and a successful
  // synthesis. Midpoint/blocked/raw paths stay 0.
  out.may_present_generated =
      to_c_bool(outcome.synthesized &&
                outcome.may_present_generated);
  out.presentation_blockers = outcome.blockers;
  out.blocks_total = outcome.stats.blocks_total;
  out.blocks_matched = outcome.stats.blocks_matched;
  out.blocks_fallback = outcome.stats.blocks_fallback;
  if (outcome.synthesized && begin_us && end_us > begin_us)
    out.measured_synthesis_us = end_us - begin_us;
  out.blocker = outcome.synthesized
      ? "none"
      : frame_gen_executor_result_string(outcome.result);
  return out;
}
PneNrFgCalibrationResult pne_nr_runtime_fg_calibrate_cost(
    const PneNrFgCalibrationInput* input) {
  PneNrFgCalibrationResult out{};
  out.blocker = "fg_synthesis_input_missing";
  if (!input) return out;
  const char* gate = pne_fg_calibration_blocker(
      input->substitute_opt_in, input->synthesis_opt_in,
      input->stage1_proven, input->already_calibrated,
      input->width, input->height, input->pitch,
      input->tiling_mode, input->layout_proven);
  if (gate[0] != 'n' || gate[1] != 'o' || gate[2] != 'n' ||
      gate[3] != 'e') {
    out.blocker = gate;
    return out;
  }
  if (!input->previous || !input->current ||
      input->previous == input->current || !input->generated ||
      input->generated == input->previous ||
      input->generated == input->current) {
    out.blocker = "fg_synthesis_previous_frame_missing";
    return out;
  }
  if (!input->clock_us) {
    out.blocker = "fg_synthesis_cost_unproven";
    return out;
  }
  // The exact work the gate budgets: block matching, 500/500
  // weights, zero predictor, plus de-tile/re-tile on tiled
  // storage through the proven layout (the bridge synthesis
  // path's own configuration). Scratch allocation is outside
  // the timed region and reused by synthesis. Content is
  // discarded by the caller; nothing here authorizes
  // presenting it.
  const bool tiled = input->tiling_mode == 0;
  const DisplaySurface raw_surface{input->pixel_format,
                                   input->tiling_mode,
                                   input->width,
                                   input->height,
                                   input->pitch};
  if (tiled && !display_surface_qualified(raw_surface)) {
    out.blocker = "fg_synthesis_tiled_surface_unproven";
    return out;
  }
  A2R10BlockStats stats{};
  A2R10BlockSynthesisRequest request{};
  request.previous = {
      static_cast<const std::uint32_t*>(input->previous),
      input->width, input->height, input->pitch};
  request.current = {
      static_cast<const std::uint32_t*>(input->current),
      input->width, input->height, input->pitch};
  request.output = {
      static_cast<std::uint32_t*>(input->generated),
      input->width, input->height, input->pitch};
  request.previous_weight_permille = 500;
  request.current_weight_permille = 500;
  request.stats = &stats;
  const char* detile_blocker = nullptr;
  std::uint64_t begin_us = 0;
  std::uint64_t end_us = 0;
  A2R10Result result = A2R10Result::ok;
  {
    StateLock lock;
    const std::uint64_t logical_bytes =
        static_cast<std::uint64_t>(input->pitch) *
        input->height * 4u;
    if (tiled && !fg_scratch_ensure(logical_bytes))
      detile_blocker = "fg_synthesis_scratch_unavailable";
    if (!detile_blocker) {
      begin_us = input->clock_us();
      if (tiled) {
        const DisplayGpuMode gpu = input->layout_neo
                                       ? DisplayGpuMode::neo
                                       : DisplayGpuMode::base;
        const std::uint64_t raw_bytes =
            display_surface_bytes(raw_surface);
        if (!display_detile_frame(
                raw_surface, gpu,
                static_cast<const std::uint8_t*>(
                    input->previous),
                raw_bytes, g_state.fg_scratch[0],
                logical_bytes) ||
            !display_detile_frame(
                raw_surface, gpu,
                static_cast<const std::uint8_t*>(input->current),
                raw_bytes, g_state.fg_scratch[1],
                logical_bytes)) {
          detile_blocker = "fg_synthesis_detile_failed";
        } else {
          request.previous.pixels = g_state.fg_scratch[0];
          request.current.pixels = g_state.fg_scratch[1];
          request.output.pixels = g_state.fg_scratch[2];
        }
      }
      if (!detile_blocker) {
        result = a2r10_synthesize_blocks(request);
        if (result == A2R10Result::ok) {
          TitleRenderConfig config = render_config_for_title(
              &g_state.configs, kUniversalTitleKey);
          if (config.effects_enabled &&
              !dlszika_own_neural_frame(
                  input->pixel_format,
                  const_cast<std::uint32_t*>(
                      request.output.pixels),
                  static_cast<std::uint64_t>(input->pitch) *
                      input->height,
                  config.multiplier, nullptr))
            detile_blocker = "fg_own_neural_failed";
        }
        if (tiled && result == A2R10Result::ok &&
            !detile_blocker) {
          const DisplayGpuMode gpu = input->layout_neo
                                         ? DisplayGpuMode::neo
                                         : DisplayGpuMode::base;
          if (!display_retile_frame(
                  raw_surface, gpu, g_state.fg_scratch[2],
                  logical_bytes,
                  static_cast<std::uint8_t*>(input->generated),
                  display_surface_bytes(raw_surface)))
            detile_blocker = "fg_synthesis_retile_failed";
        }
      }
      end_us = input->clock_us();
    }
  }
  if (detile_blocker) {
    out.blocker = detile_blocker;
    return out;
  }
  if (result != A2R10Result::ok || !begin_us ||
      end_us <= begin_us) {
    out.blocker = result != A2R10Result::ok
                      ? a2r10_result_string(result)
                      : "fg_synthesis_cost_unproven";
    return out;
  }
  out.calibrated = 1;
  out.may_present_generated = 0;
  out.blocker = "none";
  out.blocks_total = stats.blocks_total;
  out.blocks_matched = stats.blocks_matched;
  out.blocks_fallback = stats.blocks_fallback;
  out.measured_us = end_us - begin_us;
  return out;
}
}  // extern "C"
