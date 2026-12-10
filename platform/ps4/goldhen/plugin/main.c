// GoldHEN PRX entry point: timing telemetry, read-only
// flip/display probes, and the FPS bubble + image-enhance
// overlay drawn into the captured display buffer behind the
// Up+X toggle. Neural dispatch stays observe-only until
// every preflight gate is proven on device.
#include <Common.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdatomic.h>
#include <pthread.h>
#include <orbis/Pad.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>
#include <orbis/UserService.h>
#include <sys/types.h>
#include <unistd.h>
#include "flip_status_probe.h"
#include "nr_runtime_bridge.h"
#include "plugin_common.h"
#include "telemetry_bridge.h"

#define CAPTURE_DIR "/data/PS4NeuralEngine/captures"
// Max display buffers retained from one registration.
#define PNE_MAX_DISPLAY_BUFFERS 16
// Cap on the flip submit-array walk; over-cap counts are
// reported as truncated, not trusted.
#define PNE_FLIP_SUBMIT_WALK_CAP 1024
// Overlay diagnosis log cadence while the overlay is on.
#define PNE_OVERLAY_LOG_INTERVAL_FLIPS 600
// Height padding allowance for the captured surface byte
// size handed to the bridge (it clamps to the exact padded
// surface size); covers the 128-row tiled height alignment.
#define PNE_DISPLAY_HEIGHT_PAD 128
extern int pne_github_begin_authorization(void);
extern int pne_github_upload_confirmed_log(void);
extern void pne_github_disconnect(void);
attr_public const char *g_pluginName = "ps4_neural_engine";
attr_public const char *g_pluginDesc = "PS4 Neural Engine capture diagnostics";
attr_public const char *g_pluginAuth = "demolidorreddragons";
attr_public u32 g_pluginVersion = 0x00000A01;

int32_t sceGnmSubmitAndFlipCommandBuffers(uint32_t count, void *dcbGpuAddrs[],
 uint32_t *dcbSizesInBytes, void *ccbGpuAddrs[], uint32_t *ccbSizesInBytes,
 uint32_t videoOutHandle, uint32_t displayBufferIndex, uint32_t flipMode, int64_t flipArg);
HOOK_INIT(sceGnmSubmitAndFlipCommandBuffers);
// Forward declaration: HOOK32 in install_hooks_once (lazy,
// below) expands to this symbol, but the hook body is defined
// further down. Same pattern as sceVideoOutRegisterBuffers.
int32_t sceGnmSubmitAndFlipCommandBuffers_hook(uint32_t count,
 void *dcbGpuAddrs[], uint32_t *dcbSizesInBytes,
 void *ccbGpuAddrs[], uint32_t *ccbSizesInBytes,
 uint32_t videoOutHandle, uint32_t displayBufferIndex,
 uint32_t flipMode, int64_t flipArg);
// GPU probe submit symbols as direct imports, same as the
// flip hook above: the plugin already links -lSceGnmDriver
// (Makefile) and that import binding is device-proven (the
// hook fires). Runtime sceKernelLoadStartModule+dlsym on
// "libSceGnmDriver.sprx" resolved 0/3 on device 2026-12-09
// (gpu_probe resolved=0, arena alloc/map=0, cpu_rw=1) while
// the same pattern worked for libSceVideoOut, so the module
// name/load path -- not the symbols (gnmdriver.h declares
// them, hardware_smoke.c links them) -- is the failing step.
// Direct imports remove the module-name guess entirely; if
// the stub lacked a symbol the PRX link would fail in CI,
// before any deploy (fail-closed).
int sceGnmAreSubmitsAllowed(void);
int32_t sceGnmSubmitCommandBuffers(uint32_t count,
 void *const dcbGpuAddrs[], uint32_t *dcbSizesInBytes,
 void *const ccbGpuAddrs[], uint32_t *ccbSizesInBytes);
int sceGnmSubmitDone(void);
// Compute dispatch via driver imports, not hand-encoded PM4:
// the pinned OpenGNM's two encodings disagree (see
// gnm_enhance_dispatch.h). A missing stub export fails the
// PRX link in CI, before deploy -- fail-closed.
int32_t sceGnmSetCsShader(uint32_t *cmdbuf, uint32_t size,
 const uint32_t *cs_regs);
int32_t sceGnmDispatchDirect(uint32_t *cmdbuf, uint32_t size,
 uint32_t threads_x, uint32_t threads_y, uint32_t threads_z,
 uint32_t flags);
// Public shadPS4/OpenOrbis-evidenced PS4 signature and attribute
// layout (pixelFormat, tilingMode 0=tile/1=linear, aspectRatio,
// width, height, pitchInPixel, option, reserved0, reserved1).
typedef struct PneVideoOutBufferAttribute {
 int32_t pixelFormat, tilingMode, aspectRatio;
 uint32_t width, height, pitchInPixel, option, reserved0;
 uint64_t reserved1;
} PneVideoOutBufferAttribute;
typedef int32_t (*PneVideoOutRegisterBuffersFn)(int32_t handle,
 int32_t startIndex, void *const *addresses, int32_t bufferNum,
 const PneVideoOutBufferAttribute *attribute);
// The OpenOrbis libSceVideoOut stub does not export
// sceVideoOutRegisterBuffers, so HOOK32(name) -- which expands
// to (uint64_t)name in the GoldHEN SDK Utilities.h -- fails to
// link with an undefined symbol. Never reference the symbol:
// resolve it at runtime with sceKernelDlsym (declared in
// orbis/libkernel.h, pulled in by Common.h) on the already
// loaded libSceVideoOut module and detour that address
// directly. Fail-closed: if resolution fails, no hook is
// installed and the probe simply never fires.
HOOK_INIT(sceVideoOutRegisterBuffers);
static bool g_display_hook_installed = false;
// sceVideoOutAddFlipEvent resolved from the same module
// (evidenced call sequence in installer/menu_app.cpp):
// the bubble is drawn from a flip-event thread into the
// just-displayed buffer during vblank, like the reference
// GoldHEN overlay plugin, instead of in the submit hook
// into the previously flipped buffer, which races active
// scanout and tears (device artifact 2026-12-09).
typedef int32_t (*PneVideoOutAddFlipEventFn)(
    OrbisKernelEqueue queue, int32_t handle, void *ident);
static PneVideoOutAddFlipEventFn g_add_flip_event = NULL;
// Mirror-image delete, resolved the same way. If it does not
// resolve, a handle change must NOT register a second flip
// event (duplicate events / double draw): the flip thread
// stays on the old registration and the bubble fails closed
// for the new handle instead.
static PneVideoOutAddFlipEventFn g_delete_flip_event = NULL;
// Read-only displayed-buffer identity probe: pinned OpenOrbis
// v0.5.4 VideoOut.h declares sceVideoOutGetFlipStatus(handle,
// OrbisVideoOutFlipStatus*) with currentBuffer/num/flipArg/
// numFlipPending/numGpuFlipPending. The repo never calls it,
// so currentBuffer semantics are unproven on device; resolved
// by dlsym like AddFlipEvent (stub export unproven) and
// sampled only with the explicit probe on (Up+X toggle or
// recording chord) to correlate the
// submitted index/arg against the status sequence. No display
// write derives from it until that correlation is
// device-proven; the bubble stays gated either way.
typedef int32_t (*PneVideoOutGetFlipStatusFn)(
    int32_t handle, OrbisVideoOutFlipStatus *status);
static PneVideoOutGetFlipStatusFn g_get_flip_status = NULL;
int32_t sceVideoOutRegisterBuffers_hook(int32_t handle, int32_t startIndex,
 void *const *addresses, int32_t bufferNum,
 const PneVideoOutBufferAttribute *attribute);
static void install_display_probe_hook(void) {
 int32_t module = (int32_t)sceKernelLoadStartModule("libSceVideoOut.sprx",
  0, NULL, 0, NULL, NULL);
 if (module < 0)
  module = (int32_t)sceKernelLoadStartModule(
   "/system/common/lib/libSceVideoOut.sprx", 0, NULL, 0, NULL, NULL);
 void *address = NULL;
 if (module < 0 ||
     sceKernelDlsym(module, "sceVideoOutRegisterBuffers",
      &address) != 0 || !address) {
  final_printf("display_probe hook unresolved (module=%d)\n", module);
  return;
 }
 Detour_Construct(&Detour_sceVideoOutRegisterBuffers, DetourMode_x32);
 if (!Detour_DetourFunction(&Detour_sceVideoOutRegisterBuffers,
      (uint64_t)address,
      (void *)&sceVideoOutRegisterBuffers_hook)) {
  final_printf("display_probe hook install failed\n");
  return;
 }
 void *flip_event_address = NULL;
 if (sceKernelDlsym(module, "sceVideoOutAddFlipEvent",
      &flip_event_address) == 0 && flip_event_address)
  g_add_flip_event =
      (PneVideoOutAddFlipEventFn)flip_event_address;
 else
  final_printf("flip_event unresolved; bubble fail-closed\n");
 void *delete_flip_event_address = NULL;
 if (sceKernelDlsym(module, "sceVideoOutDeleteFlipEvent",
      &delete_flip_event_address) == 0 &&
     delete_flip_event_address)
  g_delete_flip_event =
      (PneVideoOutAddFlipEventFn)delete_flip_event_address;
 else
  final_printf("flip_event delete unresolved; handle "
   "change fails closed\n");
 void *flip_status_address = NULL;
 if (sceKernelDlsym(module, "sceVideoOutGetFlipStatus",
      &flip_status_address) == 0 && flip_status_address)
  g_get_flip_status =
      (PneVideoOutGetFlipStatusFn)flip_status_address;
 else
  final_printf("flip_status unresolved; identity probe off\n");
 g_display_hook_installed = true;
}
static void remove_display_probe_hook(void) {
 if (!g_display_hook_installed) return;
 UNHOOK(sceVideoOutRegisterBuffers);
 g_display_hook_installed = false;
}
// Lazy detours: NO hook is installed at plugin_load while
// display writes are gated and recording is off. Device
// 2026-12-09: image flickered in the menu even with the
// passthrough hook + anti-spin, so the detour itself is the
// remaining suspect. Hooks install only on an explicit user
// action (recording chord or Up+X ON edge), never at load.
// Trade-off, named: a display registration that happened
// before that action is missed until the title re-registers.
static pthread_mutex_t g_hooks_lock = PTHREAD_MUTEX_INITIALIZER;
static bool g_submit_hook_installed = false;
static void install_hooks_once(const char *why) {
 pthread_mutex_lock(&g_hooks_lock);
 if (!g_submit_hook_installed) {
  HOOK32(sceGnmSubmitAndFlipCommandBuffers);
  g_submit_hook_installed = true;
  install_display_probe_hook();
  final_printf("hooks installed lazily (%s)\n", why);
 }
 pthread_mutex_unlock(&g_hooks_lock);
}
static void remove_hooks(void) {
 pthread_mutex_lock(&g_hooks_lock);
 remove_display_probe_hook();
 if (g_submit_hook_installed) {
  UNHOOK(sceGnmSubmitAndFlipCommandBuffers);
  g_submit_hook_installed = false;
 }
 pthread_mutex_unlock(&g_hooks_lock);
}

// Captured display buffers (first visible effect): addresses +
// attribute from sceVideoOutRegisterBuffers, retained only on
// success; never logged.
//
// Synchronization: one mutex guards the display globals and
// snapshot copies (the old seqlock read non-atomic fields
// racing the writer -- UB in C11 -- and had no writer
// exclusion between register/unload). pthread_mutex is the
// primitive already used in this same PRX (github_client.cpp).
// Writers are exclusive; readers copy a coherent snapshot
// under the lock and draw from the copy, never holding the
// lock across the draw. Lock order is disp -> flip (only
// disp_store/disp_clear nest); no path takes flip -> disp.
static void *g_disp_buffers[PNE_MAX_DISPLAY_BUFFERS];
static PneVideoOutBufferAttribute g_disp_attr;
static int32_t g_disp_handle = 0, g_disp_start = 0, g_disp_num = 0;
static uint64_t g_disp_generation = 0;
static pthread_mutex_t g_disp_lock = PTHREAD_MUTEX_INITIALIZER;
typedef struct PneDispSnapshot {
 void *buffers[PNE_MAX_DISPLAY_BUFFERS];
 PneVideoOutBufferAttribute attr;
 int32_t handle, start, num;
 uint64_t generation;
} PneDispSnapshot;

// Flip-event pairing queue: the flip event carries no
// evidenced buffer index in this repo, so pairing is FIFO --
// the nth event consumes the nth successfully submitted flip
// record (handle/index/frame time/display generation). The
// old code read a single g_last_flipped_index that a later
// submit could advance before the event thread woke, drawing
// into a buffer that was not the one just displayed. Records
// are queued regardless of overlay state and popped even
// when the overlay is off, so toggling cannot desync the
// pairing. Overflow, a stale head record, or a generation/
// handle mismatch latches desync: no draw until the next
// buffer registration (disp_store) or flip-event
// registration resets the queue. Fail-closed over guessing.
#define PNE_FLIP_QUEUE_CAP 8
#define PNE_FLIP_RECORD_MAX_AGE_US 250000
typedef struct PneFlipRecord {
 int32_t handle, index;
 uint32_t frame_us;
 uint64_t generation, submit_us;
} PneFlipRecord;
static PneFlipRecord g_flip_queue[PNE_FLIP_QUEUE_CAP];
static int g_flip_head = 0, g_flip_count = 0;
static bool g_flip_desync = false;
static uint64_t g_last_flip_counter = 0;  // under g_flip_lock
static pthread_mutex_t g_flip_lock = PTHREAD_MUTEX_INITIALIZER;
static void flip_queue_clear_locked(void) {
 g_flip_head = 0; g_flip_count = 0; g_flip_desync = false;
}
static void flip_queue_reset(void) {
 pthread_mutex_lock(&g_flip_lock);
 flip_queue_clear_locked();
 pthread_mutex_unlock(&g_flip_lock);
}
static void flip_queue_desync(void) {
 pthread_mutex_lock(&g_flip_lock);
 g_flip_desync = true; g_flip_head = 0; g_flip_count = 0;
 pthread_mutex_unlock(&g_flip_lock);
}
static void flip_queue_push(const PneFlipRecord *rec) {
 bool overflow = false;
 pthread_mutex_lock(&g_flip_lock);
 if (g_flip_desync) {
  // Dropped until resync; queue stays empty.
 } else if (g_flip_count >= PNE_FLIP_QUEUE_CAP) {
  g_flip_desync = true; g_flip_head = 0; g_flip_count = 0;
  overflow = true;
 } else {
  g_flip_queue[(g_flip_head + g_flip_count) % PNE_FLIP_QUEUE_CAP] =
      *rec;
  ++g_flip_count;
 }
 pthread_mutex_unlock(&g_flip_lock);
 if (overflow)
  final_printf("flip_queue overflow; bubble desync fail-closed\n");
}
static bool flip_queue_pop(PneFlipRecord *out, uint64_t now_us) {
 bool stale = false;
 pthread_mutex_lock(&g_flip_lock);
 if (g_flip_desync || g_flip_count == 0) {
  pthread_mutex_unlock(&g_flip_lock);
  return false;
 }
 *out = g_flip_queue[g_flip_head];
 g_flip_head = (g_flip_head + 1) % PNE_FLIP_QUEUE_CAP;
 --g_flip_count;
 if (now_us && out->submit_us &&
     now_us - out->submit_us > PNE_FLIP_RECORD_MAX_AGE_US) {
  // Head is too old to be the buffer this event displayed
  // (thread stall / coalesced events): pairing is lost.
  g_flip_desync = true; g_flip_head = 0; g_flip_count = 0;
  stale = true;
 }
 pthread_mutex_unlock(&g_flip_lock);
 if (stale)
  final_printf("flip_queue stale; bubble desync fail-closed\n");
 return !stale;
}
static void disp_store(int32_t handle, int32_t start,
 void *const *addresses, int32_t num,
 const PneVideoOutBufferAttribute *attr) {
 pthread_mutex_lock(&g_disp_lock);
 pthread_mutex_lock(&g_flip_lock);
 flip_queue_clear_locked();
 pthread_mutex_unlock(&g_flip_lock);
 for (int32_t i = 0; i < PNE_MAX_DISPLAY_BUFFERS; ++i)
  g_disp_buffers[i] = i < num ? addresses[i] : NULL;
 g_disp_attr = *attr; g_disp_handle = handle;
 g_disp_start = start; g_disp_num = num;
 ++g_disp_generation;
 pthread_mutex_unlock(&g_disp_lock);
}
static void disp_clear(void) {
 pthread_mutex_lock(&g_disp_lock);
 pthread_mutex_lock(&g_flip_lock);
 flip_queue_clear_locked();
 pthread_mutex_unlock(&g_flip_lock);
 for (int i = 0; i < PNE_MAX_DISPLAY_BUFFERS; ++i)
  g_disp_buffers[i] = NULL;
 g_disp_attr = (PneVideoOutBufferAttribute){0};
 g_disp_handle = 0; g_disp_start = 0; g_disp_num = 0;
 ++g_disp_generation;
 pthread_mutex_unlock(&g_disp_lock);
}
static bool disp_snapshot(PneDispSnapshot *out) {
 pthread_mutex_lock(&g_disp_lock);
 for (int i = 0; i < PNE_MAX_DISPLAY_BUFFERS; ++i)
  out->buffers[i] = g_disp_buffers[i];
 out->attr = g_disp_attr;
 out->handle = g_disp_handle;
 out->start = g_disp_start;
 out->num = g_disp_num;
 out->generation = g_disp_generation;
 pthread_mutex_unlock(&g_disp_lock);
 return true;
}
static OrbisPthread g_flip_thread;
static bool g_flip_thread_started = false;
static atomic_uint g_overlay_log_counter = ATOMIC_VAR_INIT(0);
static atomic_bool g_recording = ATOMIC_VAR_INIT(false);
// Flip-status identity probe opt-in from the Up+X ON edge.
// Separate from g_recording: toggle must not start telemetry
// or the full recording path, only post-submit read-only
// flip_status sampling. Cleared on OFF edge and unload.
static atomic_bool g_flip_probe = ATOMIC_VAR_INIT(false);
// Set by the submit hook when it observes
// sceGnmAreSubmitsAllowed()==1 in title context while the
// input-thread probe saw allowed=0; input thread consumes
// it and retries the one-shot probe (bounded, see below).
static atomic_bool g_gpu_probe_retry = ATOMIC_VAR_INIT(false);
static atomic_uint g_gpu_probe_retries = ATOMIC_VAR_INIT(0);
static uint64_t g_load_us = 0;
static atomic_bool g_running = ATOMIC_VAR_INIT(false);
static uint64_t g_frequency = 0;
static OrbisPthread g_input_thread;
static bool g_input_thread_started = false;

// Monotonic us clock for the bridge enhance cap/adaptation.
static uint64_t pne_now_us(void) {
 return g_frequency
     ? sceKernelGetProcessTimeCounter() * 1000000ULL / g_frequency
     : 0;
}

// Read-only flip probe: only size-array values and null
// checks are read; GPU addresses are never dereferenced and
// never logged.
static void probe_flip_submits(uint32_t count, void *dcbGpuAddrs[],
 uint32_t *dcbSizesInBytes, void *ccbGpuAddrs[],
 uint32_t *ccbSizesInBytes, uint32_t videoOutHandle,
 uint32_t displayBufferIndex, uint32_t flipMode, int64_t flipArg) {
 const int truncated = count > PNE_FLIP_SUBMIT_WALK_CAP;
 const uint32_t n = truncated ? 0 : count;
 uint64_t dcb_total = 0, ccb_total = 0;
 uint32_t dcb_max = 0, ccb_max = 0, nulls = 0, zeros = 0;
 for (uint32_t i = 0; i < n; ++i) {
  if (!dcbGpuAddrs || !dcbGpuAddrs[i]) ++nulls;
  if (!ccbGpuAddrs || !ccbGpuAddrs[i]) ++nulls;
  const uint32_t ds = dcbSizesInBytes ? dcbSizesInBytes[i] : 0;
  const uint32_t cs = ccbSizesInBytes ? ccbSizesInBytes[i] : 0;
  if (!ds) ++zeros;
  if (!cs) ++zeros;
  dcb_total += ds; ccb_total += cs;
  if (ds > dcb_max) dcb_max = ds;
  if (cs > ccb_max) ccb_max = cs;
 }
 PneNrFlipProbe probe;
 if (pne_nr_runtime_probe_flip(pne_now_us(), count, dcb_total, dcb_max,
      ccb_total, ccb_max, nulls, zeros, videoOutHandle,
      displayBufferIndex, flipMode, flipArg, truncated, &probe))
  final_printf("flip_probe flips=%llu invalid=%llu count=%u-%u "
   "dcb=%llu-%llu/%u ccb=%llu-%llu/%u null_flips=%llu "
   "zero_flips=%llu trunc=%llu voh=%u/%llu disp_max=%u "
   "disp_mask=%llu disp_repeat=%llu mode=%u/%llu "
   "arg=%lld..%lld/%llu\n",
   (unsigned long long)probe.flips,
   (unsigned long long)probe.invalid_samples,
   probe.submit_count_min, probe.submit_count_max,
   (unsigned long long)probe.dcb_total_min,
   (unsigned long long)probe.dcb_total_max, probe.dcb_max_bytes,
   (unsigned long long)probe.ccb_total_min,
   (unsigned long long)probe.ccb_total_max, probe.ccb_max_bytes,
   (unsigned long long)probe.null_gpu_addr_flips,
   (unsigned long long)probe.zero_size_flips,
   (unsigned long long)probe.truncated_flips,
   probe.video_out_handle_first,
   (unsigned long long)probe.video_out_handle_changes,
   probe.display_index_max,
   (unsigned long long)probe.display_index_mask,
   (unsigned long long)probe.repeated_display_index,
   probe.flip_mode_first,
   (unsigned long long)probe.flip_mode_changes,
   (long long)probe.flip_arg_first, (long long)probe.flip_arg_last,
   (unsigned long long)probe.flip_arg_changes);
}

// No silent gate: while the overlay is on, log the draw
// diagnosis periodically so klog names the blocker.
static void log_overlay_diag(int32_t flip_result, int handle_ok,
 int index_ok, uint32_t displayBufferIndex,
 int32_t disp_start, int32_t disp_num) {
 if (!pne_nr_runtime_overlay_on() ||
     ((atomic_fetch_add(&g_overlay_log_counter, 1) + 1) %
      PNE_OVERLAY_LOG_INTERVAL_FLIPS) != 1)
  return;
 const PneNrOverlayDiag d = pne_nr_runtime_overlay_diag();
 final_printf("overlay_diag reason=%u overlay=%d flip_result=%d "
  "handle_ok=%d index_ok=%d disp=%u/%d+%d score_base=%llu "
  "score_neo=%llu winner=%d streak=%u locked=%d "
  "enhance_px=%u enhance_us=%u budget=%u cursor=%llu "
  "written=%u attempts=%llu drawn=%llu draw_us=%u/%u\n",
  d.reason, d.overlay_on, flip_result, handle_ok, index_ok,
  displayBufferIndex, disp_start, disp_num,
  (unsigned long long)d.score_base,
  (unsigned long long)d.score_neo, d.layout_winner,
  d.layout_streak, d.layout_locked, d.enhance_last_pixels,
  d.enhance_last_us, d.enhance_budget_pixels,
  (unsigned long long)d.enhance_cursor, d.written_last,
  (unsigned long long)d.attempts,
  (unsigned long long)d.drawn_frames, d.draw_last_us,
  d.draw_max_us);
}

// Record the flipped buffer for the flip-event thread.
// No draw here: writing the previously flipped (displayed)
// buffer from the submit hook races active scanout -- the
// bubble at the top-left is written after scanout passed it
// or mid-row, which is the tearing artifact reported on
// device 2026-12-09. The event thread below draws into the
// just-displayed buffer at vblank instead.
static atomic_uint g_flip_status_counter = ATOMIC_VAR_INIT(0);
static PneFlipIdentity g_flip_identity;  // under g_flip_lock
static void flip_identity_reset(void) {
 pthread_mutex_lock(&g_flip_lock);
 g_flip_identity = (PneFlipIdentity){0};
 pthread_mutex_unlock(&g_flip_lock);
}
// Post-submit read-only identity sample. Callers invoke this
// only AFTER HOOK_CONTINUE returned, so no probe work ever
// delays the game's submit. Uses the flip's own
// videoOutHandle: hooks install lazily on the toggle, after
// the title already registered its buffers, so requiring a
// captured registration (the old recording-only gate) meant
// zero samples on device. A matching captured registration
// is logged and index-validated; a missed/mismatched one is
// logged as disp_num=0, never invented. No display-buffer
// read/write, no telemetry.
static void sample_flip_status_probe(int32_t flip_result,
 uint32_t videoOutHandle, uint32_t displayBufferIndex,
 uint32_t flipMode, int64_t flipArg) {
 const int probe_enabled =
     atomic_load_explicit(&g_recording, memory_order_relaxed) ||
     atomic_load_explicit(&g_flip_probe, memory_order_relaxed);
 if (!probe_enabled) return;
 PneDispSnapshot disp;
 const bool have_disp = disp_snapshot(&disp);
 const int registration_matches = have_disp && disp.num > 0 &&
     (int32_t)videoOutHandle == disp.handle;
 const int handle_ok = videoOutHandle != 0;
 const int index_ok = !registration_matches ||
     pne_nr_runtime_bubble_target_index(
         disp.start, disp.num, (int32_t)displayBufferIndex) >= 0;
 // Gate before counter (&& short-circuits): probe-off,
 // failed flip, zero handle, out-of-registration index or
 // unresolved symbol touch neither counter nor klog.
 if (pne_flip_status_probe_gate(probe_enabled, flip_result,
      handle_ok, index_ok, g_get_flip_status != NULL) &&
     pne_flip_status_probe_due(
      atomic_fetch_add(&g_flip_status_counter, 1))) {
  OrbisVideoOutFlipStatus st = {0};
  const int32_t st_result =
      g_get_flip_status((int32_t)videoOutHandle, &st);
  const PneFlipStatusSample sample = {
   st_result,
   displayBufferIndex, flipMode, flipArg,
   registration_matches ? disp.start : 0,
   registration_matches ? disp.num : 0,
   registration_matches ? disp.generation : 0,
   st.currentBuffer, st.num, st.flipArg,
   st.numFlipPending, st.numGpuFlipPending};
  char line[256];
  if (pne_flip_status_format(line, sizeof(line), &sample) > 0)
   final_printf("%s", line);
  pthread_mutex_lock(&g_flip_lock);
  pne_flip_identity_add(&g_flip_identity, &sample);
  const PneFlipIdentity id = g_flip_identity;
  pthread_mutex_unlock(&g_flip_lock);
  if (id.total == PNE_FLIP_IDENTITY_MIN_SAMPLES ||
      id.total == PNE_FLIP_STATUS_BURST_FLIPS)
   final_printf("flip_identity total=%u matches=%u failures=%u "
    "mask=%u max_pending=%d disp_num=%d index_proven=%d "
    "bubble_blocker=%s\n", id.total, id.matches, id.failures,
    id.submitted_mask, id.max_pending, id.disp_num,
    pne_flip_identity_index_proven(&id),
    pne_flip_identity_bubble_blocker(&id));
 }
}
static void record_flip_for_overlay(int32_t flip_result,
 uint32_t videoOutHandle, uint32_t displayBufferIndex,
 uint32_t flipMode, int64_t flipArg) {
 const uint64_t now = sceKernelGetProcessTimeCounter();
 pthread_mutex_lock(&g_flip_lock);
 const uint32_t frame_us = (g_frequency && g_last_flip_counter)
     ? (uint32_t)((now - g_last_flip_counter) * 1000000ULL / g_frequency) : 0;
 g_last_flip_counter = now;
 pthread_mutex_unlock(&g_flip_lock);
 PneDispSnapshot disp;
 const bool have_disp = disp_snapshot(&disp);
 const int handle_ok =
     have_disp && (int32_t)videoOutHandle == disp.handle;
 const int index_ok = have_disp &&
     pne_nr_runtime_bubble_target_index(
         disp.start, disp.num, (int32_t)displayBufferIndex) >= 0;
 // Identity probe (toggle or recording): shared post-submit
 // sampler above; this full path is reached only when
 // recording or display writes are enabled, so no double
 // sample with the gated hook branch.
 sample_flip_status_probe(flip_result, videoOutHandle,
  displayBufferIndex, flipMode, flipArg);
 if (flip_result == 0 && handle_ok && index_ok) {
  // Queue even while the overlay is off: pairing is
  // maintained continuously, toggling cannot desync it.
  const PneFlipRecord rec = {disp.handle,
      (int32_t)displayBufferIndex, frame_us, disp.generation,
      pne_now_us()};
  flip_queue_push(&rec);
 }
 log_overlay_diag(flip_result, handle_ok, index_ok,
  displayBufferIndex, have_disp ? disp.start : 0,
  have_disp ? disp.num : 0);
}

// Flip-event thread: registers for flip events on the
// captured game VideoOut handle (once per handle) and draws
// the bubble into the buffer the event just put on scanout.
// Fail-closed: no resolved AddFlipEvent, no equeue, or a
// rejected registration means no bubble draw at all --
// never a fallback to the tearing submit-hook write.
static void *flip_event_thread(void *arg) {
 (void)arg;
 OrbisKernelEqueue queue = 0;
 int32_t registered_handle = 0;
 // Transient failure retry with backoff (100 ms doubling to
 // 5 s), reset on success: a one-off equeue/registration
 // failure must not kill the bubble until game restart.
 uint32_t backoff_us = 100000;
 uint64_t retry_after_us = 0;
 // Handle we refused to register because the old registration
 // could not be deleted; log once per such handle.
 int32_t blocked_handle = 0;
 while (atomic_load(&g_running)) {
  PneDispSnapshot disp;
  // No flip-event registration before the user toggles the
  // overlay on: plugin load must not touch the VideoOut
  // event subsystem (or draw) while the effect is off.
  // Once registered it stays registered across toggles to
  // avoid churn; the bridge write gate keeps it harmless.
  if (!g_add_flip_event ||
      (registered_handle == 0 &&
       !pne_nr_runtime_overlay_on()) ||
      !disp_snapshot(&disp) || disp.handle <= 0) {
   sceKernelUsleep(100000);
   continue;
  }
  const int32_t handle = disp.handle;
  if (handle != registered_handle) {
   if (pne_now_us() < retry_after_us) {
    sceKernelUsleep(100000);
    continue;
   }
   if (registered_handle != 0) {
    // Deregister the old handle first; never stack a second
    // registration (duplicate events, double draw).
    if (!g_delete_flip_event ||
        g_delete_flip_event(queue, registered_handle,
                            NULL) != 0) {
     if (blocked_handle != handle)
      final_printf("flip_event delete failed old=%d "
       "new=%d; bubble fail-closed\n",
       registered_handle, handle);
     blocked_handle = handle;
     sceKernelUsleep(100000);
     continue;
    }
    registered_handle = 0;
   }
   if (!queue &&
       sceKernelCreateEqueue(&queue, "pne flips") != 0) {
    final_printf("flip_event equeue failed; retrying\n");
    retry_after_us = pne_now_us() + backoff_us;
    if (backoff_us < 5000000u) backoff_us *= 2;
    continue;
   }
   // Pairing starts at registration: drop records submitted
   // before this event registration existed.
   flip_queue_reset();
   if (g_add_flip_event(queue, handle, NULL) != 0) {
    final_printf("flip_event add failed handle=%d; "
     "retrying\n", handle);
    retry_after_us = pne_now_us() + backoff_us;
    if (backoff_us < 5000000u) backoff_us *= 2;
    continue;
   }
   registered_handle = handle;
   blocked_handle = 0;
   backoff_us = 100000;
   retry_after_us = 0;
   final_printf("flip_event registered build=%s\n",
    pne_nr_runtime_build_id());
  }
  OrbisKernelEvent event;
  int out = 0;
  // Bounded wait (100 ms): rechecks g_running/handle changes
  // and lets plugin_unload join this thread instead of
  // blocking forever in the kernel. Timeout type is the
  // libkernel header's OrbisKernelUseconds (microseconds).
  OrbisKernelUseconds timeout_us = 100000;
  const int wait_result =
      sceKernelWaitEqueue(queue, &event, 1, &out, &timeout_us);
  if (wait_result != 0 || out < 1) {
   // Anti-spin for EVERY no-event outcome: a success return
   // with out==0 (timeout semantics are not evidenced in
   // this repo) previously looped with no sleep at all --
   // disp_snapshot/overlay_on mutex churn at full CPU,
   // contending the submit thread's record_flip locks.
   sceKernelUsleep(1000);
   continue;
  }
  // Consume exactly one submitted-flip record per event,
  // even when the overlay is off, so pairing never drifts.
  PneFlipRecord rec;
  if (!flip_queue_pop(&rec, pne_now_us())) continue;
  if (!pne_nr_runtime_overlay_on()) continue;
  // Fresh snapshot for the draw: the registration may have
  // changed while waiting; never draw from torn globals, and
  // never draw a record from a previous registration.
  if (!disp_snapshot(&disp) || disp.handle != registered_handle ||
      rec.handle != registered_handle ||
      rec.generation != disp.generation) {
   flip_queue_desync();
   final_printf("flip_queue generation mismatch; "
    "bubble desync fail-closed\n");
   continue;
  }
  const int32_t rel = pne_nr_runtime_bubble_target_index(
      disp.start, disp.num, rec.index);
  if (rel < 0 || !disp.buffers[rel]) continue;
  (void)pne_nr_runtime_draw_bubble(
   disp.buffers[rel],
   (uint64_t)disp.attr.pitchInPixel *
       (disp.attr.height + PNE_DISPLAY_HEIGHT_PAD) * 4,
   disp.attr.pixelFormat, disp.attr.tilingMode,
   disp.attr.width, disp.attr.height,
   disp.attr.pitchInPixel,
   rec.frame_us, pne_now_us);
 }
 // Thread owns the equeue/event registration: delete both on
 // exit (unload/quit) so nothing fires into unloaded code.
 if (registered_handle != 0) {
  if (!g_delete_flip_event ||
      g_delete_flip_event(queue, registered_handle, NULL) != 0)
   final_printf("flip_event delete on exit failed handle=%d\n",
    registered_handle);
  registered_handle = 0;
 }
 if (queue) {
  if (sceKernelDeleteEqueue(queue) != 0)
   final_printf("flip_event equeue delete failed\n");
  queue = 0;
 }
 return NULL;
}

// Menu app saved profile: read the config store the app
// writes and hand the text to the bridge. Absent/corrupt
// keeps the universal default (fail-closed in the bridge).
#define PNE_CONFIG_PATH "/data/GoldHEN/ps4_neural_engine_config.txt"
static void load_saved_config(void) {
 static char text[8192];
 FILE *f = fopen(PNE_CONFIG_PATH, "rb");
 if (!f) {
  final_printf("config absent, universal default\n");
  return;
 }
 size_t n = fread(text, 1, sizeof(text) - 1, f);
 // Oversize fails closed: a truncated store could parse as a
 // valid partial profile, so never hand a prefix to the
 // bridge. One extra byte distinguishes full-buffer-exact
 // from too-big; a read error also fails closed.
 const bool oversize = n == sizeof(text) - 1 &&
     fgetc(f) != EOF;
 const bool read_error = ferror(f) != 0;
 fclose(f);
 if (oversize || read_error) {
  final_printf("config %s, keeping current profile\n",
   oversize ? "oversize" : "read error");
  return;
 }
 text[n] = 0;
 if (pne_nr_runtime_load_config_text(text, (uint32_t)n))
  final_printf("config loaded entries=%u\n",
   pne_nr_runtime_config_entries());
 else
  final_printf("config corrupt, keeping current profile\n");
}

// GPU enhance dispatch readiness, logged after the probe:
// ready only with zero blockers (probe-proven arena/fence,
// embedded image_enhance .sb, qualified display descriptor,
// proven hook submit). Today it stays gated; CPU enhance
// remains the only write. No dispatch is submitted here.
static void log_gpu_enhance_plan(void) {
 PneDispSnapshot disp;
 if (!disp_snapshot(&disp)) {
  final_printf("gpu_enhance ready=0 blockers=snapshot\n");
  return;
 }
 PneNrGpuEnhancePlan plan;
 (void)pne_nr_runtime_gpu_enhance_plan(disp.attr.pixelFormat,
  disp.attr.tilingMode, disp.attr.width, disp.attr.height,
  disp.attr.pitchInPixel, &plan);
 final_printf("gpu_enhance ready=%d blockers=%u groups=%ux%u "
  "pixels=%llu\n", plan.ready, plan.blockers, plan.groups_x,
  plan.groups_y, (unsigned long long)plan.pixel_count);
}

// Minimal GPU proof probe (gnm_gpu_probe.h): one-shot from
// the input thread on the Up+X ON edge, never in the flip
// hook. Uses the direct GNM submit imports above (runtime
// module/dlsym resolution resolved 0/3 on device), allocates/maps
// one garlic arena (hardware_smoke.c pattern), submits a
// fence-only DCB of our own and polls the EOP label with a
// bounded wait. No shader dispatch, no title/display buffer
// access; the DCB writes only our own label. The arena is
// retained for the process lifetime: after a label timeout
// the GPU write may still land, so freeing it is unsafe.
// Constants mirror gnm_gpu_probe.h.
#define PNE_GPU_PROBE_ARENA_BYTES (2u * 1024u * 1024u)
#define PNE_GPU_PROBE_ARENA_ALIGN (2u * 1024u * 1024u)
#define PNE_GPU_PROBE_MEMORY_TYPE 3 /* WC_GARLIC */
#define PNE_GPU_PROBE_PROTECTION 0x33 /* CPU R/W + GPU R/W */
#define PNE_GPU_PROBE_POLL_LIMIT_US 200000u
#define PNE_GPU_PROBE_CPU_PATTERN 0x504e4547u /* "PNEG" */
static void *g_gpu_probe_arena = NULL;
// AreSubmitsAllowed sampled in the title submit-hook context
// (every 60th flip) vs the input thread that runs the probe:
// device allowed=0 came from the input thread at one instant;
// these counters prove whether the answer is contextual.
static atomic_uint g_hook_allowed_samples = ATOMIC_VAR_INIT(0);
static atomic_uint g_hook_allowed_ones = ATOMIC_VAR_INIT(0);
static atomic_uint g_hook_allowed_counter = ATOMIC_VAR_INIT(0);

static void run_gpu_probe(void) {
 if (!pne_nr_runtime_gpu_probe_begin()) return;
 PneNrGpuProbeResult r = {0};
 r.alloc_result = r.map_result = r.submit_result =
  r.submit_done_result = PNE_NR_GPU_PROBE_STEP_NOT_RUN;
 const uint64_t start_us = pne_now_us();
 // Direct imports (see declarations above): reaching here
 // means the loader bound all three, so the mask is full.
 // Log the names so klog proves which path ran; a missing
 // export would have failed the PRX link/load, not here.
 r.resolved_mask = 7u;
 final_printf("gpu_probe symbols=linked "
  "sceGnmAreSubmitsAllowed sceGnmSubmitCommandBuffers "
  "sceGnmSubmitDone\n");
 // Poll briefly instead of trusting one instant on the
 // input thread; still submit only on a positive answer,
 // rechecked immediately before the submit below.
 unsigned allowed_samples = 0;
 r.submits_allowed = 0;
 while (allowed_samples < 50) {
  r.submits_allowed = sceGnmAreSubmitsAllowed();
  ++allowed_samples;
  if (r.submits_allowed == 1) break;
  sceKernelUsleep(5000);
 }
 if (g_gpu_probe_arena) {
  // Retry after allowed!=1 reuses the retained arena;
  // allocating a fresh 2 MiB per retry would leak it.
  r.alloc_result = 0;
  r.map_result = 0;
 } else {
  off_t direct = -1;
  r.alloc_result = sceKernelAllocateDirectMemory(0,
   (off_t)sceKernelGetDirectMemorySize(),
   PNE_GPU_PROBE_ARENA_BYTES, PNE_GPU_PROBE_ARENA_ALIGN,
   PNE_GPU_PROBE_MEMORY_TYPE, &direct);
  if (r.alloc_result == 0)
   r.map_result = sceKernelMapDirectMemory(&g_gpu_probe_arena,
    PNE_GPU_PROBE_ARENA_BYTES, PNE_GPU_PROBE_PROTECTION, 0,
    direct, PNE_GPU_PROBE_ARENA_ALIGN);
 }
 if (r.map_result == 0 && g_gpu_probe_arena) {
  uint32_t *pattern = (uint32_t *)((uint8_t *)g_gpu_probe_arena +
   4096);
  *pattern = PNE_GPU_PROBE_CPU_PATTERN;
  r.cpu_rw_ok = *pattern == PNE_GPU_PROBE_CPU_PATTERN;
  r.arena_base = (uint64_t)(uintptr_t)g_gpu_probe_arena;
  volatile uint64_t *label = (volatile uint64_t *)
   ((uint8_t *)g_gpu_probe_arena + PNE_GPU_PROBE_ARENA_BYTES -
    sizeof(uint64_t));
  *label = 0;
  uint32_t *dcb = (uint32_t *)g_gpu_probe_arena;
  // Submit only on a positive AreSubmitsAllowed answer; any
  // other value leaves submit/done NOT_RUN and the verdict
  // names submits_not_allowed instead of risking the queue.
  if (r.cpu_rw_ok && r.submits_allowed == 1 &&
      (r.submits_allowed = sceGnmAreSubmitsAllowed()) == 1 &&
      pne_nr_runtime_gpu_probe_build_dcb(
       (uint64_t)(uintptr_t)label, dcb)) {
   void *dcb_addrs[1] = {g_gpu_probe_arena};
   uint32_t dcb_sizes[1] = {6u * sizeof(uint32_t)};
   r.submit_result =
    sceGnmSubmitCommandBuffers(1, dcb_addrs, dcb_sizes,
     NULL, NULL);
   if (r.submit_result == 0) {
    r.submit_done_result = sceGnmSubmitDone();
    // Poll deadline from the submit, not from start_us: the
    // AreSubmitsAllowed poll above can run 50x5 ms = 250 ms,
    // longer than the 200 ms label limit, which would exit
    // this loop before the fence could land.
    const uint64_t submit_us = pne_now_us();
    while (!r.label_seen &&
           pne_now_us() - submit_us < PNE_GPU_PROBE_POLL_LIMIT_US) {
     if (*label != 0) r.label_seen = 1;
     else sceKernelUsleep(1000);
    }
    if (*label != 0) r.label_seen = 1;
   }
  }
 }
 r.elapsed_us = (uint32_t)(pne_now_us() - start_us);
 const uint32_t blockers = pne_nr_runtime_gpu_probe_report(&r);
 final_printf("gpu_probe resolved=%u allowed=%d alloc=%d "
  "map=%d cpu_rw=%d submit=%d done=%d label=%d "
  "elapsed_us=%u blockers=%u submit_blockers=%u "
  "allowed_samples=%u hook_allowed=%u/%u\n",
  r.resolved_mask, r.submits_allowed, r.alloc_result,
  r.map_result, r.cpu_rw_ok, r.submit_result,
  r.submit_done_result, r.label_seen, r.elapsed_us, blockers,
  pne_nr_runtime_submit_blockers(), allowed_samples,
  atomic_load(&g_hook_allowed_ones),
  atomic_load(&g_hook_allowed_samples));
}

// First real compute dispatch: image_enhance on a 64x64
// surface in our own arena (gnm_enhance_dispatch.h), never
// the display buffer. One-shot, only after the fence probe
// proved arena+submit+fence in this load; CPU-verified
// against the reference and logged. DCB layout: driver
// SetCsShader (25) + user-data SET_SH_REG (10) + driver
// DispatchDirect (12) + proven EOP fence (6) = 53 dwords.
static void run_gpu_enhance_selftest(void) {
 if (!g_gpu_probe_arena) return;
 // Check submits-allowed BEFORE prepare: prepare latches
 // the one-shot attempted flag, so discovering allowed!=1
 // afterwards would burn the only self-test for this load.
 // Unlatched here, the next ON edge retries.
 if (sceGnmAreSubmitsAllowed() != 1) {
  final_printf("gpu_enhance_selftest skipped=not_allowed\n");
  return;
 }
 PneNrGpuEnhanceSelfTest t;
 if (!pne_nr_runtime_gpu_enhance_selftest_prepare(
      (uint64_t)(uintptr_t)g_gpu_probe_arena, &t)) {
  // arena_hi != 0 names the >=4 GiB table-address failure
  // (32-bit user SGPR) instead of hiding it behind "gate".
  final_printf("gpu_enhance_selftest skipped=gate arena_hi=%u\n",
   (uint32_t)((uint64_t)(uintptr_t)g_gpu_probe_arena >> 32));
  return;
 }
 uint8_t *arena = (uint8_t *)g_gpu_probe_arena;
 memcpy(arena + t.code_offset, t.code_data, t.code_bytes);
 memcpy(arena + t.table_offset, t.descriptor,
  sizeof(t.descriptor));
 uint32_t *surface =
  (uint32_t *)(arena + t.surface_offset);
 pne_nr_runtime_gpu_enhance_selftest_fill(surface);
 volatile uint64_t *label = (volatile uint64_t *)
  (arena + PNE_GPU_PROBE_ARENA_BYTES - sizeof(uint64_t));
 *label = 0;
 uint32_t *dcb = (uint32_t *)arena;
 int32_t set_result = sceGnmSetCsShader(dcb, 25,
  t.stage_registers);
 memcpy(dcb + 25, t.user_data_dcb, sizeof(t.user_data_dcb));
 int32_t dispatch_result = sceGnmDispatchDirect(dcb + 35, 12,
  t.groups_x, t.groups_y, 1, 0);
 const int fence_ok = pne_nr_runtime_gpu_probe_build_dcb(
  (uint64_t)(uintptr_t)label, dcb + 47);
 // Diagnostic only (submitted bytes unchanged): dump the
 // driver-encoded SetCsShader head/tail and the full
 // DispatchDirect packet, so klog proves the real packet
 // sizes/dims (groups vs total threads, NUM_THREAD rewrite)
 // even when the surface verify only reports mismatches.
 final_printf("gpu_enhance_encode set0=%08x set24=%08x "
  "disp=%08x %08x %08x %08x %08x %08x %08x %08x %08x %08x "
  "%08x %08x\n", dcb[0], dcb[24], dcb[35], dcb[36], dcb[37],
  dcb[38], dcb[39], dcb[40], dcb[41], dcb[42], dcb[43],
  dcb[44], dcb[45], dcb[46]);
 int32_t submit_result = PNE_NR_GPU_PROBE_STEP_NOT_RUN;
 int32_t done_result = PNE_NR_GPU_PROBE_STEP_NOT_RUN;
 int label_seen = 0;
 const uint64_t start_us = pne_now_us();
 if (set_result == 0 && dispatch_result == 0 && fence_ok &&
     sceGnmAreSubmitsAllowed() == 1) {
  void *dcb_addrs[1] = {g_gpu_probe_arena};
  uint32_t dcb_sizes[1] = {53u * sizeof(uint32_t)};
  submit_result = sceGnmSubmitCommandBuffers(1, dcb_addrs,
   dcb_sizes, NULL, NULL);
  if (submit_result == 0) {
   done_result = sceGnmSubmitDone();
   while (!label_seen &&
          pne_now_us() - start_us < PNE_GPU_PROBE_POLL_LIMIT_US) {
    if (*label != 0) label_seen = 1;
    else sceKernelUsleep(1000);
   }
   if (*label != 0) label_seen = 1;
  }
 }
 uint32_t first_index = 0, first_expected = 0, first_got = 0;
 const uint32_t mismatches = label_seen
  ? pne_nr_runtime_gpu_enhance_selftest_verify(surface,
     &first_index, &first_expected, &first_got)
  : t.pixel_count;
 final_printf("gpu_enhance_selftest set=%d dispatch=%d "
  "submit=%d done=%d label=%d pixels=%u mismatches=%u "
  "first=%u expected=%08x got=%08x elapsed_us=%u\n",
  set_result, dispatch_result, submit_result, done_result,
  label_seen, t.pixel_count, mismatches, first_index,
  first_expected, first_got,
  (uint32_t)(pne_now_us() - start_us));
}

int32_t sceGnmSubmitAndFlipCommandBuffers_hook(uint32_t count, void *dcbGpuAddrs[],
 uint32_t *dcbSizesInBytes, void *ccbGpuAddrs[], uint32_t *ccbSizesInBytes,
 uint32_t videoOutHandle, uint32_t displayBufferIndex, uint32_t flipMode, int64_t flipArg) {
 // True observe-only passthrough while display writes are
 // gated and telemetry recording is off: NO per-flip work
 // before the game's own submit (no bridge locks, submit-array
 // walk, AreSubmitsAllowed sampling, queueing or klog).
 // Device 2026-12-09: that work ran on every flip ahead of
 // HOOK_CONTINUE and the image flickered with the fan up,
 // for a bubble that cannot draw. The one-shot GPU probe /
 // self-test runs on the input thread at the toggle edge and
 // needs none of this. Recording (explicit user opt-in
 // diagnostics) re-enables the full path below. The Up+X
 // flip probe is narrower: submit FIRST via HOOK_CONTINUE,
 // then one read-only flip_status sample (burst-then-sparse)
 // with the flip's own handle -- no telemetry, no submit
 // walk, no display access, nothing before the submit.
 if (!PNE_NR_CPU_DISPLAY_WRITE_ENABLED &&
     !atomic_load_explicit(&g_recording, memory_order_relaxed)) {
  int32_t flip_result = HOOK_CONTINUE(sceGnmSubmitAndFlipCommandBuffers,
   int32_t(*)(uint32_t,void**,uint32_t*,void**,uint32_t*,uint32_t,uint32_t,uint32_t,int64_t),
   count,dcbGpuAddrs,dcbSizesInBytes,ccbGpuAddrs,ccbSizesInBytes,videoOutHandle,displayBufferIndex,flipMode,flipArg);
  if (atomic_load_explicit(&g_flip_probe, memory_order_relaxed)) {
   sample_flip_status_probe(flip_result, videoOutHandle,
    displayBufferIndex, flipMode, flipArg);
   // allowed=0 diagnosis: hook_allowed counters previously
   // sampled only in the recording full path, so gated
   // toggles always logged hook_allowed=0/0 and proved
   // nothing about context. Sample post-submit, sparse
   // (1/16 flips, after HOOK_CONTINUE): if title context
   // sees allowed==1, ask the input thread to retry the
   // probe then; never submit from this hook.
   if ((atomic_fetch_add(&g_hook_allowed_counter, 1) % 16u) == 0) {
    atomic_fetch_add(&g_hook_allowed_samples, 1);
    if (sceGnmAreSubmitsAllowed() == 1) {
     atomic_fetch_add(&g_hook_allowed_ones, 1);
     atomic_store_explicit(&g_gpu_probe_retry, true,
      memory_order_relaxed);
    }
   }
  }
  return flip_result;
 }
 if (atomic_load_explicit(&g_recording, memory_order_relaxed))
  pne_telemetry_on_present(sceKernelGetProcessTimeCounter(), g_frequency, 0, displayBufferIndex);
 // Host-contract verdict only; no neural dispatch exists
 // yet, so the result is observe-only until every preflight
 // gate is proven on device. Title key 0 = unknown title for
 // neural planning; the overlay effect uses the universal
 // default profile inside the bridge.
 (void)pne_nr_runtime_on_flip(sceKernelGetProcessTimeCounter(),
  g_frequency, displayBufferIndex, count,
  atomic_load_explicit(&g_recording, memory_order_relaxed) ? 1 : 0, 0);
 if ((atomic_fetch_add(&g_hook_allowed_counter, 1) % 60u) == 0) {
  atomic_fetch_add(&g_hook_allowed_samples, 1);
  if (sceGnmAreSubmitsAllowed() == 1)
   atomic_fetch_add(&g_hook_allowed_ones, 1);
 }
 probe_flip_submits(count, dcbGpuAddrs, dcbSizesInBytes, ccbGpuAddrs,
  ccbSizesInBytes, videoOutHandle, displayBufferIndex, flipMode,
  flipArg);
 int32_t flip_result = HOOK_CONTINUE(sceGnmSubmitAndFlipCommandBuffers,
  int32_t(*)(uint32_t,void**,uint32_t*,void**,uint32_t*,uint32_t,uint32_t,uint32_t,int64_t),
  count,dcbGpuAddrs,dcbSizesInBytes,ccbGpuAddrs,ccbSizesInBytes,videoOutHandle,displayBufferIndex,flipMode,flipArg);
 record_flip_for_overlay(flip_result, videoOutHandle,
  displayBufferIndex, flipMode, flipArg);
 return flip_result;
}

int32_t sceVideoOutRegisterBuffers_hook(int32_t handle, int32_t startIndex,
 void *const *addresses, int32_t bufferNum,
 const PneVideoOutBufferAttribute *attribute) {
 int32_t result = HOOK_CONTINUE(sceVideoOutRegisterBuffers,
  PneVideoOutRegisterBuffersFn,
  handle,startIndex,addresses,bufferNum,attribute);
 if (result == 0 && addresses && attribute && bufferNum > 0 &&
     bufferNum <= PNE_MAX_DISPLAY_BUFFERS && startIndex >= 0) {
  disp_store(handle, startIndex, addresses, bufferNum,
   attribute);
 }
 // Gated + not recording: registration bookkeeping above is
 // rare and cheap; skip the probe/log entirely.
 if (!PNE_NR_CPU_DISPLAY_WRITE_ENABLED &&
     !atomic_load_explicit(&g_recording, memory_order_relaxed))
  return result;
 // Read-only probe: count nulls only, never log addresses.
 uint32_t nulls = 0;
 if (addresses && bufferNum > 0 &&
     bufferNum <= PNE_MAX_DISPLAY_BUFFERS)
  for (int32_t i = 0; i < bufferNum; ++i) if (!addresses[i]) ++nulls;
 PneNrDisplayBufferProbe probe;
 if (pne_nr_runtime_probe_display_buffers(handle,startIndex,bufferNum,
      nulls, attribute != NULL,
      attribute ? attribute->pixelFormat : 0,
      attribute ? attribute->tilingMode : 0,
      attribute ? attribute->aspectRatio : 0,
      attribute ? attribute->width : 0,
      attribute ? attribute->height : 0,
      attribute ? attribute->pitchInPixel : 0,
      attribute ? attribute->option : 0, result, &probe))
  final_printf("display_probe regs=%llu invalid=%llu failed=%llu "
   "changes=%llu handle=%d start=%d num=%d nulls=%u fmt=%d "
   "tiling=%d aspect=%d %ux%u pitch=%u option=%u result=%d\n",
   (unsigned long long)probe.registrations,
   (unsigned long long)probe.invalid,
   (unsigned long long)probe.failed,
   (unsigned long long)probe.attribute_changes,
   handle,startIndex,bufferNum,nulls,
   attribute ? attribute->pixelFormat : 0,
   attribute ? attribute->tilingMode : 0,
   attribute ? attribute->aspectRatio : 0,
   attribute ? attribute->width : 0,
   attribute ? attribute->height : 0,
   attribute ? attribute->pitchInPixel : 0,
   attribute ? attribute->option : 0, result);
 return result;
}
static int open_pad(void) {
 int32_t user = 0;
 if (sceUserServiceGetInitialUser(&user) < 0) return 0;
 int h = scePadOpen(user, 0, 0, 0);
 if (h == ORBIS_PAD_ERROR_ALREADY_OPENED) h = scePadGetHandle(user, 0, 0);
 return h > 0 ? h : 0;
}

static void *input_thread(void *arg) {
 (void)arg;
 // Interruptible startup delay: unload joins this thread and
 // must not wait out a blind sleep. 20 s (was 5 s) is a
 // flicker A/B diagnostic, not a proven fix: device
 // 2026-12-10 flicker before the game menu persisted after
 // the loading toast was removed, with no hooks/display
 // writes at load. Remaining load-time suspects are this
 // thread's UserService/Pad init landing inside the HDR10
 // transition. Deferring past it + timestamped klog below
 // separates "pad init during HDR switch" from "plugin load
 // itself"; toggle is unavailable for the first 20 s.
 for (int i = 0; i < 400 && atomic_load(&g_running); ++i)
  sceKernelUsleep(50000);
 if (!atomic_load(&g_running)) return NULL;
 final_printf("input_init begin load_offset_us=%llu\n",
  (unsigned long long)(pne_now_us() - g_load_us));
 OrbisUserServiceInitializeParams params = {0};
 params.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
 (void)sceUserServiceInitialize(&params);
 final_printf("input_init user_service load_offset_us=%llu\n",
  (unsigned long long)(pne_now_us() - g_load_us));
 if (scePadInit() < 0) {
  NotifyStatic(TEX_ICON_SYSTEM, "PNE: controller initialization failed");
  atomic_store(&g_running, false);
  return NULL;
 }
 final_printf("input_init pad load_offset_us=%llu\n",
  (unsigned long long)(pne_now_us() - g_load_us));
 bool was_down = false, auth_was_down = false, upload_was_down = false, disconnect_was_down = false;
 bool nr_combo_was_down = false;
 bool pad_was_connected = false;
 int handle = 0;
 int pad_open_backoff_polls = 0;
 int combo_settle_polls = 0;
 while (atomic_load(&g_running)) {
  // Pad-open retry backoff (~1 s): reopening every 50 ms
  // poll when no pad is available is pure load.
  if (handle <= 0 && pad_open_backoff_polls-- <= 0) {
   handle = open_pad();
   if (handle <= 0) pad_open_backoff_polls = 20;
  }
  OrbisPadData data = {0};
  if (handle > 0 && scePadReadState(handle, &data) == 0 && data.connected) {
   pad_was_connected = true;
   const uint32_t toggle = ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_TRIANGLE;
   const bool down = (data.buttons & toggle) == toggle;
   if (down && !was_down) {
    if (!atomic_load(&g_recording)) {
     install_hooks_once("recording");
     if (pne_telemetry_start(CAPTURE_DIR)) {
      atomic_store(&g_flip_status_counter, 0);
      atomic_store(&g_recording, true);
      NotifyStatic(TEX_ICON_SYSTEM, "PNE: capture started");
     } else NotifyStatic(TEX_ICON_SYSTEM, "PNE: capture start failed");
    } else {
     atomic_store(&g_recording, false);
     pne_telemetry_stop();
     NotifyStatic(TEX_ICON_SYSTEM, "PNE: logs saved locally");
    }
   }
   was_down = down;
   const uint32_t disconnect_chord = ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_L1 |
    ORBIS_PAD_BUTTON_R3 | ORBIS_PAD_BUTTON_CIRCLE;
   const bool disconnect_down = (data.buttons & disconnect_chord) == disconnect_chord;
   if (disconnect_down && !disconnect_was_down) {
    pne_github_disconnect();
    NotifyStatic(TEX_ICON_SYSTEM, "PNE: GitHub desconectado; token removido da memoria");
   }
   disconnect_was_down = disconnect_down;

   const uint32_t auth_chord = ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_CIRCLE;
   const bool auth_down = (data.buttons & auth_chord) == auth_chord;
   if (auth_down && !auth_was_down && !disconnect_down) {
    if (pne_github_begin_authorization()) NotifyStatic(TEX_ICON_SYSTEM, "PNE: abra a URL e informe o codigo GitHub");
    else NotifyStatic(TEX_ICON_SYSTEM, "PNE: nao foi possivel iniciar OAuth");
   }
   // The disconnect chord contains the authorization chord. Keep the latter
   // latched until all buttons are released, preventing accidental OAuth start
   // when R3 is released while L3+L1+Circle remain held.
   auth_was_down = auth_down || disconnect_down;
   const uint32_t upload_chord = ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_CROSS;
   const bool upload_down = (data.buttons & upload_chord) == upload_chord;
   if (upload_down && !upload_was_down) {
    int upload_action = pne_github_upload_confirmed_log();
    if (upload_action == 2) { /* Detailed batch preview notification was already sent. */ }
    else if (upload_action == 1) NotifyStatic(TEX_ICON_SYSTEM, "PNE: envio iniciado; resultado sera notificado");
    else NotifyStatic(TEX_ICON_SYSTEM, "PNE: autorize, verifique o lote ou aguarde o envio atual");
   }
   upload_was_down = upload_down;
   // Neural toggle combo chosen by Deniz: D-pad Up + Cross (X), plain press. (The earlier Right + Options combo
   // conflicted on device: Options opens the God of War
   // Ragnarok menu.) Constants from OpenOrbis orbis/Pad.h
   // (same header as the chords above). Fail-closed: the bridge
   // only enables neural planning when every preflight gate is
   // green; today it stays observe-only. Validate the new combo
   // against the title's own bindings on device.
   const uint32_t nr_combo = ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_CROSS;
   const bool nr_combo_down = (data.buttons & nr_combo) == nr_combo;
   // Sample every poll (50 ms), not only on level change:
   // the bridge debounce (150 ms) can ignore a fast release,
   // and only repeated samples let it accept the release
   // instead of latching combo_down forever.
   // Idle skip: only sample the bridge while the combo is
   // held or for a few polls after a level change (debounce
   // settle). Sampling every 50 ms forever takes the bridge
   // state lock for no state change.
   if (nr_combo_down != nr_combo_was_down)
    combo_settle_polls = 6;
   if (nr_combo_down || combo_settle_polls > 0) {
    if (combo_settle_polls > 0) --combo_settle_polls;
    const uint32_t flags = pne_nr_runtime_combo_sample(
        nr_combo_down ? 1 : 0, pne_now_us());
    if (nr_combo_down != nr_combo_was_down ||
        (flags & PNE_NR_FLAG_CHANGED))
     final_printf("overlay_toggle held=%d flags=%u build=%s\n",
        nr_combo_down ? 1 : 0, flags,
        pne_nr_runtime_build_id());
    if (flags & PNE_NR_FLAG_CHANGED)
     // Honest label: display write is gated until buffer
     // identity is proven, so ON means probe/diag only --
     // no bubble will appear and the image stays untouched.
     NotifyStatic(TEX_ICON_SYSTEM, (flags & PNE_NR_FLAG_OVERLAY_ON)
        ? "PNE: probe ON (bubble gated)" : "PNE: probe OFF");
    // One-shot GPU proof on the ON edge, here on the input
    // thread (never in the flip hook); later toggles no-op.
    if ((flags & PNE_NR_FLAG_CHANGED) &&
        !(flags & PNE_NR_FLAG_OVERLAY_ON))
     atomic_store(&g_flip_probe, false);
    if ((flags & PNE_NR_FLAG_CHANGED) &&
        (flags & PNE_NR_FLAG_OVERLAY_ON)) {
     // Probe on BEFORE hooks install, counter reset so the
     // burst sequence starts at the first gated flip.
     atomic_store(&g_flip_status_counter, 0);
     flip_identity_reset();
     atomic_store(&g_gpu_probe_retry, false);
     atomic_store(&g_gpu_probe_retries, 0);
     atomic_store(&g_flip_probe, true);
     install_hooks_once("toggle-on");
     load_saved_config();
     (void)pne_nr_runtime_prepare();
     run_gpu_probe();
     run_gpu_enhance_selftest();
     log_gpu_enhance_plan();
    }
   }
   nr_combo_was_down = nr_combo_down;
   const uint32_t quit = ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3 |
    ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1 | ORBIS_PAD_BUTTON_SQUARE;
   if ((data.buttons & quit) == quit) {
    atomic_store(&g_flip_probe, false);
    pne_nr_runtime_force_off();
    atomic_store(&g_running, false);
   }
  } else {
   if (pad_was_connected) {
    // Tell the bridge the combo is released; zeroing only
    // the local latch desynced its combo_down. Overlay
    // intent is preserved across a pad disconnect.
    (void)pne_nr_runtime_combo_sample(0, pne_now_us());
    pad_was_connected = false;
   }
   was_down = auth_was_down = upload_was_down = disconnect_was_down = false;
   nr_combo_was_down = false;
   if (handle > 0) handle = 0;
  }
  // Bounded GPU probe retry requested by the submit hook
  // observing allowed==1 in title context. Runs here, never
  // in the hook; gate rearms only when nothing submitted.
  if (atomic_exchange(&g_gpu_probe_retry, false) &&
      pne_nr_runtime_overlay_on() &&
      atomic_fetch_add(&g_gpu_probe_retries, 1) < 3u) {
   final_printf("gpu_probe retry hook_allowed=%u/%u\n",
    atomic_load(&g_hook_allowed_ones),
    atomic_load(&g_hook_allowed_samples));
   run_gpu_probe();
   run_gpu_enhance_selftest();
   log_gpu_enhance_plan();
  }
  sceKernelUsleep(50000);
 }
 atomic_store(&g_flip_probe, false);
 if (atomic_exchange(&g_recording, false)) pne_telemetry_stop();
 return NULL;
}

s32 attr_public plugin_load(s32 argc, const char *argv[]) {
 (void)argc; (void)argv;
 // Load proof FIRST: if this never appears, GoldHEN did not
 // load the PRX (registration/loader/imports), not a combo bug.
 final_printf("plugin_load entered build=%s\n",
  pne_nr_runtime_build_id());
 // No visual loading notification: device 2026-12-09 the
 // screen flickered 10-15 s at plugin loading during the
 // HDR10 transition, with no hooks/display writes at load.
 // The toast is the remaining load-time visual suspect;
 // klog above is the load proof, failure toasts stay.
 atomic_store(&g_flip_probe, false);
 atomic_store(&g_gpu_probe_retry, false);
 g_frequency = sceKernelGetProcessTimeCounterFrequency();
 g_load_us = pne_now_us();
 if (!g_frequency) {
  NotifyStatic(TEX_ICON_SYSTEM, "PNE: load failed (timer)");
  return -1;
 }
 // Bridge starts fail-closed: only "plugin loaded" is evidenced
 // here; firmware/adapter/readback/backend/hashes/activation
 // stay unproven until device evidence sets them.
 disp_clear();
 g_input_thread_started = false;
 g_flip_thread_started = false;
 pne_nr_runtime_reset();
 pne_nr_runtime_set_preflight(1, 0, 0, 0, 0, 0, 0, 0);
 // Load stays inert while gated: no detour hooks, no config
 // file IO, no .sb prepare, no telemetry/GitHub thread. Only
 // the input thread (20 Hz pad poll, needed to see Up+X).
 // Config + prepare + hooks happen on the toggle ON edge.
 atomic_store(&g_running, true);
 final_printf("hooks deferred until recording/toggle\n");
 if (scePthreadCreate(&g_input_thread, NULL, input_thread, NULL, "pne_input") != 0) {
  NotifyStatic(TEX_ICON_SYSTEM, "PNE: load failed (input thread)");
  atomic_store(&g_running, false);
  pne_nr_runtime_force_off();
  disp_clear();
  return -1;
 }
 g_input_thread_started = true;
 // No flip-event thread at all while display writes are
 // gated: it would wake on every flip event (and, if
 // WaitEqueue returns early, spin) to draw a bubble that is
 // fail-closed. Zero threads beyond input = zero wakeups.
 if (!PNE_NR_CPU_DISPLAY_WRITE_ENABLED) {
  g_flip_thread_started = false;
  final_printf("flip_event thread gated off (display "
   "identity unproven)\n");
 } else if (scePthreadCreate(&g_flip_thread, NULL,
      flip_event_thread, NULL, "pne_flip") == 0)
  g_flip_thread_started = true;
 else
  final_printf("flip_event thread failed; bubble off\n");
 return 0;
}

s32 attr_public plugin_unload(s32 argc, const char *argv[]) {
 (void)argc; (void)argv;
 // Stop new work first, then join BOTH threads before
 // resetting shared state: the flip thread deletes its flip
 // event + equeue on exit (bounded 100 ms wait), the input
 // thread stops sampling. Previously the flip thread was
 // never stopped/joined and its equeue/event leaked into
 // unloaded code.
 atomic_store(&g_flip_probe, false);
 pne_nr_runtime_force_off();
 atomic_store(&g_running, false);
 remove_hooks();
 disp_clear();
 if (g_flip_thread_started) {
  scePthreadJoin(g_flip_thread, NULL);
  g_flip_thread_started = false;
 }
 if (g_input_thread_started) {
  scePthreadJoin(g_input_thread, NULL);
  g_input_thread_started = false;
 }
 disp_clear();
 pthread_mutex_lock(&g_flip_lock);
 g_last_flip_counter = 0;
 pthread_mutex_unlock(&g_flip_lock);
 atomic_store(&g_overlay_log_counter, 0);
 atomic_store(&g_flip_status_counter, 0);
 pne_nr_runtime_reset();
 if (atomic_exchange(&g_recording, false)) pne_telemetry_stop();
 pne_github_disconnect();
 return 0;
}

s32 attr_module_hidden module_start(s64 argc, const void *args) {
 (void)argc; (void)args; return 0;
}
s32 attr_module_hidden module_stop(s64 argc, const void *args) {
 (void)argc; (void)args; return 0;
}
