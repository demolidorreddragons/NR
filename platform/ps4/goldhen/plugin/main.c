// GoldHEN PRX entry point: timing telemetry, read-only
// flip/display probes, and the FPS bubble + image-enhance
// overlay drawn into the captured display buffer behind the
// Up+X toggle. Neural dispatch stays observe-only until
// every preflight gate is proven on device.
#include <Common.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <stdatomic.h>
#include <pthread.h>
#include <orbis/Pad.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>
#include <orbis/UserService.h>
#include <sys/types.h>
#include <unistd.h>
#include "bubble_gate.h"
#include "health_smoke.h"
#include "flip_status_probe.h"
#include "gpu_enhance_encode.h"
#include "pm4_direct.h"
#include "gpu_hook_submit.h"
#include "gpu_display_enhance.h"
#include "gnm_smoke.h"
#include "neural_fg_device_gate.h"
#include "pixels_probe.h"
#include "audited_export_verify.h"
#include "neural_fg_dispatch.h"
#include "neural_fg_proofs.h"
#include "boundary_vectors.h"
#include "own_flip_probe.h"
#include "own_flip_exec.h"
#include "fg_pending_diag.h"
#include "fg_synthesis_gate.h"
#include "fg_substitute_flip.h"
#include "fg_pipeline.h"
#include "fg_submit_history.h"
#include "overlay_budget.h"
#include "screenshot_request.h"
#include "fg_pair_coherence.h"
#include "nr_runtime_bridge.h"
#include "pad_suppress.h"
#include "pad_got_hook.h"
#include "../../../../installer/fnv1a64.h"
#include "plugin_common.h"
#include "telemetry_bridge.h"

#define CAPTURE_DIR "/data/PS4NeuralEngine/captures"
// Max display buffers retained from one registration.
#define PNE_MAX_DISPLAY_BUFFERS 16
// Cap on the flip submit-array walk; over-cap counts are
// reported as truncated, not trusted.
#define PNE_FLIP_SUBMIT_WALK_CAP 1024
// Overlay diagnosis log cadence while the overlay is on.
// 60 flips (~1-2 s): 600 hid the 0.24 starvation for
// ~3900 flips; diag must show attempts/drawn/skips early.
#define PNE_OVERLAY_LOG_INTERVAL_FLIPS 60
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
// Own-flip submission symbol, resolved like the others
// (installer/menu_app.cpp evidences the signature). Resolved
// only: execution additionally needs the own_flip_probe plan
// to close (stable cadence, no pending flips, distinct
// generated surface, opt-in), so nothing flips blind.
typedef int32_t (*PneVideoOutSubmitFlipFn)(int32_t handle,
    int32_t buffer_index, int32_t flip_mode, int64_t flip_arg);
static PneVideoOutSubmitFlipFn g_submit_flip = NULL;
// Substitute-next-flip presentation (fg_substitute_flip.h):
// the generated surface takes the next game flip's queue slot
// and the real index is queued behind it, for titles whose
// flip queue never drains to pending==0 (midpoint insertion
// impossible; that requirement is not relaxed). OFF by
// default: with no opt-in file nothing is ever armed and the
// submit hook's only added work is one atomic load. The flip
// thread arms (under the lock, then publishes the atomic);
// the hook consumes via CAS so exactly one flip can ever be
// substituted per load.
static PneFgSubstituteExec g_fg_substitute;
static pthread_mutex_t g_fg_substitute_lock =
    PTHREAD_MUTEX_INITIALIZER;
static atomic_bool g_fg_substitute_armed =
    ATOMIC_VAR_INIT(false);
// Armed or submitted: flip-thread observe runs only while set,
// so the default-off path adds no per-event lock either.
static atomic_bool g_fg_substitute_active =
    ATOMIC_VAR_INIT(false);
// Submit sequence for the FG pipeline (fg_pipeline.h): every
// SubmitAndFlip hook call takes the next sequence, armed or
// not, so an arm can name the exact submit N it substitutes
// gen(N-2,N-1) into. One atomic increment per submit.
static atomic_ullong g_fg_submit_sequence = ATOMIC_VAR_INIT(0);
// Submitted-frame index history (fg_submit_history.h): the FG
// pair is the last two submitted real frames, recorded in the
// hook after each game submit. Ring arithmetic on
// currentBuffer mislabelled the pair by the queue depth.
static PneFgSubmitHistory g_fg_submit_history;
static pthread_mutex_t g_fg_history_lock =
    PTHREAD_MUTEX_INITIALIZER;
// Own generated-surface registration (own_flip_exec.h):
// calling the resolved RegisterBuffers address re-enters our
// detour, so the hook recognizes the one in-flight own
// registration (flag + handle + start index + count 1) and
// does NOT disp_store it over the game's registration.
// Preparation is gated in the flip thread (opt-in file,
// stable cadence, pending==0); with the observed pending=3
// this never runs. The surface allocation is intentionally
// never freed/unregistered: it may sit in the flip queue,
// and unregistering from the game's handle is unevidenced.
static PneVideoOutRegisterBuffersFn g_register_buffers = NULL;
static atomic_bool g_own_reg_active = ATOMIC_VAR_INIT(false);
static atomic_int g_own_reg_handle = ATOMIC_VAR_INIT(0);
static atomic_int g_own_reg_index = ATOMIC_VAR_INIT(-1);
int32_t sceVideoOutRegisterBuffers_hook(int32_t handle, int32_t startIndex,
 void *const *addresses, int32_t bufferNum,
 const PneVideoOutBufferAttribute *attribute);
// Registration-only hook, installed at plugin_load: lazy
// install missed the title's sceVideoOutRegisterBuffers, so
// flip identity was proven (90/90, 2026-12-10) with
// disp_num=0 and no buffer pointers/layout. This detour
// only records registration metadata on success; it never
// reads/writes a display buffer and installs no flip/submit
// hook. Idempotent: the toggle path retries it only if the
// load-time install failed.
static bool install_display_probe_hook(void) {
 if (g_display_hook_installed) return true;
 int32_t module = (int32_t)sceKernelLoadStartModule("libSceVideoOut.sprx",
  0, NULL, 0, NULL, NULL);
 if (module < 0)
  module = (int32_t)sceKernelLoadStartModule(
   "/system/common/lib/libSceVideoOut.sprx", 0, NULL, 0, NULL, NULL);
 void *address = NULL;
 if (module < 0 ||
     sceKernelDlsym(module, "sceVideoOutRegisterBuffers",
      &address) != 0 || !address) {
  final_printf("display_registration hook unresolved "
   "(module=%d) registration_missing\n", module);
  return false;
 }
 g_register_buffers = (PneVideoOutRegisterBuffersFn)address;
 Detour_Construct(&Detour_sceVideoOutRegisterBuffers, DetourMode_x32);
 if (!Detour_DetourFunction(&Detour_sceVideoOutRegisterBuffers,
      (uint64_t)address,
      (void *)&sceVideoOutRegisterBuffers_hook)) {
  final_printf("display_registration hook install failed "
   "registration_missing\n");
  return false;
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
 void *submit_flip_address = NULL;
 if (sceKernelDlsym(module, "sceVideoOutSubmitFlip",
      &submit_flip_address) == 0 && submit_flip_address)
  g_submit_flip = (PneVideoOutSubmitFlipFn)submit_flip_address;
 else
  final_printf("own_flip symbol unresolved; plan fail-closed\n");
 g_display_hook_installed = true;
 final_printf("display_registration hook installed "
  "(registration only, no display write)\n");
 return true;
}
static void remove_display_probe_hook(void) {
 if (!g_display_hook_installed) return;
 UNHOOK(sceVideoOutRegisterBuffers);
 g_display_hook_installed = false;
}
// Pad detours: consume input while the in-game menu is open.
// Until 0.21 the plugin only observed the pad through its own
// handle, so every D-pad/button press also acted on the game
// and menu navigation lost (device 2026-12-13). Detour the
// title's scePadRead/scePadReadState in libScePad (resolved
// by dlsym like the VideoOut symbols above, fail-closed if
// unresolved: input then behaves exactly as 0.21) and run
// each returned sample through pad_suppress.h: menu open ->
// no buttons/neutral analogs for the title; closing latches
// suppression until a fully neutral sample so the closing
// button is not a fresh press; menu closed -> pass through
// except the Up+Cross combo is stripped. The plugin's own
// input thread bypasses suppression by thread identity (its
// handle may be the very same handle the title opened, so
// the handle cannot distinguish caller). Installed from the
// input thread after pad init, never at plugin_load (flicker
// guard: no load-time work beyond registration capture).
//
// DISABLED after the 0.22 device crash (klog run
// 49192250179): both detours installed, then the title
// SIGSEGV'd in the stub on its first pad read. The dlsym'd
// addresses were 16 bytes apart -- FF 25 import thunks, not
// implementations -- and the SDK detour copies the prologue
// into its stub without relocating the RIP-relative slot
// displacement (see pad_suppress.h). install_pad_hooks now
// only logs the thunk bytes and the resolved target
// read-only, so a future resolved-target detour can be
// designed from evidence; it patches nothing. Fail-closed:
// the menu navigates by this thread's own poll and the
// title sees its input exactly as in 0.21, but the game
// opens. Re-enable only behind a device-proven safe target.
int32_t scePadRead(int32_t handle, OrbisPadData *data,
 int32_t count);
int32_t scePadReadState(int32_t handle, OrbisPadData *data);
HOOK_INIT(scePadRead);
HOOK_INIT(scePadReadState);
// OrbisPadData is 120 bytes (OpenOrbis _types/pad.h): buttons
// u32 at 0, left/right stick x/y bytes at 4..7, analog L2/R2
// bytes at 8..9. Only buttons is named in this repo, so the
// analog bytes are masked by offset behind a size assert:
// if the pinned header ever disagrees the PRX build fails
// instead of corrupting a differently-laid-out struct.
_Static_assert(sizeof(OrbisPadData) == 120,
 "OrbisPadData layout assumption for pad suppression");
static atomic_uintptr_t g_input_thread_id =
 ATOMIC_VAR_INIT(0);
static atomic_int g_pad_suppress_latch = ATOMIC_VAR_INIT(0);
static atomic_ullong g_pad_suppressed_samples =
 ATOMIC_VAR_INIT(0);
static bool g_pad_read_hook_installed = false;
static bool g_pad_read_state_hook_installed = false;
static bool pad_analog_active(const OrbisPadData *data) {
 const uint8_t *bytes = (const uint8_t *)data;
 for (int i = 4; i < 8; ++i)
  if (bytes[i] < 96 || bytes[i] > 160) return true;
 return bytes[8] > 16 || bytes[9] > 16;
}
static void pad_suppress_apply(OrbisPadData *data, int32_t count) {
 if (!data || count <= 0) return;
 if ((uintptr_t)pthread_self() ==
     atomic_load(&g_input_thread_id))
  return;  // our own navigation reads stay physical
 const bool menu_open = pne_nr_runtime_menu_is_open() != 0;
 const uint32_t combo =
  ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_CROSS;
 // Latch shared across title threads: load/compute/store.
 // A race can at worst leak or suppress one sample; taking a
 // mutex on the title's input path is the worse failure.
 PnePadSuppressState state = {
  atomic_load(&g_pad_suppress_latch) != 0};
 for (int32_t i = 0; i < count; ++i) {
  const PnePadSuppressResult r = pne_pad_suppress_sample(
   &state, menu_open, combo, data[i].buttons,
   pad_analog_active(&data[i]));
  if (r.buttons != data[i].buttons || r.neutralize_analog) {
   data[i].buttons = r.buttons;
   if (r.neutralize_analog) {
    uint8_t *bytes = (uint8_t *)&data[i];
    bytes[4] = bytes[5] = bytes[6] = bytes[7] = 128;
    bytes[8] = bytes[9] = 0;
   }
   atomic_fetch_add(&g_pad_suppressed_samples, 1);
  }
 }
 atomic_store(&g_pad_suppress_latch,
  state.suppress_until_neutral ? 1 : 0);
}
typedef int32_t (*PnePadReadFn)(int32_t, OrbisPadData *,
 int32_t);
typedef int32_t (*PnePadReadStateFn)(int32_t, OrbisPadData *);
static PnePadReadFn g_pad_read_orig = NULL;
static PnePadReadStateFn g_pad_read_state_orig = NULL;
int32_t scePadRead_hook(int32_t handle, OrbisPadData *data,
 int32_t count) {
 if (!g_pad_read_orig) return -1;
 const int32_t result = g_pad_read_orig(handle, data, count);
 if (result > 0)
  pad_suppress_apply(data, result < count ? result : count);
 return result;
}
int32_t scePadReadState_hook(int32_t handle,
 OrbisPadData *data) {
 if (!g_pad_read_state_orig) return -1;
 const int32_t result = g_pad_read_state_orig(handle, data);
 if (result == 0) pad_suppress_apply(data, 1);
 return result;
}
// Read-only diagnosis of one pad export: log its first 16
// bytes and prologue class; for an FF 25 thunk also log the
// slot target and, only when the target sits in the same
// 256 MiB system-module window as the thunk (device:
// 0x8004c60a0/b0), its first 16 bytes. Nothing is patched
// and no target outside that window is dereferenced, so
// this cannot fault the title. The bytes are the evidence
// a future resolved-target detour must be designed from.
static void log_pad_export_diagnosis(const char *name,
                                     const void *address) {
 if (!address) {
  final_printf("pad_export %s unresolved\n", name);
  return;
 }
 const uint8_t *bytes = (const uint8_t *)address;
 char hex[16 * 2 + 1];
 for (int i = 0; i < 16; ++i)
  snprintf(hex + i * 2, 3, "%02x", bytes[i]);
 const PnePadPrologue cls =
  pne_pad_prologue_classify(bytes, 16);
 final_printf("pad_export %s addr=%p class=%d bytes=%s\n",
  name, address, (int)cls, hex);
 int32_t disp = 0;
 if (!pne_pad_thunk_rip_disp(bytes, 16, &disp)) return;
 const uintptr_t slot =
  (uintptr_t)address + 6 + (intptr_t)disp;
 const uintptr_t target = *(const uintptr_t *)slot;
 final_printf("pad_export %s thunk slot=%p target=%p\n",
  name, (void *)slot, (void *)target);
 if (!target || target == (uintptr_t)address ||
     (target & ~(uintptr_t)0xfffffff) !=
      ((uintptr_t)address & ~(uintptr_t)0xfffffff)) {
  final_printf("pad_export %s target_outside_window "
   "bytes_unread\n", name);
  return;
 }
 const uint8_t *target_bytes = (const uint8_t *)target;
 for (int i = 0; i < 16; ++i)
  snprintf(hex + i * 2, 3, "%02x", target_bytes[i]);
 final_printf("pad_export %s target_class=%d "
  "target_bytes=%s\n", name,
  (int)pne_pad_prologue_classify(target_bytes, 16), hex);
}
// GOT-slot pad hook, menu-scoped (Deniz order 2026-12-13:
// hooks activate only on Up+X menu open, deactivate on
// Exit; nothing installed at load/registration). Method:
// scan RELRO (prot==1) segments of loaded modules except
// libScePad/libkernel/our PRX for import slots holding the
// scePadRead/scePadReadState export addresses, atomically
// swap in the hooks saving orig+module+prot, restore orig
// with the original prot on close. The exports' own FF 25
// thunk slots are excluded explicitly. No code patch, no
// trampoline, never a detour on the thunk that crashed
// 0.22. Fail-closed: any resolution/scan/mprotect failure
// rolls back every slot touched (including the failed
// one), logs pad_hooks active=0 and the menu navigates by
// poll. Cached slots are revalidated against the live
// module list before being dereferenced (0.26).
// Sources: docs/PAD_HOOK_METHOD.md.
typedef struct PneKernelModuleSegment {
 void *addr;
 uint32_t size;
 int32_t prot;
} PneKernelModuleSegment;
typedef struct PneKernelModuleInfo {
 size_t size;
 char name[256];
 PneKernelModuleSegment segment[4];
 uint32_t segment_count;
 char fingerprint[20];
} PneKernelModuleInfo;
typedef int32_t (*PneGetModuleListFn)(int32_t *, size_t,
 size_t *);
typedef int32_t (*PneGetModuleInfoFn)(int32_t,
 PneKernelModuleInfo *);
typedef int32_t (*PneMprotectFn)(void *, size_t, int32_t);
#define PNE_PAD_GOT_MAX_SLOTS 64
typedef struct PnePadGotSlot {
 uintptr_t slot;
 uintptr_t orig;
 uintptr_t hook;
 int32_t prot;       // original segment prot (RELRO=1)
 int32_t module;     // module handle at scan time
 char module_name[64];
} PnePadGotSlot;
static PnePadGotSlot g_pad_got[PNE_PAD_GOT_MAX_SLOTS];
static uint32_t g_pad_got_count = 0;
// Slot cache: first successful scan cached with module/
// prot identity per slot; later opens revalidate each slot
// against the live module list before dereferencing it.
static PnePadGotSlot g_pad_cache[PNE_PAD_GOT_MAX_SLOTS];
static uint32_t g_pad_cache_count = 0;
static uint32_t g_pad_cache_read_slots = 0;
static uint32_t g_pad_cache_state_slots = 0;
static uintptr_t g_pad_cache_read_addr = 0;
static uintptr_t g_pad_cache_state_addr = 0;
static uint64_t pne_now_us(void);
static bool g_pad_hooks_active = false;
static atomic_bool g_shutting_down = ATOMIC_VAR_INIT(false);
// Swap one slot, restoring the segment's ORIGINAL prot
// (never hardcoded PROT_READ). False if mprotect, the
// store verify, or the prot restore failed; the caller
// rolls back including this slot either way.
static bool pad_got_swap(const PnePadGotSlot *entry,
 uintptr_t value, PneMprotectFn mprotect_fn) {
 const uintptr_t page = entry->slot & ~(uintptr_t)0x3fff;
 if (mprotect_fn((void *)page, 0x4000, 1 | 2) != 0)
  return false;
 __atomic_store_n((uintptr_t *)entry->slot, value,
  __ATOMIC_RELEASE);
 const bool stored = __atomic_load_n(
  (uintptr_t *)entry->slot, __ATOMIC_ACQUIRE) == value;
 const bool prot_restored =
  mprotect_fn((void *)page, 0x4000, entry->prot) == 0;
 return stored && prot_restored;
}
static bool pad_got_rollback(uint32_t count,
 PneMprotectFn mprotect_fn) {
 bool ok = true;
 for (uint32_t i = 0; i < count; ++i)
  if (!pad_got_swap(&g_pad_got[i], g_pad_got[i].orig,
       mprotect_fn))
   ok = false;
 return ok;
}
// FF 25 thunk slot for an export address, or 0. That slot
// belongs to libScePad's thunk and must never be patched.
static uintptr_t pad_thunk_slot(const void *address) {
 if (!address) return 0;
 int32_t disp = 0;
 if (!pne_pad_thunk_rip_disp((const uint8_t *)address, 16,
      &disp))
  return 0;
 return (uintptr_t)address + 6 + (intptr_t)disp;
}
static void install_pad_hooks(void) {
 if (g_pad_hooks_active ||
     atomic_load(&g_shutting_down))
  return;
 int32_t pad_module = (int32_t)sceKernelLoadStartModule(
  "libScePad.sprx", 0, NULL, 0, NULL, NULL);
 if (pad_module < 0)
  pad_module = (int32_t)sceKernelLoadStartModule(
   "/system/common/lib/libScePad.sprx", 0, NULL, 0,
   NULL, NULL);
 void *read_address = NULL;
 void *read_state_address = NULL;
 if (pad_module >= 0) {
  (void)sceKernelDlsym(pad_module, "scePadRead",
   &read_address);
  (void)sceKernelDlsym(pad_module, "scePadReadState",
   &read_state_address);
 }
 int32_t kernel_module = (int32_t)sceKernelLoadStartModule(
  "libkernel.sprx", 0, NULL, 0, NULL, NULL);
 PneGetModuleListFn get_list = NULL;
 PneGetModuleInfoFn get_info = NULL;
 PneMprotectFn mprotect_fn = NULL;
 if (kernel_module >= 0) {
  (void)sceKernelDlsym(kernel_module,
   "sceKernelGetModuleList", (void **)&get_list);
  (void)sceKernelDlsym(kernel_module,
   "sceKernelGetModuleInfo", (void **)&get_info);
  (void)sceKernelDlsym(kernel_module, "sceKernelMprotect",
   (void **)&mprotect_fn);
 }
 if (!read_address || !read_state_address || !get_list ||
     !get_info || !mprotect_fn) {
  final_printf("pad_hooks active=0 reason=unresolved "
   "menu_input=poll_only game_sees_all_input\n");
  return;
 }
 const uintptr_t thunk_slots[2] = {
  pad_thunk_slot(read_address),
  pad_thunk_slot(read_state_address)};
 const uint64_t pad_scan_t0 = pne_now_us();
 int32_t handles[128];
 size_t available = 0;
 if (get_list(handles, sizeof(handles), &available) != 0 ||
     available == 0 || available > sizeof(handles)) {
  final_printf("pad_hooks active=0 reason=module_list "
   "menu_input=poll_only game_sees_all_input\n");
  return;
 }
 const size_t module_count = available / sizeof(int32_t);
 if (g_pad_cache_count > 0 &&
     g_pad_cache_read_addr == (uintptr_t)read_address &&
     g_pad_cache_state_addr == (uintptr_t)read_state_address) {
  // Revalidate module/segment/prot for every cached slot
  // BEFORE dereferencing any of them: a stale slot address
  // must never be read blind.
  bool cache_ok = true;
  for (uint32_t i = 0; i < g_pad_cache_count && cache_ok;
       ++i) {
   bool found = false;
   for (size_t m = 0; m < module_count && !found; ++m) {
    if (handles[m] != g_pad_cache[i].module) continue;
    PneKernelModuleInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    if (get_info(handles[m], &info) != 0) break;
    if (pne_got_module_excluded(info.name) ||
        strcmp(info.name, g_pad_cache[i].module_name) != 0)
     break;
    for (uint32_t s = 0; s < info.segment_count && s < 4;
         ++s) {
     PneGotSegment segment = {
      (uintptr_t)info.segment[s].addr,
      info.segment[s].size, info.segment[s].prot};
     if (pne_got_slot_in_segment(&segment,
          g_pad_cache[i].slot) &&
         info.segment[s].prot == g_pad_cache[i].prot)
      found = true;
    }
   }
   if (!found || g_pad_cache[i].slot == thunk_slots[0] ||
       g_pad_cache[i].slot == thunk_slots[1])
    cache_ok = false;
   else if (*(uintptr_t *)g_pad_cache[i].slot !=
            g_pad_cache[i].orig)
    cache_ok = false;
  }
  if (cache_ok) {
   g_pad_read_orig = (PnePadReadFn)read_address;
   g_pad_read_state_orig =
    (PnePadReadStateFn)read_state_address;
   uint32_t attempted = 0;
   bool swap_ok = true;
   for (uint32_t i = 0; i < g_pad_cache_count; ++i) {
    g_pad_got[i] = g_pad_cache[i];
    attempted = i + 1;
    if (!pad_got_swap(&g_pad_got[i], g_pad_got[i].hook,
         mprotect_fn)) {
     swap_ok = false;
     break;
    }
   }
   if (!swap_ok) {
    // Rollback includes the failed slot.
    (void)pad_got_rollback(attempted, mprotect_fn);
    final_printf("pad_hooks active=0 reason=swap_failed "
     "cache_hit=1 menu_input=poll_only "
     "game_sees_all_input\n");
    return;
   }
   g_pad_got_count = g_pad_cache_count;
   g_pad_read_hook_installed = true;
   g_pad_read_state_hook_installed = true;
   g_pad_hooks_active = true;
   final_printf("pad_hooks active=1 slots=%u "
    "read_slots=%u state_slots=%u scan_us=%llu cache_hit=1 "
    "suppressed=%llu menu_input=got_suppressed\n",
    (unsigned)g_pad_cache_count,
    (unsigned)g_pad_cache_read_slots,
    (unsigned)g_pad_cache_state_slots,
    (unsigned long long)(pne_now_us() - pad_scan_t0),
    (unsigned long long)atomic_load(
     &g_pad_suppressed_samples));
   return;
  }
  g_pad_cache_count = 0;  // stale: rescan below
 }
 log_pad_export_diagnosis("scePadRead", read_address);
 log_pad_export_diagnosis("scePadReadState",
  read_state_address);
 const uintptr_t own_code =
  (uintptr_t)(void *)&install_pad_hooks;
 PnePadGotSlot found_slots[PNE_PAD_GOT_MAX_SLOTS];
 uint32_t found = 0;
 uint32_t read_slots = 0, state_slots = 0;
 bool overflow = false;
 for (size_t m = 0; m < module_count; ++m) {
  PneKernelModuleInfo info;
  memset(&info, 0, sizeof(info));
  info.size = sizeof(info);
  if (get_info(handles[m], &info) != 0) continue;
  if (pne_got_module_excluded(info.name)) continue;
  bool own_module = false;
  for (uint32_t s = 0; s < info.segment_count && s < 4;
       ++s) {
   const uintptr_t a = (uintptr_t)info.segment[s].addr;
   if (own_code >= a &&
       own_code < a + info.segment[s].size)
    own_module = true;
  }
  if (own_module) continue;
  for (uint32_t s = 0; s < info.segment_count && s < 4;
       ++s) {
   if (!pne_got_segment_patchable(info.segment[s].prot))
    continue;  // RELRO only
   PneGotSegment segment = {
    (uintptr_t)info.segment[s].addr,
    info.segment[s].size, info.segment[s].prot};
   const uintptr_t targets[2] = {
    (uintptr_t)read_address,
    (uintptr_t)read_state_address};
   const uintptr_t hooks[2] = {
    (uintptr_t)(void *)&scePadRead_hook,
    (uintptr_t)(void *)&scePadReadState_hook};
   for (int t = 0; t < 2; ++t) {
    uintptr_t slots[PNE_PAD_GOT_MAX_SLOTS];
    const uint32_t n = pne_got_scan_segment(&segment,
     targets[t], slots, PNE_PAD_GOT_MAX_SLOTS, 0);
    for (uint32_t i = 0; i < n; ++i) {
     if (i >= PNE_PAD_GOT_MAX_SLOTS ||
         slots[i] == thunk_slots[0] ||
         slots[i] == thunk_slots[1]) {
      if (i >= PNE_PAD_GOT_MAX_SLOTS) overflow = true;
      continue;
     }
     if (found >= PNE_PAD_GOT_MAX_SLOTS) {
      overflow = true;
      continue;
     }
     PnePadGotSlot *e = &found_slots[found++];
     e->slot = slots[i];
     e->orig = targets[t];
     e->hook = hooks[t];
     e->prot = info.segment[s].prot;
     e->module = handles[m];
     snprintf(e->module_name, sizeof(e->module_name),
      "%s", info.name);
     if (t == 0) ++read_slots; else ++state_slots;
    }
   }
  }
 }
 if (found == 0 || overflow) {
  final_printf("pad_hooks active=0 reason=slots_%u "
   "overflow=%d menu_input=poll_only "
   "game_sees_all_input\n",
   (unsigned)found, overflow ? 1 : 0);
  return;
 }
 g_pad_read_orig = (PnePadReadFn)read_address;
 g_pad_read_state_orig =
  (PnePadReadStateFn)read_state_address;
 uint32_t attempted = 0;
 bool swap_ok = true;
 for (uint32_t i = 0; i < found; ++i) {
  g_pad_got[i] = found_slots[i];
  attempted = i + 1;
  final_printf("pad_got_slot module=%s slot=%p prot=%d "
   "hook=%s\n", g_pad_got[i].module_name,
   (void *)g_pad_got[i].slot, g_pad_got[i].prot,
   g_pad_got[i].hook ==
        (uintptr_t)(void *)&scePadRead_hook
    ? "scePadRead" : "scePadReadState");
  if (!pad_got_swap(&g_pad_got[i], g_pad_got[i].hook,
       mprotect_fn)) {
   swap_ok = false;
   break;
  }
 }
 if (!swap_ok) {
  (void)pad_got_rollback(attempted, mprotect_fn);
  final_printf("pad_hooks active=0 reason=swap_failed "
   "menu_input=poll_only game_sees_all_input\n");
  return;
 }
 g_pad_got_count = found;
 g_pad_read_hook_installed = true;
 g_pad_read_state_hook_installed = true;
 g_pad_hooks_active = true;
 for (uint32_t i = 0; i < found; ++i)
  g_pad_cache[i] = g_pad_got[i];
 g_pad_cache_count = found;
 g_pad_cache_read_slots = read_slots;
 g_pad_cache_state_slots = state_slots;
 g_pad_cache_read_addr = (uintptr_t)read_address;
 g_pad_cache_state_addr = (uintptr_t)read_state_address;
 final_printf("pad_hooks active=1 slots=%u "
  "read_slots=%u state_slots=%u scan_us=%llu cache_hit=0 "
  "suppressed=%llu menu_input=got_suppressed\n",
  (unsigned)found, (unsigned)read_slots,
  (unsigned)state_slots,
  (unsigned long long)(pne_now_us() - pad_scan_t0),
  (unsigned long long)atomic_load(
   &g_pad_suppressed_samples));
}
static void remove_pad_hooks(void) {
 if (!g_pad_hooks_active) {
  atomic_store(&g_pad_suppress_latch, 0);
  return;
 }
 int32_t kernel_module = (int32_t)sceKernelLoadStartModule(
  "libkernel.sprx", 0, NULL, 0, NULL, NULL);
 PneMprotectFn mprotect_fn = NULL;
 if (kernel_module >= 0)
  (void)sceKernelDlsym(kernel_module, "sceKernelMprotect",
   (void **)&mprotect_fn);
 uint32_t restored = 0;
 if (mprotect_fn)
  for (uint32_t i = 0; i < g_pad_got_count; ++i)
   if (pad_got_swap(&g_pad_got[i], g_pad_got[i].orig,
        mprotect_fn))
    ++restored;
 final_printf("pad_hooks active=%d restored=%u/%u "
  "suppressed=%llu\n",
  restored == g_pad_got_count ? 0 : 1,
  (unsigned)restored, (unsigned)g_pad_got_count,
  (unsigned long long)atomic_load(
   &g_pad_suppressed_samples));
 atomic_store(&g_pad_suppress_latch, 0);
 // Only clear state when every slot was restored; a
 // partial restore keeps the hooks tracked so the next
 // close/unload retries instead of leaking a live hook
 // into unloaded code.
 if (restored != g_pad_got_count) return;
 g_pad_got_count = 0;
 g_pad_read_hook_installed = false;
 g_pad_read_state_hook_installed = false;
 g_pad_hooks_active = false;
}
// Submit detour stays lazy: NO flip/submit hook at
// plugin_load while display writes are gated and recording
// is off (flicker suspects, device 2026-12-09/10). It
// installs only on an explicit user action (recording chord
// or Up+X ON edge). The registration-only hook above is the
// single load-time exception, because registration happens
// before any user action and missing it was the proven
// bubble blocker (disp_num=0).
static pthread_mutex_t g_hooks_lock = PTHREAD_MUTEX_INITIALIZER;
static bool g_submit_hook_installed = false;
static void install_hooks_once(const char *why) {
 if (atomic_load(&g_shutting_down)) return;
 pthread_mutex_lock(&g_hooks_lock);
 if (!g_submit_hook_installed) {
  HOOK32(sceGnmSubmitAndFlipCommandBuffers);
  g_submit_hook_installed = true;
  // No-op if the load-time registration hook is already in;
  // retry here only after a load-time resolution failure.
  (void)install_display_probe_hook();
  final_printf("submit hook installed lazily (%s)\n", why);
 }
 pthread_mutex_unlock(&g_hooks_lock);
}
static void remove_hooks(void) {
 pthread_mutex_lock(&g_hooks_lock);
 remove_pad_hooks();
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
 pne_nr_runtime_set_bubble_write_authorized(0);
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
 if (stale) {
  pne_nr_runtime_set_bubble_write_authorized(0);
  final_printf("flip_queue stale; bubble desync fail-closed\n");
 }
 return !stale;
}
static uint32_t flip_queue_depth(void) {
 pthread_mutex_lock(&g_flip_lock);
 const uint32_t depth = g_flip_count > 0
  ? (uint32_t)g_flip_count : 0;
 pthread_mutex_unlock(&g_flip_lock);
 return depth;
}
static uint64_t disp_store(int32_t handle, int32_t start,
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
 const uint64_t generation = ++g_disp_generation;
 pthread_mutex_unlock(&g_disp_lock);
 pne_nr_runtime_set_bubble_write_authorized(0);
 return generation;
}
// Adapter qualification from the sceVideoOutRegisterBuffers
// hook (flip_status_probe.h pne_adapter_qualified): set only
// by a stored coherent registration with an implemented
// format/tiling/geometry; cleared on disp_clear. Gates
// display dispatch staging; logged in component_status.
static atomic_bool g_adapter_qualified = ATOMIC_VAR_INIT(false);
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
 atomic_store(&g_adapter_qualified, false);
 pne_nr_runtime_set_bubble_write_authorized(0);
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
static atomic_bool g_bubble_gpu_fence_proven = ATOMIC_VAR_INIT(false);
// Set only by an exact own-surface enhance self-test pass
// (pne_descriptor_qualified); never asserted by default.
static atomic_bool g_descriptor_qualified = ATOMIC_VAR_INIT(false);
// GNM smoke opt-in (gnm_smoke.h): exact-token file authorizing
// the dispatch/readback self-test stage. Never authorizes
// display dispatch (separate gpu_display opt-in).
static atomic_int g_gnm_smoke_opt_in = ATOMIC_VAR_INIT(0);
// Display enhance dispatch (gpu_display_enhance.h): flip
// thread publishes the queued target + gate state, input
// thread stages per-buffer DCB slots, submit hook submits
// post-flip. All atomics: no lock crosses into the hook.
// Default OFF (0.26): enhance+display dispatch only behind
// the exact-token opt-in file, read on the input thread.
// Up+X arms the fence probe only.
static atomic_int g_gpu_display_opt_in = ATOMIC_VAR_INIT(0);
static atomic_int g_gpu_display_bubble_ready = ATOMIC_VAR_INIT(0);
static atomic_int g_gpu_display_target_rel = ATOMIC_VAR_INIT(-1);
static atomic_int g_gpu_display_current_rel = ATOMIC_VAR_INIT(-1);
static atomic_int g_gpu_display_pending = ATOMIC_VAR_INIT(0);
static atomic_int g_gpu_display_start = ATOMIC_VAR_INIT(0);
static _Atomic uint64_t g_gpu_display_generation = 0;
static _Atomic uint64_t g_gpu_display_staged_generation = 0;
static atomic_int g_gpu_display_staged = ATOMIC_VAR_INIT(0);
static atomic_int g_gpu_display_in_flight = ATOMIC_VAR_INIT(0);
static atomic_int g_gpu_display_failed = ATOMIC_VAR_INIT(0);
static atomic_uint g_gpu_display_submitted = ATOMIC_VAR_INIT(0);
static atomic_uint g_gpu_display_label_seen = ATOMIC_VAR_INIT(0);
static atomic_uint g_gpu_display_skipped_in_flight =
 ATOMIC_VAR_INIT(0);
static _Atomic uint64_t g_gpu_display_submit_us = 0;
static atomic_int g_gpu_display_enhanced[16];
// FG opt-ins mirrored for log_component_status (load/toggle
// callers are not the flip thread that owns PneFgOptIns):
// without this the status line could not say the exact
// reason FG presents nothing by default -- all three
// exact-token files and the menu Frame Gen mode (0.22:
// x2/auto arm, Off disarms; pne_fg_opt_ins_resolve).
static atomic_int g_fg_own_flip_opt_in = ATOMIC_VAR_INIT(0);
static atomic_int g_fg_synthesis_opt_in = ATOMIC_VAR_INIT(0);
static atomic_int g_fg_substitute_opt_in = ATOMIC_VAR_INIT(0);
static uint64_t g_load_us = 0;
static atomic_bool g_running = ATOMIC_VAR_INIT(false);
static uint64_t g_frequency = 0;
static OrbisPthread g_input_thread;
static bool g_input_thread_started = false;
// Audited export verification, shared between the dedicated
// export thread (writer, started at plugin_load) and the flip
// thread (reader for the neural/FG gate). state: 0=not
// started, 1=hashing, 2=done (terminal for this load).
// verified is meaningful only once state==2; it is never
// set by default and never asserted without the exact-size +
// SHA-256 match. Deliberately NOT owned by the flip thread:
// v13 proved the old placement unreachable -- verification
// there ran only after the bubble gate was ready, which
// needs scanout + identity + layout + GPU fence, so a title
// that never proves the bubble left klog with no
// export_verify line at all and neural/FG gated on
// export_unverified with no diagnosis.
static atomic_int g_export_state = ATOMIC_VAR_INIT(0);
static atomic_int g_export_verified = ATOMIC_VAR_INIT(0);
// Terminal verdict detail, written once by the export thread
// (or by plugin_load on thread-creation failure) and re-logged
// by the flip thread: the thread's own load-time line predates
// every klog capture, so without this the verdict would stay
// invisible on device even when verification ran.
static _Atomic uint64_t g_export_fed = 0;
static atomic_int g_export_reason = ATOMIC_VAR_INIT(0);
// DLSZIKA staged pair (manifest + weights), verified by the
// same thread after the packed stage. Separate state/log:
// export_verify missing is the packed stage only and must
// never read as "DLSZIKA absent" (device 2026-12-12).
static atomic_int g_dlszika_state = ATOMIC_VAR_INIT(0);
static atomic_int g_dlszika_verified = ATOMIC_VAR_INIT(0);
static _Atomic uint64_t g_dlszika_manifest_fed = 0;
static _Atomic uint64_t g_dlszika_weights_fed = 0;
static atomic_int g_dlszika_reason = ATOMIC_VAR_INIT(0);
static OrbisPthread g_export_thread;
static bool g_export_thread_started = false;

// Monotonic us clock for the bridge enhance cap/adaptation.
static uint64_t pne_now_us(void) {
 return g_frequency
     ? sceKernelGetProcessTimeCounter() * 1000000ULL / g_frequency
     : 0;
}

// Component inventory (Deniz: log all components). One
// definition, re-logged at load, on every toggle change
// and throttled from the flip thread after the draw: the
// load-time line predates every klog capture, so a
// load-only line proved nothing in a gameplay capture
// (device 2026-12-12: no component_status in 30 s).
// Honest states only; dlszika_export_verified is the live
// staged-pair verdict, dispatch stays gated.
static void log_component_status(const char* source) {
 final_printf("component_status bubble=round_proven_77532b8_"
  "small_readable_default_size_unproven_screen "
  "pixels=probe_proven_device "
  "shader_gpu=dcb_stream_final_regs_crc_pm4_compare_"
  "gated_mismatches_qualified_unproven_device "
  "dlszika=own_mlp_visible_path_ceded_optional "
  "dlszika_export_verified=%d dlszika_export_state=%d "
  // Live gate inputs, not static tokens: the neural gate
  // reads the PACKED export verdict (g_export_verified),
  // never the DLSZIKA pair above, so a capture with
  // dlszika_export_verified=1 could still be blocked on
  // export_unverified with nothing naming it here. The
  // authorized dispatch verdict has no executor consumer
  // yet (log-only) and the enhance shader's display path
  // is opt-in only until submit ordering vs scanout is
  // proven on device: both say so, so no token here can
  // read as a visible effect.
  "packed_export_verified=%d packed_export_state=%d "
  "descriptor_qualified=%d gpu_fence_proven=%d "
  "adapter_qualified=%d gnm_smoke_opt_in=%d build=%s "
  "neural_executor=own_mlp_gpu_display_default "
  "ceded_graph=optional_unproven_not_dependency "
  "enhance_visible=device_proof_pending "
  "fg_opt_ins=own_flip:%d,synthesis:%d,substitute:%d "
  "fg=stage1_substitute_submit_history_pair_stage2_"
  "detile_layout_decision_cost_queued_pair_coherence_"
  "no_present_unproven "
  "export=verify_thread_packed_and_dlszika "
  "menu=in_game_left_panel_"
  "pad_got_hook_menu_scoped_unproven_device "
  "pad_suppressed=%llu "
  "config=read_on_toggle_fnv1a64_reset_default_unproven "
  "toggle=up_cross flicker=no_load_toast_input_dormant "
  "own_flip=gated adaptive_sr=host_planning_only "
  "temperature_sensor=unqualified "
  "installer=pkg026_appver0121_newer_unproven "
  "deploy=head_pinned "
  "pm4=encoder_validator_driver_compare_submit_off "
  "source=%s\n",
  atomic_load(&g_dlszika_verified),
  atomic_load(&g_dlszika_state),
  atomic_load(&g_export_verified),
  atomic_load(&g_export_state),
  atomic_load(&g_descriptor_qualified) ? 1 : 0,
  atomic_load(&g_bubble_gpu_fence_proven) ? 1 : 0,
  atomic_load(&g_adapter_qualified) ? 1 : 0,
  atomic_load(&g_gnm_smoke_opt_in),
  pne_nr_runtime_build_id(),
  atomic_load(&g_fg_own_flip_opt_in),
  atomic_load(&g_fg_synthesis_opt_in),
  atomic_load(&g_fg_substitute_opt_in),
  (unsigned long long)atomic_load(&g_pad_suppressed_samples),
  source);
 // DLSZIKA wiring numbers are derived on host from the
 // pinned manifest (discovery 2026-12-12), not measured on
 // this console: label them host_pinned_manifest=1 so the
 // line never reads as a device measurement. Re-logged with
 // component_status (load/toggle/flip): the old load-only
 // line predated every klog capture, same as the original
 // component_status failure. Dispatch stays gated.
 final_printf("dlszika_wiring blocks=106 resolved=311 "
  "unresolved=0 weight_refs=153 block_refs=1 dispatch=0 "
  "host_pinned_manifest=1 "
  "blockers=attrs_empty,activation_shape,activation_source,"
  "kernel_geometry,weight_internal_order,pre_post_process "
  "source=%s\n", source);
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
// Throttled to 1 per PNE_OVERLAY_LOG_INTERVAL_FLIPS calls
// (first call logs). Callers: the flip-event thread (the
// normal path -- after the draw, and on gate-not-ready
// flips) and record_flip_for_overlay (recording/full
// submit path only; the normal passthrough hook never
// reaches it, which is why the flip thread must call it).
// Flip-thread freshness evidence for overlay_diag.
static atomic_ullong g_overlay_skipped_stale = ATOMIC_VAR_INIT(0);
static atomic_ullong g_overlay_drained_events = ATOMIC_VAR_INIT(0);
static atomic_ullong g_overlay_event_age_us = ATOMIC_VAR_INIT(0);
static atomic_uint g_overlay_queue_depth = ATOMIC_VAR_INIT(0);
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
  "written=%u attempts=%llu drawn=%llu draw_us=%u/%u blit=%u "
  "bubble_us=%u menu_us=%u raster_us=%u build_us=%u blit_us=%u "
  "bubble_written=%u menu_written=%u menu_est_us=%u "
  "menu_skips_budget=%llu menu_skips_pending=%llu "
  "menu_skips_cache=%llu bubble_skips=%llu prebuild=%llu "
  "menu_cpu_disabled=%d menu_blocker=%s bubble_blocker=%s "
  "skipped_stale=%llu drained=%llu event_age_us=%llu "
  "queue_depth=%u "
  "raster=%llu layout_scores=%llu draw_delay_us=%u/%u\n",
  d.reason, d.overlay_on, flip_result, handle_ok, index_ok,
  displayBufferIndex, disp_start, disp_num,
  (unsigned long long)d.score_base,
  (unsigned long long)d.score_neo, d.layout_winner,
  d.layout_streak, d.layout_locked, d.enhance_last_pixels,
  d.enhance_last_us, d.enhance_budget_pixels,
  (unsigned long long)d.enhance_cursor, d.written_last,
  (unsigned long long)d.attempts,
  (unsigned long long)d.drawn_frames, d.draw_last_us,
  d.draw_max_us, d.blit_cached,
  d.bubble_us, d.menu_us, d.raster_us, d.build_us, d.blit_us,
  d.bubble_written_last, d.menu_written_last, d.menu_est_us,
  (unsigned long long)d.menu_skips_budget,
  (unsigned long long)d.menu_skips_pending,
  (unsigned long long)d.menu_skips_cache,
  (unsigned long long)d.bubble_skips,
  (unsigned long long)d.prebuild_runs, d.menu_cpu_disabled,
  d.menu_blocker ? d.menu_blocker : "unknown",
  d.bubble_blocker ? d.bubble_blocker : "unknown",
  (unsigned long long)atomic_load(&g_overlay_skipped_stale),
  (unsigned long long)atomic_load(&g_overlay_drained_events),
  (unsigned long long)atomic_load(&g_overlay_event_age_us),
  atomic_load(&g_overlay_queue_depth),
  (unsigned long long)d.raster_runs,
  (unsigned long long)d.layout_scores,
  d.draw_delay_last_us, d.draw_delay_max_us);
 log_component_status("flip");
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
  // Identity proven for this generation: stop the probe
  // (submit-hook lock/log work) unless recording needs it.
  // Toggle/registration resets identity and re-arms it.
  if (pne_flip_identity_index_proven(&id) &&
      !atomic_load_explicit(&g_recording, memory_order_relaxed))
   atomic_store_explicit(&g_flip_probe, false,
                         memory_order_relaxed);
  if (id.total == PNE_FLIP_IDENTITY_MIN_SAMPLES ||
      id.total == PNE_FLIP_STATUS_BURST_FLIPS)
   final_printf("flip_identity total=%u matches=%u failures=%u "
    "window=%u/%u mask=%u max_pending=%d disp_num=%d gen=%llu "
    "index_proven=%d bubble_blocker=%s\n", id.total, id.matches,
    id.failures, pne_flip_identity_window_matches(&id),
    id.window_count, id.submitted_mask, id.max_pending,
    id.disp_num, (unsigned long long)sample.disp_generation,
    pne_flip_identity_index_proven(&id),
    pne_flip_identity_bubble_blocker(&id));
 }
}
// Queue one submitted flip for flip-event pairing/evidence.
// No display access. Used by the gated passthrough too, so
// scanout evidence can accumulate after toggle without the
// recording/full path.
static void queue_flip_record(int32_t flip_result,
 uint32_t videoOutHandle, uint32_t displayBufferIndex) {
 if (flip_result != 0 || !pne_nr_runtime_overlay_on()) return;
 const uint64_t now = sceKernelGetProcessTimeCounter();
 pthread_mutex_lock(&g_flip_lock);
 const uint32_t frame_us = (g_frequency && g_last_flip_counter)
     ? (uint32_t)((now - g_last_flip_counter) * 1000000ULL / g_frequency) : 0;
 g_last_flip_counter = now;
 pthread_mutex_unlock(&g_flip_lock);
 PneDispSnapshot disp;
 (void)disp_snapshot(&disp);
 if ((int32_t)videoOutHandle != disp.handle ||
     pne_nr_runtime_bubble_target_index(
         disp.start, disp.num, (int32_t)displayBufferIndex) < 0)
  return;
 const PneFlipRecord rec = {disp.handle,
     (int32_t)displayBufferIndex, frame_us, disp.generation,
     pne_now_us()};
 flip_queue_push(&rec);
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

// Own-flip opt-in: exact-token file, absent by default.
// Created explicitly for a test (deploy/Deniz); the plugin
// re-reads it while off (fg_refresh_opt_ins), flip thread.
#define PNE_OWN_FLIP_OPT_IN_PATH \
 "/data/GoldHEN/ps4_neural_engine_own_flip.txt"
static int own_flip_read_opt_in(void) {
 static int last_logged = -1;
 char text[64];
 FILE *f = fopen(PNE_OWN_FLIP_OPT_IN_PATH, "rb");
 if (!f) {
  if (last_logged != 0)
   final_printf("own_flip_opt_in=0 source=absent\n");
  last_logged = 0;
  return 0;
 }
 size_t n = fread(text, 1, sizeof(text), f);
 const int oversize = n == sizeof(text) && fgetc(f) != EOF;
 const int read_error = ferror(f) != 0;
 fclose(f);
 const int opt_in = !oversize && !read_error &&
     pne_own_flip_opt_in_parse(text, (uint32_t)n);
 if (last_logged != opt_in)
  final_printf("own_flip_opt_in=%d source=file bytes=%u\n",
   opt_in, (unsigned)n);
 last_logged = opt_in;
 return opt_in;
}

// FG synthesis opt-in: separate exact-token file, absent by
// default (fg_synthesis_gate.h). Enabling the raw-copy
// own-flip proof never enables synthesis; enabling synthesis
// makes a blocked synthesis abort the attempt instead of
// presenting a raw copy as a generated frame.
#define PNE_FG_SYNTHESIS_OPT_IN_PATH \
 "/data/GoldHEN/ps4_neural_engine_fg_synthesis.txt"
static int fg_synthesis_read_opt_in(void) {
 static int last_logged = -1;
 char text[64];
 FILE *f = fopen(PNE_FG_SYNTHESIS_OPT_IN_PATH, "rb");
 if (!f) {
  if (last_logged != 0)
   final_printf("fg_synthesis_opt_in=0 source=absent\n");
  last_logged = 0;
  return 0;
 }
 size_t n = fread(text, 1, sizeof(text), f);
 const int oversize = n == sizeof(text) && fgetc(f) != EOF;
 const int read_error = ferror(f) != 0;
 fclose(f);
 const int opt_in = !oversize && !read_error &&
     pne_fg_synthesis_opt_in_parse(text, (uint32_t)n);
 if (last_logged != opt_in)
  final_printf("fg_synthesis_opt_in=%d source=file bytes=%u\n",
   opt_in, (unsigned)n);
 last_logged = opt_in;
 return opt_in;
}

// FG substitute-next-flip opt-in: separate exact-token file,
// absent by default (fg_substitute_flip.h). Enabling it arms
// at most one substitution attempt per load, and only behind
// every arm gate (stable cadence, queue-never-zero evidence,
// qualified surface, copy budget); it never enables synthesis
// or the midpoint own flip.
#define PNE_FG_SUBSTITUTE_OPT_IN_PATH \
 "/data/GoldHEN/ps4_neural_engine_fg_substitute.txt"
static int fg_substitute_read_opt_in(void) {
 static int last_logged = -1;
 char text[64];
 FILE *f = fopen(PNE_FG_SUBSTITUTE_OPT_IN_PATH, "rb");
 if (!f) {
  if (last_logged != 0)
   final_printf("fg_substitute_opt_in=0 source=absent\n");
  last_logged = 0;
  return 0;
 }
 size_t n = fread(text, 1, sizeof(text), f);
 const int oversize = n == sizeof(text) && fgetc(f) != EOF;
 const int read_error = ferror(f) != 0;
 fclose(f);
 const int opt_in = !oversize && !read_error &&
     pne_fg_substitute_opt_in_parse(text, (uint32_t)n);
 if (last_logged != opt_in)
  final_printf("fg_substitute_opt_in=%d source=file bytes=%u\n",
   opt_in, (unsigned)n);
 last_logged = opt_in;
 return opt_in;
}

// GPU enhance/display opt-in: exact-token file, absent by
// default (gpu_display_enhance.h). Gates BOTH the enhance
// self-test stage and the display dispatch; the fence
// probe arms without it. Read on the input thread only.
static int gpu_display_read_opt_in(void) {
 static int last_logged = -1;
 char text[64];
 FILE *f = fopen(PNE_GPU_DISPLAY_OPT_IN_PATH, "rb");
 if (!f) {
  if (last_logged != 0)
   final_printf("gpu_display_opt_in=0 source=absent\n");
  last_logged = 0;
  atomic_store(&g_gpu_display_opt_in, 0);
  return 0;
 }
 size_t n = fread(text, 1, sizeof(text), f);
 const int oversize = n == sizeof(text) && fgetc(f) != EOF;
 const int read_error = ferror(f) != 0;
 fclose(f);
 const int opt_in = !oversize && !read_error &&
     pne_gpu_display_opt_in_parse(text, (uint32_t)n);
 if (last_logged != opt_in)
  final_printf("gpu_display_opt_in=%d source=file bytes=%u\n",
   opt_in, (unsigned)n);
 last_logged = opt_in;
 atomic_store(&g_gpu_display_opt_in, opt_in);
 return opt_in;
}

// GNM smoke opt-in: exact-token file, absent by default
// (gnm_smoke.h). Read on the input thread only, same
// discipline as gpu_display_read_opt_in.
static int gnm_smoke_read_opt_in(void) {
 static int last_logged = -1;
 char text[64];
 FILE *f = fopen(PNE_GNM_SMOKE_OPT_IN_PATH, "rb");
 if (!f) {
  if (last_logged != 0)
   final_printf("gnm_smoke_opt_in=0 source=absent\n");
  last_logged = 0;
  atomic_store(&g_gnm_smoke_opt_in, 0);
  return 0;
 }
 size_t n = fread(text, 1, sizeof(text), f);
 const int oversize = n == sizeof(text) && fgetc(f) != EOF;
 const int read_error = ferror(f) != 0;
 fclose(f);
 const int opt_in = !oversize && !read_error &&
     pne_gnm_smoke_opt_in_parse(text, (uint32_t)n);
 if (last_logged != opt_in)
  final_printf("gnm_smoke_opt_in=%d source=file bytes=%u\n",
   opt_in, (unsigned)n);
 last_logged = opt_in;
 atomic_store(&g_gnm_smoke_opt_in, opt_in);
 return opt_in;
}

// Re-read opt-ins while off (fg_synthesis_gate.h
// pne_fg_opt_in_reread_due): files created after plugin load
// take effect within a second instead of never. Once on, an
// opt-in latches for the load.
typedef struct PneFgOptIns {
 int own_flip;    // effective (file OR config), recomputed
 int synthesis;
 int substitute;
 int file_own_flip;  // exact-token files latch for the load
 int file_synthesis;
 int file_substitute;
 uint64_t own_flip_read_us;
 uint64_t synthesis_read_us;
 uint64_t substitute_read_us;
} PneFgOptIns;
static void fg_refresh_opt_ins(PneFgOptIns *o, uint64_t now_us) {
 if (pne_fg_opt_in_reread_due(o->file_own_flip,
      o->own_flip_read_us, now_us)) {
  o->file_own_flip = own_flip_read_opt_in();
  o->own_flip_read_us = now_us;
 }
 if (pne_fg_opt_in_reread_due(o->file_synthesis,
      o->synthesis_read_us, now_us)) {
  o->file_synthesis = fg_synthesis_read_opt_in();
  o->synthesis_read_us = now_us;
 }
 if (pne_fg_opt_in_reread_due(o->file_substitute,
      o->substitute_read_us, now_us)) {
  o->file_substitute = fg_substitute_read_opt_in();
  o->substitute_read_us = now_us;
 }
 // Menu config is the user-facing opt-in (0.22): Frame Gen
 // x2/auto in the menu arms synthesis+substitute (x2 also
 // own-flip midpoint); the exact-token files above remain a
 // test override. Before this, nothing created those files,
 // so FG could never arm from the menu Deniz actually uses.
 // Downstream gates (cadence, surface, calibrated cost,
 // coherence) are unchanged and still decide presentation.
 // The effective set is recomputed every refresh
 // (pne_fg_opt_ins_resolve): switching Frame Gen Off in the
 // menu disarms the config-derived opt-ins on the next flip
 // instead of the first x2/auto read latching FG on for the
 // load; only the file override latches.
 {
  static int last_config_mode = -1;
  const int mode = pne_nr_runtime_fg_config_mode();
  if (mode != last_config_mode) {
   final_printf("fg_opt_ins source=config mode=%d\n", mode);
   last_config_mode = mode;
  }
  const PneFgOptInSet effective = pne_fg_opt_ins_resolve(
      o->file_own_flip, o->file_synthesis, o->file_substitute,
      mode);
  o->own_flip = effective.own_flip;
  o->synthesis = effective.synthesis;
  o->substitute = effective.substitute;
 }
 atomic_store(&g_fg_own_flip_opt_in, o->own_flip);
 atomic_store(&g_fg_synthesis_opt_in, o->synthesis);
 atomic_store(&g_fg_substitute_opt_in, o->substitute);
}
// Submit-hook log ring (0.25): no final_printf in the hook
// path (klog formatting/IO on the game's submit thread).
// Fixed ring, drop-counted; drained by the input thread.
#define PNE_HOOK_LOG_RING_LINES 32
#define PNE_HOOK_LOG_LINE_BYTES 192
static char g_hook_log_ring[PNE_HOOK_LOG_RING_LINES]
 [PNE_HOOK_LOG_LINE_BYTES];
static uint32_t g_hook_log_head = 0, g_hook_log_tail = 0;
static atomic_ullong g_hook_log_dropped = ATOMIC_VAR_INIT(0);
static pthread_mutex_t g_hook_log_lock =
 PTHREAD_MUTEX_INITIALIZER;
static void hook_log_printf(const char *fmt, ...) {
 pthread_mutex_lock(&g_hook_log_lock);
 const uint32_t next =
  (g_hook_log_head + 1) % PNE_HOOK_LOG_RING_LINES;
 if (next == g_hook_log_tail) {
  atomic_fetch_add(&g_hook_log_dropped, 1);
  pthread_mutex_unlock(&g_hook_log_lock);
  return;
 }
 va_list ap;
 va_start(ap, fmt);
 vsnprintf(g_hook_log_ring[g_hook_log_head],
  PNE_HOOK_LOG_LINE_BYTES, fmt, ap);
 va_end(ap);
 g_hook_log_head = next;
 pthread_mutex_unlock(&g_hook_log_lock);
}
static void drain_hook_log_ring(void) {
 // Cap per drain (0.26): a full ring must not stall the
 // input thread's pad poll behind 32 klog lines at once
 // beyond one bounded batch.
 for (int drained = 0; drained < 32; ++drained) {
  char line[PNE_HOOK_LOG_LINE_BYTES];
  pthread_mutex_lock(&g_hook_log_lock);
  if (g_hook_log_tail == g_hook_log_head) {
   pthread_mutex_unlock(&g_hook_log_lock);
   break;
  }
  memcpy(line, g_hook_log_ring[g_hook_log_tail],
   sizeof(line));
  g_hook_log_tail =
   (g_hook_log_tail + 1) % PNE_HOOK_LOG_RING_LINES;
  pthread_mutex_unlock(&g_hook_log_lock);
  final_printf("%s", line);
 }
}
// Hook side, begin: 1 = substitute this flip (pass
// *effective_index to the game submit, then finish() queues
// the real index behind it). 0 = passthrough, game flip
// untouched. The CAS makes the arm single-consumer even if
// submits race; a decide mismatch latches and passes through.
static int fg_substitute_begin(uint32_t handle,
 uint32_t display_index, uint32_t flip_mode,
 uint32_t *effective_index, int32_t *real_index,
 uint64_t *sequence_out) {
 const uint64_t submit_sequence =
     atomic_fetch_add_explicit(&g_fg_submit_sequence, 1,
      memory_order_relaxed) + 1;
 if (sequence_out) *sequence_out = submit_sequence;
 if (!atomic_load_explicit(&g_fg_substitute_armed,
      memory_order_relaxed))
  return 0;
 bool expected = true;
 if (!atomic_compare_exchange_strong_explicit(
      &g_fg_substitute_armed, &expected, false,
      memory_order_acq_rel, memory_order_relaxed))
  return 0;
 pthread_mutex_lock(&g_fg_substitute_lock);
 // Opt-out wins over a published arm: Frame Gen switched Off
 // (or the file override absent) after arming must pass the
 // game flip through untouched, not present one last
 // generated/raw frame inside the arm expiry window.
 if (!atomic_load(&g_fg_substitute_opt_in)) {
  // Cancel, do not latch: re-enabling Frame Gen must be
  // able to arm again. Prior stage-1 proof is retained
  // exactly like a race-missed arm (fg_substitute_flip.h).
  const int prior = g_fg_substitute.prior_substitute_proven ||
                    g_fg_substitute.content_synthesized;
  const uint32_t attempts = g_fg_substitute.attempts;
  const uint32_t misses = g_fg_substitute.arm_misses;
  const uint64_t generation = g_fg_substitute.generation;
  const uint32_t presentations =
      g_fg_substitute.proven_presentations;
  pne_fg_substitute_init(&g_fg_substitute);
  g_fg_substitute.proven_presentations = presentations;
  g_fg_substitute.prior_substitute_proven = prior;
  g_fg_substitute.attempts = attempts;
  g_fg_substitute.arm_misses = misses;
  g_fg_substitute.generation = generation;
  g_fg_substitute.latch_blocker =
      "fg_substitute_opt_in_missing";
  atomic_store(&g_fg_substitute_active, false);
  hook_log_printf("fg_substitute hook blocker="
               "fg_substitute_opt_in_missing passthrough=1\n");
  pthread_mutex_unlock(&g_fg_substitute_lock);
  return 0;
 }
 const PneFgSubstituteHookInput in = {
  (int32_t)handle, (int32_t)display_index,
  flip_mode == ORBIS_VIDEO_OUT_FLIP_VSYNC, pne_now_us(),
  submit_sequence};
 const char *decide =
     pne_fg_substitute_hook_decide(&g_fg_substitute, &in);
 const int substitute = !strcmp(decide, "none");
 if (substitute) {
  *effective_index = (uint32_t)g_fg_substitute.generated_index;
  *real_index = g_fg_substitute.real_index;
 } else {
  hook_log_printf("fg_substitute hook blocker=%s "
   "passthrough=1\n", decide);
 }
 pthread_mutex_unlock(&g_fg_substitute_lock);
 return substitute;
}

// Hook side, finish: queue the real index immediately behind
// the generated flip (or as the plain-flip fallback when the
// substituted flip failed), record both results, and return
// the result the game should see: success when its real frame
// is queued either way, else the substituted flip's error.
static int32_t fg_substitute_finish(uint32_t handle,
 int32_t real_index, int32_t generated_result) {
 int32_t real_result = g_submit_flip
     ? g_submit_flip((int32_t)handle, real_index,
         ORBIS_VIDEO_OUT_FLIP_VSYNC,
         PNE_FG_SUBSTITUTE_REAL_ARG)
     : -1;
 pthread_mutex_lock(&g_fg_substitute_lock);
 pne_fg_substitute_record_submit(&g_fg_substitute,
  pne_now_us(), generated_result, real_result);
 // A failed real flip is retried (bounded, plain flip)
 // instead of dropping the real frame; each attempt is
 // recorded and only exhausting retries latches.
 while (g_fg_substitute.state == PNE_FG_SUB_REAL_RETRY &&
        g_submit_flip) {
  pthread_mutex_unlock(&g_fg_substitute_lock);
  real_result = g_submit_flip((int32_t)handle, real_index,
      ORBIS_VIDEO_OUT_FLIP_VSYNC,
      PNE_FG_SUBSTITUTE_REAL_ARG);
  pthread_mutex_lock(&g_fg_substitute_lock);
  pne_fg_substitute_record_real_retry(&g_fg_substitute,
   real_result);
  hook_log_printf("fg_substitute real_retry result=%d "
   "retries=%u blocker=%s\n", real_result,
   g_fg_substitute.real_retry_count,
   pne_fg_substitute_proof_blocker(&g_fg_substitute));
 }
 const char *blocker =
     pne_fg_substitute_proof_blocker(&g_fg_substitute);
 const int may_present =
     pne_fg_substitute_may_present_generated(&g_fg_substitute);
 pthread_mutex_unlock(&g_fg_substitute_lock);
 hook_log_printf("fg_substitute_submit generated_result=%d "
  "real_result=%d real_index=%d blocker=%s "
  "may_present_generated=%d\n", generated_result,
  real_result, real_index, blocker, may_present);
 if (real_result == 0) return 0;
 return generated_result;
}

// Record a real submitted frame into the FG pair history.
// Called post-submit from both hook paths; a substituted
// flip records the real index once its flip is queued behind
// the generated one (flip_result is finish()'s verdict).
static void fg_submit_history_record(int32_t flip_result,
 uint32_t handle, uint32_t display_index, uint32_t flip_mode,
 uint64_t sequence) {
 PneDispSnapshot disp;
 const uint64_t generation =
     disp_snapshot(&disp) &&
             (int32_t)handle == disp.handle
         ? disp.generation
         : 0;
 pthread_mutex_lock(&g_fg_history_lock);
 pne_fg_submit_history_add(&g_fg_submit_history, flip_result,
  sequence, generation, (int32_t)handle,
  (int32_t)display_index,
  flip_mode == ORBIS_VIDEO_OUT_FLIP_VSYNC, pne_now_us());
 pthread_mutex_unlock(&g_fg_history_lock);
}
typedef struct PneOwnFlipSurface {
 int prepared;
 int32_t index;
 void *address;
 uint64_t bytes;
 uint64_t generation;
 uint64_t measured_copy_us;
 int register_result;
 int address_distinct;
} PneOwnFlipSurface;

// Prepare the generated surface: direct-memory allocation
// and mapping use the menu app's evidenced sequence
// (WC_GARLIC type 3, CPU R/W + GPU R protection, 64 KiB
// alignment); the attribute is the game's exact captured
// attribute and the index is the first slot after the
// game's range. Content is a timed raw copy of the
// currently displayed buffer (same tiling/layout), which
// also measures the copy budget for the attempt. Caller
// gates this on opt-in + planner surface-missing (stable
// cadence, pending==0); any failure latches the executor.
static const char *own_flip_prepare_surface(
 PneOwnFlipSurface *surface, const PneDispSnapshot *disp,
 const void *current_buffer) {
 const uint64_t need = pne_own_flip_surface_bytes(
  disp->attr.pitchInPixel, disp->attr.height);
 const int32_t index = disp->start + disp->num;
 if (!need || !current_buffer || !g_register_buffers)
  return "own_flip_surface_invalid";
 const uint64_t alloc_bytes =
     (need + 0xffffull) & ~0xffffull;
 off_t direct = -1;
 const int32_t alloc_result = sceKernelAllocateDirectMemory(
  0, (off_t)sceKernelGetDirectMemorySize(),
  (size_t)alloc_bytes, 64 * 1024, 3 /* WC_GARLIC */, &direct);
 void *mapped = NULL;
 int32_t map_result = -1;
 if (alloc_result == 0)
  map_result = sceKernelMapDirectMemory(&mapped,
   (size_t)alloc_bytes, 0x01 | 0x02 | 0x10, 0, direct,
   64 * 1024);
 if (alloc_result != 0 || map_result != 0 || !mapped) {
  final_printf("own_flip_surface prepare_failed alloc=%d "
   "map=%d bytes=%llu\n", alloc_result, map_result,
   (unsigned long long)alloc_bytes);
  return "own_flip_surface_alloc_failed";
 }
 const uint64_t copy_begin = pne_now_us();
 memcpy(mapped, current_buffer, (size_t)need);
 const uint64_t copy_us = pne_now_us() - copy_begin;
 int address_distinct = mapped != current_buffer;
 for (int32_t i = 0; i < disp->num; ++i)
  if (disp->buffers[i] == mapped) address_distinct = 0;
 PneVideoOutBufferAttribute attr = disp->attr;
 void *addresses[1] = {mapped};
 atomic_store(&g_own_reg_handle, disp->handle);
 atomic_store(&g_own_reg_index, index);
 atomic_store(&g_own_reg_active, true);
 const int32_t register_result = g_register_buffers(
  disp->handle, index, addresses, 1, &attr);
 atomic_store(&g_own_reg_active, false);
 surface->prepared = 1;
 surface->index = index;
 surface->address = mapped;
 surface->bytes = alloc_bytes;
 surface->generation = disp->generation;
 surface->measured_copy_us = copy_us;
 surface->register_result = register_result;
 surface->address_distinct = address_distinct;
 const PneOwnFlipSurfaceInput qualify = {
  index, disp->start, disp->num, 1, address_distinct,
  register_result, disp->attr.pitchInPixel,
  disp->attr.height, alloc_bytes, disp->generation,
  disp->generation};
 const char *blocker = pne_own_flip_surface_blocker(&qualify);
 final_printf("own_flip_surface prepared index=%d bytes=%llu "
  "copy_us=%llu register=%d distinct=%d blocker=%s "
  "gen=%llu\n", index, (unsigned long long)alloc_bytes,
  (unsigned long long)copy_us, register_result,
  address_distinct, blocker,
  (unsigned long long)disp->generation);
 return blocker;
}

// One-shot own-flip submission attempt, shared by the flip
// event and the pre-midpoint phase sample (fg_pending_diag.h).
// Caller already closed planner+executor decide (pending==0
// and gpu_pending==0 at this instant, qualified surface,
// opt-in, copy budget). Content is always the raw copy of
// the displayed buffer, labelled raw_copy with
// may_present_generated=0: this attempt IS the own-flip /
// pacing / fallback proof, so midpoint synthesis behind
// those same proofs (fg_synthesis_gate.h requires
// own_flip_proven + pacing + fallback) is circular here and
// can never close on the one-shot attempt. The previous
// wiring called synthesis with identity/layout/coherence/
// decision/cost evidence hardcoded 0 and, with the synthesis
// opt-in on (menu x2 arms it together with own-flip),
// aborted and latched the executor on
// fg_synthesis_tiled_surface_unproven -- x2 could therefore
// never produce the own-flip proof at all, a dead gate, not
// a fail-closed one. Generated presentation is the
// substitute stage-2 path, whose stage-1 raw proof already
// follows this same rule (raw proof first, synthesized
// content only after, never raw presented as generated).
// Exact midpoint-synthesis blocker, logged every attempt:
// fg_synthesis_own_flip_unproven (or opt-in missing). Then
// submit only if still inside the planner deadline; aborting
// (no flip) beats stale/off-pace content.
static void own_flip_attempt_submit(
 PneOwnFlipExec *exec, PneOwnFlipSurface *surface,
 const PneDispSnapshot *disp, int32_t rel, int32_t current,
 const PneOwnFlipPlan *plan, int32_t handle, int *aborts,
 uint64_t previous_present_us, int fg_synthesis_opt_in,
 uint32_t cadence_intervals) {
 (void)cadence_intervals;
 const uint64_t need = pne_own_flip_surface_bytes(
  disp->attr.pitchInPixel, disp->attr.height);
 final_printf("fg_synthesis blocker=%s synthesized=0 "
  "may_present_generated=0 blocks=0/0/0 measured_us=0 "
  "gen=%llu\n",
  fg_synthesis_opt_in ? "fg_synthesis_own_flip_unproven"
                      : "fg_synthesis_opt_in_missing",
  (unsigned long long)disp->generation);
 const char *content = "raw_copy";
 {
  const uint64_t copy_begin = pne_now_us();
  memcpy(surface->address, disp->buffers[rel], (size_t)need);
  surface->measured_copy_us = pne_now_us() - copy_begin;
 }
 const uint64_t submit_us = pne_now_us();
 if (!need || submit_us > plan->submit_by_us) {
  ++*aborts;
  final_printf("own_flip abort reason=midpoint_missed "
   "aborts=%d copy_us=%llu gen=%llu\n", *aborts,
   (unsigned long long)surface->measured_copy_us,
   (unsigned long long)disp->generation);
  if (*aborts >= 3)
   pne_own_flip_exec_latch(exec, "own_flip_midpoint_missed");
  return;
 }
 pne_own_flip_exec_set_content(exec, 0);
 const int32_t flip_result = g_submit_flip(
  handle, surface->index, ORBIS_VIDEO_OUT_FLIP_VSYNC,
  PNE_OWN_FLIP_ARG);
 pne_own_flip_exec_record_submit(exec, disp->generation,
  surface->index, current, (uint32_t)(disp->num + 1),
  disp->start, disp->num,
  plan->interval_us, previous_present_us, submit_us,
  flip_result);
 final_printf("own_flip_submit result=%d index=%d "
  "previous=%d content=%s may_present_generated=%d "
  "interval_us=%llu blocker=%s gen=%llu\n",
  flip_result, surface->index, current, content,
  pne_own_flip_may_present_generated(exec),
  (unsigned long long)plan->interval_us,
  pne_own_flip_exec_blocker(exec),
  (unsigned long long)disp->generation);
}

// Dedicated export-verification thread, started at
// plugin_load: streams the audited packed stage in 64 KiB
// chunks (pne_export_verify_stream) and logs begin + one
// terminal done line (verified/fed/reason) exactly once per
// load, independent of the toggle, the flip-event
// registration, the pixels probe and the bubble gate. The
// flip thread re-logs the stored verdict on first sight
// (export_verify status ...) because a load-time line
// predates every klog capture. Device 2026-12-12: hashing
// the staged 147 MB DLSZIKA weights at load froze the title
// before its menu (packed stage was absent, so earlier
// builds verified instantly). The thread therefore stays
// dormant until display registration + 10 s settle (45 s
// fallback) and yields 5 ms per 256 KiB, keeping disk/CPU
// contention off the title's loading path; unload aborts
// at the next slice/yield. Peak RAM is one 64 KiB chunk
// plus verifier state --
// the 147,683,778-byte stage is never loaded into RAM.
// Absent / short / overlong / wrong-hash / read-error all
// leave g_export_verified at 0; nothing is fabricated or
// retried.
static int pne_export_verify_yield(void* arg) {
 (void)arg;
 if (!atomic_load(&g_running)) return 0;
 sceKernelUsleep(5000);
 return 1;
}

// Verify one pinned file by streaming it in bounded
// chunks. Returns verified; *fed_out/*reason_out always
// name the exact outcome (missing/init/short/overlong/
// digest/read-error/aborted), never a bare failure.
static int verify_pinned_file(const char* path,
 uint64_t expected_bytes, const char* expected_hex,
 uint8_t* chunk, uint64_t* fed_out, int* reason_out) {
 *fed_out = 0;
 FILE* f = fopen(path, "rb");
 if (!f) {
  *reason_out = PNE_EXPORT_REASON_MISSING;
  return 0;
 }
 PneExportVerifier verifier;
 if (!pne_export_verifier_init(&verifier, expected_bytes,
      expected_hex)) {
  fclose(f);
  *reason_out = PNE_EXPORT_REASON_INIT_FAILED;
  return 0;
 }
 PneExportVerifyResult result;
 pne_export_verify_stream(f, &verifier, chunk,
  PNE_EXPORT_VERIFY_CHUNK_BYTES, pne_export_verify_yield,
  NULL, &result);
 fclose(f);
 *fed_out = result.fed;
 if (!atomic_load(&g_running)) {
  *reason_out = PNE_EXPORT_REASON_ABORTED;
  return 0;
 }
 *reason_out = pne_export_stream_reason(&result,
  expected_bytes);
 return result.verified;
}

static void* export_verify_thread(void* arg) {
 (void)arg;
 // Dormant until the title is past entry loading (see
 // above): registration + 10 s, else 45 s fallback. No
 // file IO or hashing before that point.
 {
  const char* reason = "fallback_45s";
  for (int slices = 0; slices < 180 &&
       atomic_load(&g_running); ++slices) {
   PneDispSnapshot disp;
   (void)disp_snapshot(&disp);
   if (disp.num > 0) { reason = "registration"; break; }
   sceKernelUsleep(250000);
  }
  if (reason[0] == 'r')
   for (int i = 0; i < 40 && atomic_load(&g_running); ++i)
    sceKernelUsleep(250000);
  if (!atomic_load(&g_running)) {
   atomic_store(&g_export_reason, PNE_EXPORT_REASON_ABORTED);
   atomic_store(&g_export_state, 2);
   atomic_store(&g_dlszika_reason, PNE_EXPORT_REASON_ABORTED);
   atomic_store(&g_dlszika_state, 2);
   return NULL;
  }
  final_printf("export_verify wake reason=%s "
   "load_offset_us=%llu\n", reason,
   (unsigned long long)(pne_now_us() - g_load_us));
 }
 static uint8_t export_chunk[PNE_EXPORT_VERIFY_CHUNK_BYTES];
 uint64_t fed = 0;
 int reason = PNE_EXPORT_REASON_NONE;
 atomic_store(&g_export_state, 1);
 final_printf("export_verify begin bytes=%llu path=%s\n",
  (unsigned long long)PNE_AUDITED_STAGE_BYTES,
  PNE_AUDITED_STAGE_PATH);
 const int verified = verify_pinned_file(
  PNE_AUDITED_STAGE_PATH, PNE_AUDITED_STAGE_BYTES,
  PNE_AUDITED_STAGE_SHA256_HEX, export_chunk, &fed, &reason);
 atomic_store(&g_export_fed, fed);
 atomic_store(&g_export_verified, verified);
 atomic_store(&g_export_reason, reason);
 atomic_store(&g_export_state, 2);
 final_printf("export_verify done verified=%d fed=%llu "
  "reason=%s\n", verified, (unsigned long long)fed,
  pne_export_reason_name(reason));
 if (!atomic_load(&g_running)) {
  atomic_store(&g_dlszika_reason, PNE_EXPORT_REASON_ABORTED);
  atomic_store(&g_dlszika_state, 2);
  return NULL;
 }
 // DLSZIKA staged pair: manifest first (its pinned digest
 // is the 106-block/157-tensor graph identity), then the
 // weights. Both must verify; either failure names itself.
 atomic_store(&g_dlszika_state, 1);
 final_printf("dlszika_export begin blocks=%u tensors=%u "
  "manifest_bytes=%llu weights_bytes=%llu\n",
  PNE_DLSZIKA_BLOCKS, PNE_DLSZIKA_TENSORS,
  (unsigned long long)PNE_DLSZIKA_MANIFEST_BYTES,
  (unsigned long long)PNE_DLSZIKA_WEIGHTS_BYTES);
 uint64_t manifest_fed = 0, weights_fed = 0;
 int manifest_reason = PNE_EXPORT_REASON_NONE;
 int weights_reason = PNE_EXPORT_REASON_NONE;
 const int manifest_ok = verify_pinned_file(
  PNE_DLSZIKA_MANIFEST_PATH, PNE_DLSZIKA_MANIFEST_BYTES,
  PNE_DLSZIKA_MANIFEST_SHA256_HEX, export_chunk,
  &manifest_fed, &manifest_reason);
 atomic_store(&g_dlszika_manifest_fed, manifest_fed);
 int weights_ok = 0;
 if (manifest_ok && atomic_load(&g_running))
  weights_ok = verify_pinned_file(
   PNE_DLSZIKA_WEIGHTS_PATH, PNE_DLSZIKA_WEIGHTS_BYTES,
   PNE_DLSZIKA_WEIGHTS_SHA256_HEX, export_chunk,
   &weights_fed, &weights_reason);
 atomic_store(&g_dlszika_weights_fed, weights_fed);
 const int dlszika_verified = manifest_ok && weights_ok;
 const int dlszika_reason = !manifest_ok ? manifest_reason
  : (!atomic_load(&g_running) ? PNE_EXPORT_REASON_ABORTED
     : weights_reason);
 atomic_store(&g_dlszika_verified, dlszika_verified);
 atomic_store(&g_dlszika_reason, dlszika_reason);
 atomic_store(&g_dlszika_state, 2);
 final_printf("dlszika_export done verified=%d blocks=%u "
  "tensors=%u manifest_fed=%llu weights_fed=%llu "
  "manifest_reason=%s weights_reason=%s reason=%s "
  "dispatch=0\n", dlszika_verified, PNE_DLSZIKA_BLOCKS,
  PNE_DLSZIKA_TENSORS,
  (unsigned long long)manifest_fed,
  (unsigned long long)weights_fed,
  pne_export_reason_name(manifest_reason),
  pne_export_reason_name(weights_reason),
  pne_export_reason_name(dlszika_reason));
 return NULL;
}
// v15 pixels probe: decoupled from the bubble gate (v13
// never logged pixels_probe because the gate never became
// ready). Runs on every flip event once its own inputs
// hold -- registration stored, layout qualified, scanout
// proven, same generation -- and proves two CONSECUTIVE
// frames (ring +1, dt in (0,100ms]) with a 64x64 tile
// checksum read at each frame's own flip instant. No GPU
// fence or bubble draw is required, and nothing here
// authorizes dispatch/presentation; *pixels_ok_cached only
// feeds the existing neural/FG gate input. Extracted so
// the flip thread can order it around the bubble draw:
// before the draw while the pair is unproven (the checksum
// must read pristine game pixels, not the bubble), after
// the draw once proven for this generation (feed() then
// validates preconditions only and reads no pixels, so it
// must not consume scanout window ahead of the write).
static void run_pixels_probe(PnePixelsProbe *pixels_probe,
 uint64_t *logged_generation, uint64_t *blocker_logged_generation,
 const char **last_blocker, int *pixels_ok_cached,
 const PneDispSnapshot *disp, const PneBubbleGateInput *gate,
 int registration_stored, int32_t rel, int32_t current_buffer,
 uint64_t event_us) {
 const PnePixelsProbeInput probe_in = {
  disp->generation, registration_stored,
  gate->layout_qualified, gate->scanout_proven, disp->start,
  disp->num, rel, current_buffer, event_us,
  (const uint8_t*)disp->buffers[rel],
  (uint32_t)disp->attr.pixelFormat, disp->attr.tilingMode,
  disp->attr.width, disp->attr.height, disp->attr.pitchInPixel};
 const int probe_coherent =
     pne_pixels_probe_feed(pixels_probe, &probe_in);
 *pixels_ok_cached = probe_coherent;
 if (probe_coherent &&
     *logged_generation != disp->generation) {
  *logged_generation = disp->generation;
  const PneNeuralFgGateInput nfg = {
   registration_stored, gate->identity_proven,
   gate->layout_qualified, gate->scanout_proven,
   gate->gpu_fence_proven, *pixels_ok_cached,
   atomic_load(&g_export_verified)};
  final_printf("pixels_probe cur_ok=%d prev_ok=%d "
   "cur_sum=%016llx prev_sum=%016llx "
   "prev_rel=%d cur_rel=%d dt_us=%llu gen=%llu\n",
   pixels_probe->cur_ok, pixels_probe->prev_ok,
   (unsigned long long)pixels_probe->cur_sum,
   (unsigned long long)pixels_probe->prev_sum,
   pixels_probe->prev_rel, pixels_probe->cur_rel,
   (unsigned long long)pixels_probe->dt_us,
   (unsigned long long)disp->generation);
  final_printf("neural_fg_gate ready=%d blocker=%s gen=%llu "
   "export_state=%d export_verified=%d\n",
   pne_neural_fg_gate_ready(&nfg),
   pne_neural_fg_gate_blocker(&nfg),
   (unsigned long long)disp->generation,
   atomic_load(&g_export_state),
   atomic_load(&g_export_verified));
 } else if (!probe_coherent) {
  // Blocker visibility: the v13 failure mode was silence.
  // Log each distinct blocker once per generation (the
  // arming state is routine, not a blocker to report).
  const char* blocker = pne_pixels_probe_blocker(pixels_probe);
  if (strcmp(blocker, "awaiting_consecutive_frame") != 0 &&
      (*blocker_logged_generation != disp->generation ||
       *last_blocker != blocker)) {
   *blocker_logged_generation = disp->generation;
   *last_blocker = blocker;
   final_printf("pixels_probe blocker=%s gen=%llu\n", blocker,
    (unsigned long long)disp->generation);
  }
 }
}

// Sampled tile checksums of both FG pair buffers
// (fg_pair_coherence.h): five 64x64 tiles per buffer,
// read before synthesis and re-read after; any change
// discards the synthesized content unarmed.
static int fg_pair_checksums(const void *previous,
 const void *current, uint32_t pitch, uint32_t width,
 uint32_t height,
 uint64_t sums[PNE_FG_PAIR_TILES_PER_BUFFER * 2u]) {
 const void *buffers[2] = {previous, current};
 for (uint32_t b = 0; b < 2u; ++b) {
  if (!buffers[b]) return 0;
  for (uint32_t t = 0; t < PNE_FG_PAIR_TILES_PER_BUFFER; ++t) {
   uint32_t tile_x = 0, tile_y = 0;
   if (!pne_fg_pair_tile_origin(width, height, t,
        &tile_x, &tile_y) ||
       !pne_pixels_tile_checksum(
        (const uint8_t*)buffers[b], pitch, width, height,
        tile_x, tile_y, PNE_FG_PAIR_TILE, PNE_FG_PAIR_TILE,
        &sums[b * PNE_FG_PAIR_TILES_PER_BUFFER + t]))
    return 0;
  }
 }
 return 1;
}

// Re-log the terminal export verdict once, in the flip
// thread, on the first processed flip after the export
// thread finishes (state==2). The export thread's own line
// was emitted at load, before any klog capture starts (the
// klog reader captures a live stream, not a replay). The
// v15 placement re-logged only inside the ready-gated
// dispatch block, so on a title whose bubble gate never
// becomes ready (the v13 state) a gameplay capture showed
// the gate naming export_unverified but never the reason
// -- the same silence the re-log was added to fix. Called
// on the first flip after state==2, gate or no gate, but
// AFTER the bubble draw on ready flips: a one-time klog
// line must not consume scanout window ahead of the write.
static void log_export_status_once(void) {
 static int export_status_logged = 0;
 static int dlszika_status_logged = 0;
 if (atomic_load(&g_export_state) == 2 && !export_status_logged) {
  export_status_logged = 1;
  final_printf("export_verify status state=2 verified=%d "
   "fed=%llu reason=%s\n",
   atomic_load(&g_export_verified),
   (unsigned long long)atomic_load(&g_export_fed),
   pne_export_reason_name(atomic_load(&g_export_reason)));
 }
 if (atomic_load(&g_dlszika_state) == 2 &&
     !dlszika_status_logged) {
  dlszika_status_logged = 1;
  final_printf("dlszika_export status state=2 verified=%d "
   "blocks=%u tensors=%u manifest_fed=%llu "
   "weights_fed=%llu reason=%s dispatch=0\n",
   atomic_load(&g_dlszika_verified), PNE_DLSZIKA_BLOCKS,
   PNE_DLSZIKA_TENSORS,
   (unsigned long long)atomic_load(&g_dlszika_manifest_fed),
   (unsigned long long)atomic_load(&g_dlszika_weights_fed),
   pne_export_reason_name(atomic_load(&g_dlszika_reason)));
 }
}

// Flip-event thread: registers for flip events on the
// captured game VideoOut handle (once per handle) and draws
// the bubble into the buffer the event just put on scanout.
// Fail-closed: no resolved AddFlipEvent, no equeue, or a
// rejected registration means no bubble draw at all --
// never a fallback to the tearing submit-hook write.

/* Internal screenshot (docs/AUTOMATION_PIPELINE.md): input thread
   polls the exact-token request file; flip thread copies the
   displayed surface raw once; writer thread dumps raw+meta to
   /data/GoldHEN/ for FTP pull + host de-tile. Fail-closed: any
   unqualified surface/allocation/write logs and captures nothing.
   Meta is written last: its presence means the raw dump is whole. */
static atomic_bool g_screenshot_pending = ATOMIC_VAR_INIT(false);
typedef struct PneScreenshotJob {
 void *raw; uint64_t bytes;
 int32_t format, tiling; uint32_t width, height, pitch;
} PneScreenshotJob;
static void *screenshot_writer(void *arg) {
 PneScreenshotJob *job = (PneScreenshotJob *)arg;
 FILE *f = fopen(PNE_SCREENSHOT_RAW_PATH, "wb");
 size_t wrote = f ? fwrite(job->raw, 1, (size_t)job->bytes, f) : 0;
 if (f) fclose(f);
 if (wrote == (size_t)job->bytes) {
  FILE *m = fopen(PNE_SCREENSHOT_META_PATH, "wb");
  if (m) {
   fprintf(m, "format=0x%08x tiling=%d width=%u height=%u "
    "pitch=%u bytes=%llu\n", (uint32_t)job->format, job->tiling,
    job->width, job->height, job->pitch,
    (unsigned long long)job->bytes);
   fclose(m);
  }
  final_printf("screenshot done bytes=%llu %ux%u pitch=%u "
   "tiling=%d format=0x%08x\n", (unsigned long long)job->bytes,
   job->width, job->height, job->pitch, job->tiling,
   (uint32_t)job->format);
 } else {
  final_printf("screenshot failed wrote=%llu of %llu\n",
   (unsigned long long)wrote, (unsigned long long)job->bytes);
 }
 free(job->raw); free(job);
 return NULL;
}
static void screenshot_maybe_capture(const PneDispSnapshot *disp,
                                     int32_t rel) {
 if (!atomic_exchange(&g_screenshot_pending, false)) return;
 uint64_t bytes = pne_screenshot_surface_bytes(
  disp->attr.pixelFormat, disp->attr.tilingMode, disp->attr.width,
  disp->attr.height, disp->attr.pitchInPixel);
 if (!bytes || rel < 0 || !disp->buffers[rel]) {
  final_printf("screenshot refused unqualified surface\n");
  return;
 }
 PneScreenshotJob *job = (PneScreenshotJob *)malloc(sizeof(*job));
 if (!job) { final_printf("screenshot refused alloc\n"); return; }
 job->raw = malloc((size_t)bytes);
 if (!job->raw) {
  free(job); final_printf("screenshot refused alloc raw\n"); return;
 }
 memcpy(job->raw, disp->buffers[rel], (size_t)bytes);
 job->bytes = bytes; job->format = disp->attr.pixelFormat;
 job->tiling = disp->attr.tilingMode; job->width = disp->attr.width;
 job->height = disp->attr.height; job->pitch = disp->attr.pitchInPixel;
 OrbisPthread writer;
 if (scePthreadCreate(&writer, NULL, screenshot_writer, job,
                      "pne_shot") != 0) {
  final_printf("screenshot refused writer thread\n");
  free(job->raw); free(job);
 }
}
/* Input-thread poll (~50 ms cadence): exact token only. Arms the
   flip thread the same way the toggle does, so capture works
   without Cima+X; overlay itself stays off. */
static void screenshot_poll_request(void);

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
 PneBubbleScanoutEvidence scanout = {0, 0, 0};
 int gate_ready_logged = 0;
 // bubble_drawn proof is not one-shot-for-life: it re-logs
 // on the first drawn flip of each generation (toggle-off,
 // gate loss and re-registration reset it below) and then
 // every PNE_OVERLAY_LOG_INTERVAL_FLIPS drawn flips, with
 // the draw delay/cost, so a later capture still proves
 // the bubble is drawing -- and how late -- instead of
 // only proving it drew once at some earlier toggle.
 uint64_t bubble_drawn_logged_generation = 0;
 unsigned bubble_drawn_since_log = 0;
 uint64_t pixels_probe_logged_generation = 0;
 uint64_t pixels_probe_blocker_logged_generation = 0;
 const char* pixels_probe_last_blocker = NULL;
 PnePixelsProbe pixels_probe;
 pne_pixels_probe_reset(&pixels_probe);
 int pixels_ok_cached = 0;
 // Boundary-vector evidence, loaded once after export
 // verification; absent/unpinned keeps semantics blocked
 // with the exact named blocker (boundary_vectors.h).
 int boundary_state = 0;
 PneBoundaryVectorsResult boundary = {0};
 boundary.blocker = "boundary_vectors_missing";
 // Real flip-event cadence for the own-flip planner.
 PneFlipCadence cadence = {0};
 // Own-flip executor state (own_flip_exec.h): pending-depth
 // evidence, one-shot attempt, prepared surface, opt-in.
 PneOwnFlipPendingEvidence pending_evidence = {0};
 PneOwnFlipExec own_flip_exec;
 pne_own_flip_exec_init(&own_flip_exec);
 PneOwnFlipSurface own_surface = {0, -1, NULL, 0, 0, 0, -1, 0};
 uint64_t pending_logged_generation = 0;
 int32_t pending_logged_min = -2;
 PneFgOptIns fg_opt_ins = {0};
 int own_flip_opt_in = 0;
 int fg_synthesis_opt_in = 0;
 int fg_substitute_opt_in = 0;
 const char *last_fg_substitute_blocker = NULL;
 const char *last_fg_synthesis_blocker = NULL;
 uint64_t fg_stage_logged_generation = 0;
 const char *last_fg_stage_blocker = NULL;
 const char *last_fg_stage_decision = NULL;
 const char *last_fg_stage_pair = NULL;
 uint64_t last_fg_stage_cost_us = 0;
 uint64_t neural_gate_logged_generation = 0;
 const char *last_neural_gate_blocker = NULL;
 int fg_synthesis_attempts = 0;
 uint32_t fg_last_proven_presentations = 0;
 int fg_calibration_attempts = 0;
 int fg_cost_calibrated = 0;
 uint64_t fg_measured_cost_us = 0;
 uint32_t fg_calibration_blocks_total = 0;
 uint32_t fg_calibration_blocks_matched = 0;
 int fg_layout_proven = 0;
 int fg_layout_neo = 0;
 const char *fg_decision_blocker = "fg_decision_mode_off";
 const char *fg_pair_blocker = "fg_submit_history_missing";
 int fg_pixels_coherent = 0;
 const char *fg_coherence_blocker =
  "fg_pair_coherence_not_evaluated";
 // FG evidence (calibrated cost, layout, attempt budgets)
 // describes one registration generation/geometry; a
 // re-registration must not inherit it. Surface re-preps
 // are bounded: each prepared surface retains its direct
 // memory for the load, so unbounded re-registration must
 // latch by name instead of leaking a surface per change.
 uint64_t fg_evidence_generation = 0;
 int own_surface_preps = 0;
 pthread_mutex_lock(&g_fg_substitute_lock);
 pne_fg_substitute_init(&g_fg_substitute);
 pthread_mutex_unlock(&g_fg_substitute_lock);
 int own_flip_aborts = 0;
 const char *last_own_flip_blocker = NULL;
 // Phase-bucketed pending evidence (fg_pending_diag.h):
 // pending=3 was only ever sampled at flip instants, so a
 // queue draining before the midpoint was indistinguishable
 // from one that never drains. Bucket 0 is fed at the event;
 // buckets 1-3 are read-only GetFlipStatus polls woken by the
 // equeue wait timeout between events.
 PneFgPendingPhase fg_phase;
 pne_fg_pending_phase_reset(&fg_phase, 0);
 uint32_t fg_phase_mask = 0;
 int32_t fg_event_current = -1;
 const char *fg_phase_logged_verdict = NULL;
 uint64_t fg_phase_logged_generation = 0;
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
   pne_bubble_scanout_reset(&scanout);
   pne_pixels_probe_reset(&pixels_probe);
   pixels_probe_logged_generation = 0;
   pixels_probe_blocker_logged_generation = 0;
   pixels_probe_last_blocker = NULL;
   gate_ready_logged = 0;
   bubble_drawn_logged_generation = 0;
   bubble_drawn_since_log = 0;
   pne_nr_runtime_set_bubble_write_authorized(0);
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
  // Wake at the next pending-phase target (quarter/midpoint/
  // three-quarter) while diagnosis is inconclusive, or while
  // an opted-in one-shot attempt could still use a drained
  // queue. Read-only status polls only; if the wait timeout
  // semantics differ on device, no phase sample is fed and
  // the verdict honestly stays coverage-unproven.
  if (registered_handle != 0 && g_get_flip_status &&
      cadence.generation == disp.generation &&
      pne_nr_runtime_overlay_on() &&
      (!pne_fg_pending_phase_coverage_proven(&fg_phase) ||
       (own_flip_opt_in == 1 &&
        own_flip_exec.state == PNE_OWN_FLIP_IDLE))) {
   const uint64_t fg_interval =
       pne_flip_cadence_avg_us(&cadence);
   const uint64_t fg_target = pne_fg_phase_next_target_us(
       cadence.last_event_us, fg_interval, fg_phase_mask);
   const uint64_t fg_now = pne_now_us();
   if (fg_target && fg_now < cadence.last_event_us + fg_interval) {
    const uint64_t fg_delta =
        fg_target > fg_now ? fg_target - fg_now : 1000;
    timeout_us = fg_delta < 100000
        ? (OrbisKernelUseconds)fg_delta : 100000;
   }
  }
  const int wait_result =
      sceKernelWaitEqueue(queue, &event, 1, &out, &timeout_us);
  if (wait_result != 0 || out < 1) {
   // Anti-spin for EVERY no-event outcome: a success return
   // with out==0 (timeout semantics are not evidenced in
   // this repo) previously looped with no sleep at all --
   // disp_snapshot/overlay_on mutex churn at full CPU,
   // contending the submit thread's record_flip locks.
   // Phase sample between flip events (see fg_phase above).
   if (registered_handle != 0 && g_get_flip_status &&
       pne_nr_runtime_overlay_on() &&
       disp_snapshot(&disp) &&
       disp.handle == registered_handle &&
       cadence.generation == disp.generation) {
    const uint64_t fg_interval =
        pne_flip_cadence_avg_us(&cadence);
    const uint64_t fg_target = pne_fg_phase_next_target_us(
        cadence.last_event_us, fg_interval, fg_phase_mask);
    const uint64_t fg_now = pne_now_us();
    if (fg_target && fg_now >= fg_target &&
        fg_now < cadence.last_event_us + fg_interval) {
     OrbisVideoOutFlipStatus pst = {0};
     const int32_t pst_result =
         g_get_flip_status(registered_handle, &pst);
     const int32_t bucket = pne_fg_pending_phase_add(
         &fg_phase, disp.generation, pst_result,
         pst.numFlipPending, pst.numGpuFlipPending,
         cadence.last_event_us, fg_interval, fg_now);
     if (bucket > 0) {
      fg_phase_mask |= 1u << (uint32_t)bucket;
      const char *verdict =
          pne_fg_pending_phase_verdict(&fg_phase);
      if (verdict != fg_phase_logged_verdict ||
          fg_phase_logged_generation != disp.generation) {
       fg_phase_logged_verdict = verdict;
       fg_phase_logged_generation = disp.generation;
       final_printf("fg_pending_phase verdict=%s "
        "min_pending=%d/%d/%d/%d samples=%u/%u/%u/%u "
        "constant_pending=%d buffers=%d interval_us=%llu "
        "vsync=%s gen=%llu\n", verdict,
        fg_phase.min_pending[0], fg_phase.min_pending[1],
        fg_phase.min_pending[2], fg_phase.min_pending[3],
        fg_phase.samples[0], fg_phase.samples[1],
        fg_phase.samples[2], fg_phase.samples[3],
        fg_phase.constant_pending, disp.num,
        (unsigned long long)fg_interval,
        pne_fg_midpoint_vsync_class(fg_interval, 0),
        (unsigned long long)disp.generation);
      }
      // Quarter phase: the only pre-midpoint sample with copy
      // time left. Re-run the unchanged planner+executor
      // decide with pending sampled now; submission still
      // requires pending==0/gpu_pending==0 at this instant.
      if (bucket == 1 &&
          own_flip_exec.state == PNE_OWN_FLIP_IDLE &&
          !atomic_load(&g_fg_substitute_armed) &&
          own_flip_opt_in == 1 && own_surface.prepared) {
       const PneOwnFlipSurfaceInput psurface_in = {
        own_surface.index, disp.start, disp.num, 1,
        own_surface.address_distinct,
        own_surface.register_result, disp.attr.pitchInPixel,
        disp.attr.height, own_surface.bytes, disp.generation,
        own_surface.generation};
       const int psurface_qualified =
           pne_own_flip_surface_qualified(&psurface_in);
       const PneFgMidpointInput min_in = {
        {g_submit_flip != NULL, &cadence, disp.generation,
         pst.numFlipPending, psurface_qualified,
         own_flip_opt_in, fg_now},
        psurface_qualified, pst_result == 0,
        pst.currentBuffer, fg_event_current, disp.start,
        disp.num, pst.numGpuFlipPending,
        own_surface.measured_copy_us};
       PneOwnFlipPlan mplan;
       const char *mdecide = pne_fg_midpoint_decide(
           &own_flip_exec, &min_in, &mplan);
       if (!strcmp(mdecide, "none")) {
        const int32_t mrel = pst.currentBuffer - disp.start;
        if (mrel >= 0 && mrel < disp.num &&
            disp.buffers[mrel])
         own_flip_attempt_submit(&own_flip_exec,
          &own_surface, &disp, mrel, pst.currentBuffer,
          &mplan, registered_handle, &own_flip_aborts,
          cadence.last_event_us, fg_synthesis_opt_in == 1,
          cadence.intervals);
       } else if (mdecide != last_own_flip_blocker) {
        last_own_flip_blocker = mdecide;
        final_printf("fg_midpoint decide blocker=%s "
         "pending=%d gpu_pending=%d gen=%llu\n", mdecide,
         pst.numFlipPending, pst.numGpuFlipPending,
         (unsigned long long)disp.generation);
       }
      }
     }
    }
   }
   sceKernelUsleep(1000);
   continue;
  }
  // Consume exactly one submitted-flip record per event,
  // even when the overlay is off, so pairing never drifts.
  // Drain to the newest queued event (0.25 freshness): a
  // starved flip thread must not draw for stale events one
  // by one (0.24: <600 events in ~3900 flips). Each drained
  // event still pops one flip record, preserving pairing.
  {
   uint32_t drained = 0;
   bool drain_abort = false;
   for (int i = 0; i < 8; ++i) {
    OrbisKernelEvent extra;
    int extra_out = 0;
    OrbisKernelUseconds zero_timeout = 0;
    if (sceKernelWaitEqueue(queue, &extra, 1, &extra_out,
         &zero_timeout) != 0 || extra_out < 1)
     break;
    PneFlipRecord dropped = {0, -1, 0, 0, 0};
    if (!flip_queue_pop(&dropped, pne_now_us())) {
     // Pairing lost mid-drain: abort this event entirely,
     // never draw from an invalid record (0.26).
     drain_abort = true;
     break;
    }
    ++drained;
   }
   if (drained)
    atomic_fetch_add(&g_overlay_drained_events, drained);
   if (drain_abort) {
    flip_queue_reset();  // resync pairing for next event
    continue;
   }
  }
  PneFlipRecord rec = {0, -1, 0, 0, 0};
  const uint64_t event_us = pne_now_us();
  if (!flip_queue_pop(&rec, event_us)) {
   flip_queue_reset();  // resync pairing for next event
   continue;
  }
  // FIFO pairing cannot align at registration (events
  // first fire for flips submitted before this
  // registration, pending=3 on device), so gating evidence
  // on head==current reset the streak forever
  // (scanout_timing_unproven). Evidence/target below use
  // GetFlipStatus.currentBuffer at the flip event itself;
  // the pop above only keeps pairing and validates rec.
  // Fresh snapshot for the draw: the registration may have
  // changed while waiting; never draw from torn globals, and
  // never draw a record from a previous registration.
  if (!disp_snapshot(&disp) || disp.handle != registered_handle) {
   pne_bubble_scanout_reset(&scanout);
   gate_ready_logged = 0;
   bubble_drawn_logged_generation = 0;
   bubble_drawn_since_log = 0;
   pne_nr_runtime_set_bubble_write_authorized(0);
   continue;
  }
  OrbisVideoOutFlipStatus st = {0};
  const int32_t st_result = g_get_flip_status
      ? g_get_flip_status(registered_handle, &st) : -1;
  // Own-flip queue-depth evidence per generation: min_pending
  // decides whether a midpoint flip is schedulable at all on
  // this title (device evidence so far: pending=3). Logged
  // when the generation or its minimum changes; the planner's
  // pending==0 requirement is never relaxed.
  pne_own_flip_pending_add(&pending_evidence, disp.generation,
   st_result, st.numFlipPending, st.numGpuFlipPending);
  if (pending_evidence.samples &&
      (pending_logged_generation != disp.generation ||
       pending_logged_min != pending_evidence.min_pending)) {
   pending_logged_generation = disp.generation;
   pending_logged_min = pending_evidence.min_pending;
   final_printf("own_flip_pending min_pending=%d "
    "max_pending=%d min_gpu_pending=%d samples=%u "
    "max_zero_streak=%u gen=%llu\n",
    pending_evidence.min_pending,
    pending_evidence.max_pending,
    pending_evidence.min_gpu_pending,
    pending_evidence.samples,
    pending_evidence.max_zero_streak,
    (unsigned long long)disp.generation);
  }
  // Observe a submitted own flip before the range check: the
  // generated present (currentBuffer == start+num) is outside
  // the game range and must neither reset scanout evidence
  // nor feed cadence (it would halve the measured interval).
  if (pne_own_flip_exec_observe(&own_flip_exec,
       disp.generation, st_result, st.currentBuffer,
       disp.start, disp.num, event_us))
   final_printf("own_flip_observe state=%d blocker=%s "
    "current=%d gen=%llu\n", (int)own_flip_exec.state,
    pne_own_flip_exec_blocker(&own_flip_exec),
    st.currentBuffer, (unsigned long long)disp.generation);
  // Substitute-next-flip observe, same discipline: generated
  // and substituted-real presents are consumed here and must
  // not feed cadence/scanout evidence (they would halve the
  // measured interval). An armed-but-expired substitution is
  // latched here so it can never fire on a later flip.
  if (atomic_load(&g_fg_substitute_active)) {
   pthread_mutex_lock(&g_fg_substitute_lock);
   if (g_fg_substitute.state == PNE_FG_SUB_ARMED &&
       (disp.generation != g_fg_substitute.generation ||
        event_us > g_fg_substitute.expires_us)) {
    pne_fg_substitute_latch(&g_fg_substitute,
     disp.generation != g_fg_substitute.generation
         ? "fg_substitute_stale_generation"
         : "fg_substitute_arm_expired");
    atomic_store(&g_fg_substitute_armed, false);
    final_printf("fg_substitute latch blocker=%s gen=%llu\n",
     pne_fg_substitute_proof_blocker(&g_fg_substitute),
     (unsigned long long)disp.generation);
   }
   const int sub_changed = pne_fg_substitute_observe(
       &g_fg_substitute, disp.generation, st_result,
       st.currentBuffer, event_us);
   const PneFgSubstituteState sub_state = g_fg_substitute.state;
   const char *sub_blocker =
       pne_fg_substitute_proof_blocker(&g_fg_substitute);
   const int sub_may_present =
       pne_fg_substitute_may_present_generated(&g_fg_substitute);
   if (sub_state == PNE_FG_SUB_DONE ||
       sub_state == PNE_FG_SUB_LATCHED)
    atomic_store(&g_fg_substitute_active, false);
   pthread_mutex_unlock(&g_fg_substitute_lock);
   if (sub_changed) {
    final_printf("fg_substitute_observe state=%d blocker=%s "
     "current=%d may_present_generated=%d gen=%llu\n",
     (int)sub_state, sub_blocker, st.currentBuffer,
     sub_may_present, (unsigned long long)disp.generation);
    if (sub_state == PNE_FG_SUB_PRESENTED ||
        sub_state == PNE_FG_SUB_DONE)
     continue;
   }
  }
  // Overlay off must not drop the one-shot observation: a
  // toggle-off between submit and present would otherwise
  // consume the generated-present/fallback events without
  // feeding observe, stranding the executor in SUBMITTED and
  // losing the only proof attempt. Snapshot/status/pending/
  // observe above are read-only, so they still run while off;
  // only drawing/gating stop here (v15).
  if (!pne_nr_runtime_overlay_on()) {
   pne_bubble_scanout_reset(&scanout);
   gate_ready_logged = 0;
   bubble_drawn_logged_generation = 0;
   bubble_drawn_since_log = 0;
   pne_nr_runtime_set_bubble_write_authorized(0);
   continue;
  }
  if (own_surface.prepared &&
      st_result == 0 &&
      st.currentBuffer == own_surface.index &&
      (own_flip_exec.state != PNE_OWN_FLIP_IDLE ||
       atomic_load(&g_fg_substitute_armed))) {
   // Generated surface on scanout: no bubble draw, no
   // scanout/cadence evidence from this event.
   continue;
  }
  const int32_t rel = pne_nr_runtime_bubble_target_index(
      disp.start, disp.num, st.currentBuffer);
  if (rel < 0 || !disp.buffers[rel]) {
   pne_bubble_scanout_reset(&scanout);
   pne_nr_runtime_set_bubble_write_authorized(0);
   continue;
  }
  // This buffer is on scanout now; after display the title
  // re-renders it, so clear its redraw mark -- the next
  // queueing redraws menu/bubble, while still-queued
  // buffers with unchanged state skip the blit (device
  // 0.21: 941124 px / 6.8ms into every pending buffer on
  // every flip).
  pne_nr_runtime_overlay_buffer_displayed(disp.buffers[rel]);
  screenshot_maybe_capture(&disp, rel);
  // Scanout evidence: 30 consecutive flip events whose
  // status currentBuffer is inside this registration.
  (void)pne_bubble_scanout_add_current(&scanout,
   disp.generation, st_result, st.currentBuffer,
   st.numFlipPending, disp.start, disp.num);
  const uint64_t interval_before_us =
      cadence.generation == disp.generation
          ? pne_flip_cadence_avg_us(&cadence) : 0;
  if (st_result == 0)
   pne_flip_cadence_add(&cadence, disp.generation, event_us);
  // Freshness: event age from the paired record's submit
  // timestamp; older than half the cadence interval skips
  // the draw (counted), never draws stale.
  const uint64_t event_age_us =
      rec.submit_us && event_us > rec.submit_us
          ? event_us - rec.submit_us : 0;
  atomic_store(&g_overlay_event_age_us, event_age_us);
  atomic_store(&g_overlay_queue_depth, flip_queue_depth());
  // 0.27 ROOT FIX: event_age_us is submit->now, and a flip
  // submitted pending intervals before display is ALWAYS
  // older than half an interval (device 0.26: age 68-101ms
  // at 33ms cadence, skipped_stale 13508, attempts frozen
  // at 5, drawn=0 forever). Freshness cannot gate the draw:
  // targets are recomputed from GetFlipStatus.currentBuffer
  // read NOW, so a late-processed event still draws into
  // currently-queued buffers. Count only true queue delay
  // beyond the expected pending depth, for diag only.
  if (interval_before_us &&
      event_age_us > (uint64_t)(st.numFlipPending > 0
          ? st.numFlipPending + 2 : 2) * interval_before_us)
   atomic_fetch_add(&g_overlay_skipped_stale, 1);
  const int menu_open_flip =
      pne_nr_runtime_menu_is_open() != 0;
  // Phase bucket 0 (flip instant) + reset per-interval phase
  // mask; buckets 1-3 are polled between events above.
  fg_event_current = st.currentBuffer;
  fg_phase_mask = 0;
  if (pne_fg_pending_phase_add(&fg_phase, disp.generation,
       st_result, st.numFlipPending, st.numGpuFlipPending,
       cadence.last_event_us,
       pne_flip_cadence_avg_us(&cadence), event_us) == 0)
   fg_phase_mask = 1u << 0;
  pthread_mutex_lock(&g_flip_lock);
  const PneFlipIdentity identity = g_flip_identity;
  pthread_mutex_unlock(&g_flip_lock);
  int registration_stored = disp.num >= 2;
  for (int32_t i = 0; i < disp.num; ++i)
   if (!disp.buffers[i]) registration_stored = 0;
  const PneBubbleGateInput gate = {
   registration_stored,
   pne_flip_identity_index_proven(&identity) &&
    identity.disp_generation == disp.generation &&
    identity.disp_num == disp.num,
   pne_bubble_layout_qualified(
    (uint32_t)disp.attr.pixelFormat, disp.attr.tilingMode,
    disp.attr.width, disp.attr.height, disp.attr.pitchInPixel),
   pne_bubble_scanout_proven(&scanout, disp.generation),
   atomic_load(&g_bubble_gpu_fence_proven) ? 1 : 0};
  const int ready = pne_bubble_gate_ready(&gate);
  pne_nr_runtime_set_bubble_write_authorized(ready);
  // Publish the queued enhance target for the submit hook
  // (gpu_display_enhance.h): next buffer behind scanout,
  // only with a pending flip queued. The displayed buffer's
  // once-per-cycle mark clears here: after display the
  // title re-renders it, so its next queueing may enhance
  // exactly once again.
  {
   const int32_t cur_rel = st.currentBuffer - disp.start;
   if (cur_rel >= 0 && cur_rel < 16)
    atomic_store(&g_gpu_display_enhanced[cur_rel], 0);
   atomic_store(&g_gpu_display_bubble_ready, ready);
   atomic_store(&g_gpu_display_current_rel, cur_rel);
   atomic_store(&g_gpu_display_pending,
    st.numFlipPending > 0 ? st.numFlipPending : 0);
   atomic_store(&g_gpu_display_start, disp.start);
   atomic_store(&g_gpu_display_generation, disp.generation);
   atomic_store(&g_gpu_display_target_rel, ready
    ? pne_gpu_display_queued_target(disp.start, disp.num,
       st.currentBuffer, st.numFlipPending)
    : -1);
  }
  // Draw before heavy work, where safe. The buffer this
  // event put on scanout is being scanned out already:
  // scanout reaches the bubble's top row ~260us after the
  // event, so every pre-draw step is spent from that
  // window. Gate-critical evidence above (scanout streak,
  // identity, layout qualification) must precede the write
  // authorization; everything else defers until after the
  // draw: the pixels probe once its pair is proven for
  // this generation (feed() then reads no pixels), the
  // export-verdict re-log, the gate-ready line and the
  // dispatch/own-flip work below (boundary-vector file
  // read, surface prep, neural/FG evaluation -- the v15
  // order ran those first and drew last, tearing the
  // bubble). While the pixels pair is still unproven the
  // probe runs BEFORE the draw: its 64x64 checksum must
  // read pristine game pixels, not the bubble just drawn
  // into the same corner, and that costs only the flips
  // until the pair proves. The own-flip prep below copies
  // this buffer after the draw, so a generated frame keeps
  // the bubble instead of losing it.
  const int pixels_proven_this_gen =
      pixels_probe.coherent &&
      pixels_probe.probe_generation == disp.generation;
  int pixels_probe_ran = 0;
  if ((!ready || !pixels_proven_this_gen) &&
      !menu_open_flip) {
   run_pixels_probe(&pixels_probe,
    &pixels_probe_logged_generation,
    &pixels_probe_blocker_logged_generation,
    &pixels_probe_last_blocker, &pixels_ok_cached, &disp,
    &gate, registration_stored, rel, st.currentBuffer,
    event_us);
   pixels_probe_ran = 1;
  }
  if (!ready) {
   log_export_status_once();
   bubble_drawn_logged_generation = 0;
   bubble_drawn_since_log = 0;
   if (scanout.consecutive != 0 &&
       (scanout.consecutive % PNE_BUBBLE_SCANOUT_MIN_EVENTS) == 0)
    final_printf("bubble_gate blocker=%s scanout=%u "
     "current=%d pending=%d gen=%llu\n",
     pne_bubble_gate_blocker(&gate), scanout.consecutive,
     st.currentBuffer, st.numFlipPending,
     (unsigned long long)disp.generation);
   // overlay_diag from the flip thread, throttled by
   // log_overlay_diag itself: the only other caller is
   // record_flip_for_overlay, which the normal
   // (display-write-gated, not recording) submit hook never
   // reaches -- it takes the passthrough branch -- so in
   // the normal path the diag line never logged at all and
   // a capture could not name the draw blocker/cost.
   // flip_result here is the GetFlipStatus result.
   log_overlay_diag(st_result, 1, 1, (uint32_t)st.currentBuffer,
    disp.start, disp.num);
   // FG is independent of the bubble gate (fg_synthesis_gate.h
   // pne_fg_evaluation_allowed): a title whose bubble never
   // proves must still evaluate an opted-in FG stage, or the
   // arm/surface/opt-in reads below are unreachable and
   // may_present_generated=0 names no FG blocker (a600648).
   // Opt-ins are refreshed here so the decision
   // does not depend on the bubble ever becoming ready; with
   // no FG opt-in this is the exact previous continue, and
   // with one the bubble draw below is skipped (ready==0).
   if (!menu_open_flip) {
    fg_refresh_opt_ins(&fg_opt_ins, pne_now_us());
    own_flip_opt_in = fg_opt_ins.own_flip;
    fg_synthesis_opt_in = fg_opt_ins.synthesis;
    fg_substitute_opt_in = fg_opt_ins.substitute;
   }
   if (!pne_fg_evaluation_allowed(fg_substitute_opt_in,
        own_flip_opt_in)) {
    // Name the FG blocker even with no opt-in: a capture
    // with may_present_generated=0 and no fg_stage line
    // cannot distinguish opt-ins off from FG broken.
    if (fg_stage_logged_generation != disp.generation ||
        !last_fg_stage_blocker ||
        strcmp(last_fg_stage_blocker,
               "fg_substitute_opt_in_missing")) {
     fg_stage_logged_generation = disp.generation;
     last_fg_stage_blocker = "fg_substitute_opt_in_missing";
     const uint64_t interval =
         pne_flip_cadence_avg_us(&cadence);
     final_printf("fg_stage stage1=unproven "
      "stage2=fg_substitute_opt_in_missing "
      "substitute_opt_in=%d synthesis_opt_in=%d "
      "cost_us=%llu cost_blocker=%s interval_us=%llu "
      "budget_us=%llu pixels=%ux%u tiling=%d layout=%d "
      "decision=%s pair=%s pixels_coherent=0 "
      "coherence=fg_pair_coherence_not_evaluated "
      "plan_blocker=fg_substitute_opt_in_missing "
      "cadence_intervals=%u surface=%ux%u mode=%d "
      "may_present_generated=0 gen=%llu\n",
      fg_substitute_opt_in, fg_synthesis_opt_in,
      (unsigned long long)fg_measured_cost_us,
      pne_fg_synthesis_cost_blocker(fg_measured_cost_us,
       interval),
      (unsigned long long)interval,
      (unsigned long long)(interval / 2),
      disp.attr.width, disp.attr.height,
      disp.attr.tilingMode, fg_layout_proven,
      fg_decision_blocker, fg_pair_blocker, cadence.intervals,
      disp.attr.width, disp.attr.height,
      pne_nr_runtime_fg_config_mode(),
      (unsigned long long)disp.generation);
    }
    // Same silence on the neural side: this continue skips
    // the dispatch evaluation below, so a title whose
    // bubble never proves (the default no-opt-in path)
    // logged no neural blocker at all and "DLSZIKA sem
    // efeito" was undiagnosable from the capture. Name the
    // first gate blocker once per generation/change; this
    // is the gate input verdict only, dispatch itself
    // still waits for bubble-ready + export_done below.
    {
     const PneNeuralFgGateInput nfg = {
      registration_stored, gate.identity_proven,
      gate.layout_qualified, gate.scanout_proven,
      gate.gpu_fence_proven, pixels_ok_cached,
      atomic_load(&g_export_verified)};
     const char *gate_blocker =
         pne_neural_fg_gate_blocker(&nfg);
     if (neural_gate_logged_generation != disp.generation ||
         gate_blocker != last_neural_gate_blocker) {
      neural_gate_logged_generation = disp.generation;
      last_neural_gate_blocker = gate_blocker;
      final_printf("neural_fg_gate ready=%d blocker=%s "
       "gen=%llu export_state=%d export_verified=%d "
       "dlszika_verified=%d dispatch_evaluated=0 "
       "reason=bubble_not_ready_no_fg_opt_in\n",
       pne_neural_fg_gate_ready(&nfg), gate_blocker,
       (unsigned long long)disp.generation,
       atomic_load(&g_export_state),
       atomic_load(&g_export_verified),
       atomic_load(&g_dlszika_verified));
     }
    }
    continue;
   }
  }
  // Draw into the queued buffers behind scanout, never
  // into currentBuffer: scanout passes the bubble's top
  // rows ~0.1-0.7 ms after the flip event at 2160p60, so
  // drawing the displayed buffer tears the circle no
  // matter how fast the blit is (device a600648:
  // draw_delay_us=77 draw_us=85, bubble still deformed).
  // Every queued buffer is redrawn each event; the last
  // write lands a full interval before that buffer is
  // displayed. pending==0 -> no target, skip the draw
  // rather than race scanout.
  int32_t target_rel[8];
  const int32_t target_count = ready
   ? pne_bubble_pending_targets(
      disp.start, disp.num, st.currentBuffer,
      st.numFlipPending, target_rel, 8)
   : 0;
  uint32_t written = 0;
  int32_t drawn_index = -1;
  // Deadline: target scanout estimate = event + pending
  // intervals (queued targets display that many intervals
  // out). Menu refused whole past it; bubble first.
  const uint64_t draw_interval_us = interval_before_us
      ? interval_before_us
      : (rec.frame_us ? rec.frame_us : 33333);
  PneNrOverlayDrawBudget draw_budget;
  draw_budget.pending =
      st.numFlipPending > 0 ? st.numFlipPending : 0;
  draw_budget.gpu_pending =
      st.numGpuFlipPending > 0 ? st.numGpuFlipPending : 0;
  draw_budget.interval_us = (uint32_t)draw_interval_us;
  draw_budget.deadline_us = event_us +
      (uint64_t)(st.numFlipPending > 0
                     ? st.numFlipPending : 1) *
          draw_interval_us;
  for (int32_t t = 0; t < target_count; ++t) {
   if (!disp.buffers[target_rel[t]]) continue;
   const uint32_t w = pne_nr_runtime_draw_overlay(
    disp.buffers[target_rel[t]],
    (uint64_t)disp.attr.pitchInPixel *
        (disp.attr.height + PNE_DISPLAY_HEIGHT_PAD) * 4,
    disp.attr.pixelFormat, disp.attr.tilingMode,
    disp.attr.width, disp.attr.height,
    disp.attr.pitchInPixel,
    rec.frame_us, event_us, pne_now_us, &draw_budget);
   if (w > 0) {
    written = w;
    drawn_index = disp.start + target_rel[t];
   }
  }
  if (ready && !gate_ready_logged) {
   gate_ready_logged = 1;
   final_printf("bubble_gate ready scanout=%u gen=%llu\n",
    scanout.consecutive,
    (unsigned long long)disp.generation);
  }
  // written>0 is now a complete bubble only: the bridge
  // returns 0 with reason DRAW_PARTIAL for a truncated
  // blit, so this line never proves a partial draw.
  if (written > 0 &&
      (bubble_drawn_logged_generation != disp.generation ||
       ++bubble_drawn_since_log >=
           PNE_OVERLAY_LOG_INTERVAL_FLIPS)) {
   bubble_drawn_logged_generation = disp.generation;
   bubble_drawn_since_log = 0;
   const PneNrOverlayDiag d = pne_nr_runtime_overlay_diag();
   final_printf("%s written=%u index=%d current=%d "
    "pending=%d targets=%d gen=%llu "
    "diameter_px=%u frame_height_px=%u "
    "draw_delay_us=%u draw_us=%u/%u drawn=%llu "
    "bubble_us=%u menu_us=%u raster_us=%u build_us=%u "
    "blit_us=%u bubble_written=%u menu_written=%u "
    "menu_est_us=%u menu_blocker=%s bubble_blocker=%s "
    "menu_redraws=%llu bubble_redraws=%llu redraw_skips=%llu\n",
    d.menu_open ? "menu_drawn" : "bubble_drawn",
    written, drawn_index, st.currentBuffer,
    st.numFlipPending, target_count,
    (unsigned long long)disp.generation,
    d.bubble_diameter_px, d.bubble_frame_height_px,
    d.draw_delay_last_us, d.draw_last_us, d.draw_max_us,
    (unsigned long long)d.drawn_frames,
    d.bubble_us, d.menu_us, d.raster_us, d.build_us,
    d.blit_us, d.bubble_written_last, d.menu_written_last,
    d.menu_est_us,
    d.menu_blocker ? d.menu_blocker : "unknown",
    d.bubble_blocker ? d.bubble_blocker : "unknown",
    (unsigned long long)d.menu_redraws,
    (unsigned long long)d.bubble_redraws,
    (unsigned long long)d.redraw_skips);
  }
  // Throttled diag after the draw, so it reports this
  // flip's reason/written/draw_us (see !ready branch).
  if (ready)
   log_overlay_diag(st_result, 1, 1, (uint32_t)st.currentBuffer,
    disp.start, disp.num);
  if (!pixels_probe_ran && !menu_open_flip)
   run_pixels_probe(&pixels_probe,
    &pixels_probe_logged_generation,
    &pixels_probe_blocker_logged_generation,
    &pixels_probe_last_blocker, &pixels_ok_cached, &disp,
    &gate, registration_stored, rel, st.currentBuffer,
    event_us);
  log_export_status_once();
  if (menu_open_flip) {
   // Menu open: flip thread draws bubble/menu only. FG,
   // neural, opt-in fopen and pixels work defer until Exit
   // (0.24 menu draw + heavy work starved the game).
   static uint64_t menu_defer_logged_generation = 0;
   if (menu_defer_logged_generation != disp.generation) {
    menu_defer_logged_generation = disp.generation;
    final_printf("fg_stage deferred=menu_open "
     "plan_blocker=fg_deferred_menu_open "
     "cadence_intervals=%u surface=%ux%u mode=%d "
     "may_present_generated=0 gen=%llu\n",
     cadence.intervals, disp.attr.width, disp.attr.height,
     pne_nr_runtime_fg_config_mode(),
     (unsigned long long)disp.generation);
   }
   continue;
  }
  // Export verification runs in its own thread started at
  // plugin_load (export_verify_thread above), not here: the
  // old in-flip streaming only started after the bubble gate
  // was ready, so it never ran -- and never logged -- on a
  // title that never proves the bubble. The flip thread only
  // reads the shared verdict (g_export_verified /
  // g_export_state) for the gate below.
  // Final dispatch/presentation authorization, re-evaluated
  // every flip event once export verification finished, so
  // a descriptor proof arriving later closes its blocker
  // instead of being stuck behind the first evaluation.
  // Semantics/own-flip proofs carry no evidence yet and
  // report their named sub-blockers; nothing is relaxed.
  {
   // FG/own-flip evaluation is NOT gated on the DLSZIKA
   // export verdict: export verification is a neural proof,
   // not an FG proof, and gating FG on it made the stage-1
   // arm unreachable until an unrelated 147 MB hash finished
   // (and forever if it failed). Only the boundary-vector
   // load and neural dispatch below wait for export_state==2.
   const int export_done = atomic_load(&g_export_state) == 2;
   static PneNeuralFgDispatchState dispatch_state = {0, 0, 0};
   static const char* last_blocker = NULL;
   static const char* last_plan_blocker = NULL;
   static uint64_t dispatch_sequence = 0;
   const PneNeuralFgGateInput nfg = {
    registration_stored, gate.identity_proven,
    gate.layout_qualified, gate.scanout_proven,
    gate.gpu_fence_proven, pixels_ok_cached,
    atomic_load(&g_export_verified)};
   if (export_done && boundary_state == 0) {
    boundary_state = 1;
    static uint8_t boundary_buf[PNE_BOUNDARY_VECTORS_MAX_BYTES];
    FILE *bf = fopen(PNE_BOUNDARY_VECTORS_PATH, "rb");
    if (!bf) {
     final_printf("boundary_vectors missing path=%s\n",
      PNE_BOUNDARY_VECTORS_PATH);
    } else {
     const size_t got = fread(boundary_buf, 1,
      sizeof(boundary_buf), bf);
     const int oversize = got == sizeof(boundary_buf) &&
      fgetc(bf) != EOF;
     const int read_error = ferror(bf) != 0;
     fclose(bf);
     if (oversize || read_error) {
      boundary.blocker = "boundary_vectors_malformed";
     } else {
      boundary = pne_boundary_vectors_parse(
       boundary_buf, (uint32_t)got,
       PNE_BOUNDARY_VECTORS_PIN);
     }
     char sha_hex[65];
     for (int i = 0; i < 32; ++i)
      snprintf(sha_hex + i * 2, 3, "%02x",
       boundary.file_sha256[i]);
     final_printf("boundary_vectors blocker=%s blocks=%u "
      "min_samples=%u max_err_milli=%u tol_milli=%u "
      "sha256=%s\n", boundary.blocker, boundary.blocks,
      boundary.min_samples, boundary.max_abs_err_milli,
      boundary.tolerance_milli, sha_hex);
    }
   }
   const PneSemanticsProofInput sproof =
    pne_boundary_vectors_proof(&boundary,
    atomic_load(&g_export_verified));
   // Own-flip wiring: opt-ins refreshed while off (absent by
   // default), surface prepared only when the planner already
   // reports generated_surface_missing (symbol resolved,
   // stable cadence, pending==0) plus opt-in, and exactly one
   // submission attempt when exec_decide closes. No flip is
   // ever submitted blind; any doubt keeps the plain flip.
   fg_refresh_opt_ins(&fg_opt_ins, pne_now_us());
   own_flip_opt_in = fg_opt_ins.own_flip;
   fg_synthesis_opt_in = fg_opt_ins.synthesis;
   fg_substitute_opt_in = fg_opt_ins.substitute;
   // Coherence verdict is per-flip evidence; never let a
   // stale coherent=1 from an earlier flip/generation
   // reach the fg_stage log or the synthesis gate.
   fg_pixels_coherent = 0;
   fg_coherence_blocker = "fg_pair_coherence_not_evaluated";
   if (fg_evidence_generation != disp.generation) {
    fg_evidence_generation = disp.generation;
    fg_synthesis_attempts = 0;
    fg_calibration_attempts = 0;
    fg_cost_calibrated = 0;
    fg_measured_cost_us = 0;
    fg_calibration_blocks_total = 0;
    fg_calibration_blocks_matched = 0;
    fg_layout_proven = 0;
    fg_layout_neo = 0;
    fg_decision_blocker = "fg_decision_mode_off";
    fg_pair_blocker = "fg_submit_history_missing";
    last_fg_synthesis_blocker = NULL;
    last_fg_substitute_blocker = NULL;
   }
   if (own_surface.prepared &&
       own_surface.generation != disp.generation &&
       own_flip_exec.state == PNE_OWN_FLIP_IDLE) {
    // Re-registration before any attempt voids the surface,
    // not the whole FG path: invalidate and let prep run
    // again for the new registration (bounded, see
    // own_surface_preps). Latching here made one resolution
    // change kill own-flip and substitute for the load.
    if (own_surface_preps < 4) {
     own_surface.prepared = 0;
     own_surface.measured_copy_us = 0;
     final_printf("own_flip_surface stale_generation "
      "reprep=1 gen=%llu\n",
      (unsigned long long)disp.generation);
    } else {
     pne_own_flip_exec_latch(&own_flip_exec,
      "own_flip_stale_generation");
     final_printf("own_flip latch blocker=%s gen=%llu\n",
      pne_own_flip_exec_blocker(&own_flip_exec),
      (unsigned long long)disp.generation);
    }
   }
   const PneOwnFlipSurfaceInput surface_in = {
    own_surface.index, disp.start, disp.num, 1,
    own_surface.address_distinct, own_surface.register_result,
    disp.attr.pitchInPixel, disp.attr.height, own_surface.bytes,
    disp.generation, own_surface.generation};
   int surface_qualified = own_surface.prepared &&
    pne_own_flip_surface_qualified(&surface_in);
   // FG cadence from submit-hook timestamps, not flip-thread
   // wake times (0.25): heavy overlay work starved the flip
   // thread and reset the streak before 30 intervals.
   PneFlipCadence submit_cadence = {0};
   pthread_mutex_lock(&g_fg_history_lock);
   (void)pne_fg_submit_cadence(&g_fg_submit_history,
    disp.generation, &submit_cadence);
   pthread_mutex_unlock(&g_fg_history_lock);
   PneOwnFlipPlanInput plan_in = {
    g_submit_flip != NULL, &submit_cadence, disp.generation,
    st.numFlipPending, surface_qualified, own_flip_opt_in,
    pne_now_us()};
   PneOwnFlipPlan plan = pne_own_flip_plan(&plan_in);
   // Preparation (alloc/copy/register, no flip) is decoupled
   // from pending depth: gating it behind pending==0 at the
   // flip instant meant the surface could never exist before
   // a pre-midpoint zero window. Symbol+stable cadence are
   // already implied by these planner blockers; submission
   // still requires pending==0 at the submit instant.
   if (pne_fg_surface_prep_allowed(plan.blocker,
        own_flip_opt_in == 1 || fg_substitute_opt_in == 1,
        own_flip_exec.state == PNE_OWN_FLIP_IDLE,
        own_surface.prepared)) {
    const char *prep = own_flip_prepare_surface(
     &own_surface, &disp, disp.buffers[rel]);
    if (strcmp(prep, "none")) {
     pne_own_flip_exec_latch(&own_flip_exec, prep);
     pthread_mutex_lock(&g_fg_substitute_lock);
     if (g_fg_substitute.state == PNE_FG_SUB_IDLE)
      pne_fg_substitute_latch(&g_fg_substitute, prep);
     pthread_mutex_unlock(&g_fg_substitute_lock);
     final_printf("own_flip latch blocker=%s gen=%llu\n",
      pne_own_flip_exec_blocker(&own_flip_exec),
      (unsigned long long)disp.generation);
    } else {
     ++own_surface_preps;
     surface_qualified = 1;
     plan_in.generated_surface_ready = 1;
     plan_in.now_us = pne_now_us();
     plan = pne_own_flip_plan(&plan_in);
    }
   }
   // Substitute-next-flip arm (fg_substitute_flip.h): only
   // behind its own opt-in, a qualified surface, stable
   // cadence, phase-proven queue-never-zero evidence and a
   // fresh content pair. Stage 1 content is the raw-copy
   // proof frame (may_present_generated=0, queue order and
   // pacing only). Stage 2, after that proof closes in this
   // load, synthesizes gen(N-2,N-1) through the bridge in
   // substitute mode (fg_pipeline.h one-frame-delayed
   // pipeline) and arms only actually synthesized content;
   // every device proof that does not exist yet crosses as
   // 0 and the gate names it -- no raw copy is ever armed
   // as generated, and a blocked synthesis is one attempt
   // per load, logged with its exact blocker.
   if (fg_substitute_opt_in == 1 && surface_qualified &&
       own_flip_exec.state == PNE_OWN_FLIP_IDLE) {
    pthread_mutex_lock(&g_fg_substitute_lock);
    // Prior proof for the next synthesis: stage-1 raw DONE,
    // a race-missed arm's retained proof, or a proven
    // synthesized DONE (stage 3 continuous re-arm,
    // fg_substitute_flip.h). Same generation only.
    const int prior_proven =
        ((g_fg_substitute.state == PNE_FG_SUB_DONE &&
          pne_fg_substitute_proven(&g_fg_substitute)) ||
         (g_fg_substitute.state == PNE_FG_SUB_IDLE &&
          g_fg_substitute.prior_substitute_proven)) &&
        g_fg_substitute.generation == disp.generation;
    const int32_t prior_real_index =
        prior_proven ? g_fg_substitute.real_index : -1;
    // Each closed synthesized presentation refunds the
    // bounded synthesis-attempt budget: the cap exists to
    // stop a never-proven path burning the flip thread, not
    // to stop continuous FG after 30 presented frames.
    if (g_fg_substitute.proven_presentations !=
        fg_last_proven_presentations) {
     fg_last_proven_presentations =
         g_fg_substitute.proven_presentations;
     fg_synthesis_attempts = 0;
    }
    pthread_mutex_unlock(&g_fg_substitute_lock);
    // Pair identity from submitted frames (fg_submit_history.h),
    // never currentBuffer/rel+1 ring arithmetic: with pending
    // depth the presented buffer is that many submits old.
    PneFgSubmitPair pair;
    pthread_mutex_lock(&g_fg_history_lock);
    const PneFgSubmitHistory history = g_fg_submit_history;
    pthread_mutex_unlock(&g_fg_history_lock);
    fg_pair_blocker = pne_fg_submit_history_pair(
        &history, disp.generation, registered_handle,
        disp.start, disp.num, plan.interval_us, pne_now_us(),
        &pair);
    const int pair_ok = !strcmp(fg_pair_blocker, "none");
    const uint64_t next_submit =
        pair_ok ? pair.submit_sequence : 0;
    const uint64_t prev_present_us =
        pair_ok ? pair.previous.submit_us : 0;
    const uint64_t curr_present_us =
        pair_ok ? pair.current.submit_us : 0;
    const int32_t prev_rel =
        pair_ok ? pair.previous.index - disp.start : -1;
    const int32_t curr_rel =
        pair_ok ? pair.current.index - disp.start : -1;
    // Layout evidence without the bubble gate: score the
    // displayed buffer behind identity+scanout proof until
    // the base/Neo winner locks for this exact surface.
    {
     const PneNrFgLayoutEvidence layout =
         pne_nr_runtime_fg_layout_probe(
          disp.buffers[rel],
          (uint64_t)disp.attr.pitchInPixel *
              (disp.attr.height + PNE_DISPLAY_HEIGHT_PAD) * 4,
          disp.attr.pixelFormat, disp.attr.tilingMode,
          disp.attr.width, disp.attr.height,
          disp.attr.pitchInPixel,
          gate.identity_proven && gate.scanout_proven);
     fg_layout_proven = layout.proven;
     fg_layout_neo = layout.layout_neo;
    }
    int content_synthesized = 0;
    uint64_t synthesized_at_us = 0;
    int fg_calibration_ran = 0;
    // No-present cost calibration (fg_synthesis_gate.h):
    // breaks the circular cost gate. Times the exact work
    // synthesis budgets (de-tile + 500/500 block synthesis +
    // re-tile on tiled storage) over the submitted pair,
    // discards the content, keeps measured_us and the
    // block-match ratio as decision evidence. Only a run
    // that actually measured burns one of the bounded
    // attempts (pne_fg_calibration_attempt_counts):
    // pre-measurement blockers (layout scoring is throttled
    // to every 15th flip, so counting them burned all 8
    // attempts before the next layout score and left the
    // cost gate uncalibrated for the load) retry on a later
    // pair; a measured cost, even over budget, is terminal.
    if (fg_synthesis_opt_in == 1 && prior_proven && pair_ok &&
        !fg_cost_calibrated &&
        fg_calibration_attempts < 8 && disp.num >= 2) {
     fg_calibration_ran = 1;
     const PneNrFgCalibrationInput cal_in = {
      disp.buffers[prev_rel], disp.buffers[curr_rel],
      own_surface.address, disp.attr.pixelFormat,
      disp.attr.tilingMode, fg_layout_proven, fg_layout_neo,
      disp.attr.width, disp.attr.height,
      disp.attr.pitchInPixel, fg_substitute_opt_in,
      fg_synthesis_opt_in, prior_proven, 0, pne_now_us};
     const PneNrFgCalibrationResult cal =
         pne_nr_runtime_fg_calibrate_cost(&cal_in);
     if (pne_fg_calibration_attempt_counts(cal.blocker))
      ++fg_calibration_attempts;
     if (cal.calibrated) {
      fg_cost_calibrated = 1;
      fg_measured_cost_us = cal.measured_us;
      fg_calibration_blocks_total = cal.blocks_total;
      fg_calibration_blocks_matched = cal.blocks_matched;
     }
     last_fg_stage_blocker = NULL;  // re-log fg_stage w/ cost
     final_printf("fg_cost_calibration calibrated=%d "
      "blocker=%s measured_us=%llu budget_us=%llu "
      "cost_blocker=%s blocks=%u/%u/%u tiling=%d layout=%d "
      "pair=%llu/%llu presented=0 "
      "may_present_generated=%d gen=%llu\n",
      cal.calibrated, cal.blocker,
      (unsigned long long)cal.measured_us,
      (unsigned long long)(plan.interval_us / 2),
      pne_fg_synthesis_cost_blocker(cal.measured_us,
       plan.interval_us),
      cal.blocks_total, cal.blocks_matched,
      cal.blocks_fallback, disp.attr.tilingMode,
      fg_layout_proven,
      (unsigned long long)pair.previous.sequence,
      (unsigned long long)pair.current.sequence,
      cal.may_present_generated,
      (unsigned long long)disp.generation);
    }
    // Decision evidence from held facts only (menu mode,
    // opt-ins, cadence, calibrated cost, calibration match
    // ratio); named in fg_stage whether it authorizes or not.
    {
     const PneFgDecisionInput decision_in = {
      pne_nr_runtime_fg_config_mode(), fg_substitute_opt_in,
      fg_synthesis_opt_in, submit_cadence.intervals, plan.jitter_us,
      plan.interval_us,
      pne_fg_calibrated_cost_us(fg_measured_cost_us,
       disp.attr.tilingMode, fg_layout_proven),
      fg_calibration_blocks_total,
      fg_calibration_blocks_matched};
     fg_decision_blocker =
         pne_fg_decision_blocker(&decision_in);
    }
    const int decision_authorized =
        !strcmp(fg_decision_blocker, "none");
    // Queued-pair coherence (fg_pair_coherence.h): the
    // evidence path pixels_coherent never had. Evaluated
    // only on the synthesis path (both opt-ins, stage-1
    // proven, pair identity ok); every other flip keeps
    // the not-evaluated verdict and pixels_coherent=0.
    uint64_t fg_pair_sums_before[
        PNE_FG_PAIR_TILES_PER_BUFFER * 2u] = {0};
    fg_pixels_coherent = 0;
    fg_coherence_blocker = "fg_pair_coherence_not_evaluated";
    if (fg_synthesis_opt_in == 1 && prior_proven && pair_ok) {
     const int sums_ok = fg_pair_checksums(
      disp.buffers[prev_rel], disp.buffers[curr_rel],
      disp.attr.pitchInPixel, disp.attr.width,
      disp.attr.height, fg_pair_sums_before);
     const PneFgPairCoherenceInput coherence_in = {
      pair_ok,
      pixels_probe.coherent &&
       pixels_probe.probe_generation == disp.generation,
      disp.start, disp.num, pair.previous.index,
      pair.current.index, st.currentBuffer,
      st.numFlipPending, st.numGpuFlipPending, sums_ok};
     fg_coherence_blocker =
         pne_fg_pair_coherence_blocker(&coherence_in);
     fg_pixels_coherent =
         !strcmp(fg_coherence_blocker, "none");
    }
    // Synthesis starts next flip after calibration (it just
    // consumed this interval). A gate-blocked attempt retries
    // on a later pair instead of burning stage 2 for the
    // load; attempts that actually synthesize are bounded.
    if (fg_synthesis_opt_in == 1 && prior_proven && pair_ok &&
        !fg_calibration_ran && fg_synthesis_attempts < 30 &&
        plan.interval_us && disp.num >= 2) {
     PneFgPipeline pipeline;
     pne_fg_pipeline_init(&pipeline);
     pne_fg_pipeline_on_present(&pipeline, disp.generation,
      pair.previous.sequence, pair.previous.index,
      prev_present_us);
     pne_fg_pipeline_on_present(&pipeline, disp.generation,
      pair.current.sequence, pair.current.index,
      curr_present_us);
     const PneNrFgSynthesisInput fg_in = {
      disp.buffers[prev_rel], disp.buffers[curr_rel],
      own_surface.address,
      disp.attr.pixelFormat, disp.attr.tilingMode,
      disp.attr.width, disp.attr.height, disp.attr.pitchInPixel,
      pair.previous.index, pair.current.index,
      own_surface.index, disp.start, (uint32_t)disp.num,
      disp.generation, pair.previous.sequence,
      pair.current.sequence,
      prev_present_us,
      prev_present_us + 2 * plan.interval_us,
      prev_present_us + 2 * plan.interval_us +
          plan.interval_us / 2,
      pne_now_us(),
      // Arm deadline: the expected submit N instant. Past it
      // the gate names deadline_missed and a later pair
      // retries; content is never armed stale.
      curr_present_us + plan.interval_us,
      plan.interval_us,
      submit_cadence.intervals, plan.jitter_us,
      pne_fg_calibrated_cost_us(fg_measured_cost_us,
       disp.attr.tilingMode, fg_layout_proven),
      fg_synthesis_opt_in, 1,
      // pixels_coherent is the queued-pair proof above
      // (fg_pair_coherence.h), never assumed: pair still
      // queued, GPU flip queue drained, presented probe
      // coherent, checksums readable. Identity and layout
      // are real evidence held here; the decision is the
      // evidence verdict computed above.
      fg_pixels_coherent,
      gate.identity_proven && gate.scanout_proven,
      fg_layout_proven, fg_layout_neo, decision_authorized,
      0, prior_proven, prior_proven,
      1, fg_substitute_opt_in, prior_proven, prior_proven,
      prior_real_index, pne_now_us};
     PneNrFgSynthesisResult fg =
         pne_nr_runtime_fg_synthesize(&fg_in);
     // Stability across the synthesis window: a pair buffer
     // that changed while synthesis read it (writer the
     // queue evidence missed) discards the content unarmed
     // and does not burn a synthesis attempt.
     if (fg.synthesized) {
      uint64_t fg_pair_sums_after[
          PNE_FG_PAIR_TILES_PER_BUFFER * 2u] = {0};
      if (!fg_pair_checksums(disp.buffers[prev_rel],
           disp.buffers[curr_rel], disp.attr.pitchInPixel,
           disp.attr.width, disp.attr.height,
           fg_pair_sums_after) ||
          !pne_fg_pair_checksums_stable(fg_pair_sums_before,
           fg_pair_sums_after)) {
       fg.synthesized = 0;
       fg.may_present_generated = 0;
       fg.blocker =
           "fg_synthesis_pair_changed_during_synthesis";
       fg_pixels_coherent = 0;
       fg_coherence_blocker = fg.blocker;
      }
     }
     if (fg.synthesized ||
         !strncmp(fg.blocker, "fallback_", 9))
      ++fg_synthesis_attempts;
     if (!last_fg_synthesis_blocker ||
         strcmp(last_fg_synthesis_blocker, fg.blocker) ||
         fg.synthesized) {
      final_printf("fg_synthesis_substitute blocker=%s "
       "synthesized=%d may_present_generated=%d "
       "blocks=%u/%u/%u measured_us=%llu pair=%llu/%llu "
       "indices=%d/%d submit=%llu layout=%d decision=%s "
       "pixels_coherent=%d coherence=%s pending=%d "
       "gpu_pending=%d gen=%llu\n",
       fg.blocker, fg.synthesized, fg.may_present_generated,
       fg.blocks_total, fg.blocks_matched, fg.blocks_fallback,
       (unsigned long long)fg.measured_synthesis_us,
       (unsigned long long)pair.previous.sequence,
       (unsigned long long)pair.current.sequence,
       pair.previous.index, pair.current.index,
       (unsigned long long)next_submit, fg_layout_proven,
       fg_decision_blocker, fg_pixels_coherent,
       fg_coherence_blocker, st.numFlipPending,
       st.numGpuFlipPending,
       (unsigned long long)disp.generation);
     }
     last_fg_synthesis_blocker = fg.blocker;
     if (fg.synthesized && fg.may_present_generated) {
      synthesized_at_us = pne_now_us();
      const char *pipe_blocker =
          pne_fg_pipeline_mark_synthesized(&pipeline,
           pair.previous.sequence, pair.current.sequence,
           synthesized_at_us);
      if (!strcmp(pipe_blocker, "none"))
       pipe_blocker = pne_fg_pipeline_decide_submit(
           &pipeline, next_submit, synthesized_at_us,
           plan.interval_us);
      if (!strcmp(pipe_blocker, "none")) {
       content_synthesized = 1;
       own_surface.measured_copy_us =
           fg.measured_synthesis_us;
      } else {
       final_printf("fg_pipeline blocker=%s gen=%llu\n",
        pipe_blocker, (unsigned long long)disp.generation);
      }
     }
    }
    const char *phase_verdict =
        pne_fg_pending_phase_verdict(&fg_phase);
    PneFgSubstituteArmInput arm_in = {
     fg_substitute_opt_in, g_submit_flip != NULL,
     surface_qualified, disp.generation, registered_handle,
     disp.start, disp.num, own_surface.index,
     st.currentBuffer,
     cadence.generation == disp.generation
         ? submit_cadence.intervals : 0,
     plan.interval_us, plan.jitter_us,
     pending_evidence.generation == disp.generation
         ? pending_evidence.samples : 0,
     pending_evidence.min_pending,
     pending_evidence.max_zero_streak,
     own_surface.measured_copy_us,
     fg_synthesis_opt_in == 1, content_synthesized,
     pne_now_us(),
     pne_fg_pending_phase_coverage_proven(&fg_phase) &&
         fg_phase.generation == disp.generation,
     !strcmp(phase_verdict,
      "fg_pending_never_zero_queue_blocks_midpoint") &&
         fg_phase.generation == disp.generation,
     pending_evidence.max_pending, st.numFlipPending,
     0, prior_proven,
     pair_ok ? pair.previous.sequence : 0,
     pair_ok ? pair.current.sequence : 0,
     pair_ok ? pair.submit_sequence : 0,
     prev_present_us, curr_present_us, synthesized_at_us};
    pthread_mutex_lock(&g_fg_substitute_lock);
    const char *arm_blocker =
        pne_fg_substitute_arm_decide(&g_fg_substitute, &arm_in);
    pthread_mutex_unlock(&g_fg_substitute_lock);
    if (!strcmp(arm_blocker, "none")) {
     if (!content_synthesized) {
      const uint64_t need = pne_own_flip_surface_bytes(
       disp.attr.pitchInPixel, disp.attr.height);
      const uint64_t copy_begin = pne_now_us();
      memcpy(own_surface.address, disp.buffers[rel],
       (size_t)need);
      own_surface.measured_copy_us =
          pne_now_us() - copy_begin;
      arm_in.measured_copy_us = own_surface.measured_copy_us;
      // The raw proof frame labels the slot it will take;
      // refresh the pair identity from submit history if
      // submits advanced during the copy. No history, no arm:
      // the decide below re-judges the refreshed identity.
      {
       PneFgSubmitPair pair2;
       pthread_mutex_lock(&g_fg_history_lock);
       const PneFgSubmitHistory history2 = g_fg_submit_history;
       pthread_mutex_unlock(&g_fg_history_lock);
       if (!strcmp(pne_fg_submit_history_pair(
            &history2, disp.generation, registered_handle,
            disp.start, disp.num, plan.interval_us,
            pne_now_us(), &pair2), "none")) {
        arm_in.previous_sequence = pair2.previous.sequence;
        arm_in.current_sequence = pair2.current.sequence;
        arm_in.submit_sequence = pair2.submit_sequence;
        arm_in.previous_present_us = pair2.previous.submit_us;
        arm_in.current_present_us = pair2.current.submit_us;
       }
      }
     }
     arm_in.now_us = pne_now_us();
     int arm_may_present = 0;
     pthread_mutex_lock(&g_fg_substitute_lock);
     arm_blocker =
         pne_fg_substitute_arm(&g_fg_substitute, &arm_in);
     if (!strcmp(arm_blocker, "none")) {
      atomic_store(&g_fg_substitute_active, true);
      atomic_store(&g_fg_substitute_armed, true);
      arm_may_present =
          pne_fg_substitute_may_present_generated(
              &g_fg_substitute);
     }
     pthread_mutex_unlock(&g_fg_substitute_lock);
     if (!strcmp(arm_blocker, "none"))
      final_printf("fg_substitute armed index=%d "
       "interval_us=%llu min_pending=%d max_pending=%d "
       "copy_us=%llu content=%s may_present_generated=%d "
       "pair=%llu/%llu submit=%llu gen=%llu\n",
       own_surface.index,
       (unsigned long long)plan.interval_us,
       pending_evidence.min_pending,
       pending_evidence.max_pending,
       (unsigned long long)own_surface.measured_copy_us,
       content_synthesized ? "fg_synthesis"
                           : "raw_copy_proof",
       // 0 at arm time by construction: only a closed
       // DONE proof over synthesized content raises it
       // (fg_substitute_observe), never the arm itself.
       arm_may_present,
       (unsigned long long)arm_in.previous_sequence,
       (unsigned long long)arm_in.current_sequence,
       (unsigned long long)arm_in.submit_sequence,
       (unsigned long long)disp.generation);
    }
    if (strcmp(arm_blocker, "none") &&
        arm_blocker != last_fg_substitute_blocker) {
     last_fg_substitute_blocker = arm_blocker;
     final_printf("fg_substitute arm blocker=%s "
      "phase=%s pair=%s min_pending=%d max_pending=%d "
      "samples=%u gen=%llu\n", arm_blocker, phase_verdict,
      fg_pair_blocker,
      pending_evidence.min_pending,
      pending_evidence.max_pending, pending_evidence.samples,
      (unsigned long long)disp.generation);
    }
   }
   if (fg_synthesis_opt_in >= 0 && fg_substitute_opt_in >= 0) {
    pthread_mutex_lock(&g_fg_substitute_lock);
    const int stage1_proven =
        ((g_fg_substitute.state == PNE_FG_SUB_DONE &&
          !g_fg_substitute.content_synthesized &&
          pne_fg_substitute_proven(&g_fg_substitute)) ||
         (g_fg_substitute.state == PNE_FG_SUB_IDLE &&
          g_fg_substitute.prior_substitute_proven)) &&
        g_fg_substitute.generation == disp.generation;
    const int stage2_done =
        g_fg_substitute.state == PNE_FG_SUB_DONE &&
        g_fg_substitute.content_synthesized &&
        pne_fg_substitute_proven(&g_fg_substitute);
    pthread_mutex_unlock(&g_fg_substitute_lock);
    // First missing proof in order when synthesis has not
    // run yet: pair identity, layout, cost, decision, then
    // the synthesis gate's own verdict (pixels coherence is
    // named there as fg_synthesis_pixels_unproven).
    const char *effective_synthesis_blocker =
        last_fg_synthesis_blocker;
    if (!effective_synthesis_blocker && stage1_proven) {
     if (strcmp(fg_pair_blocker, "none"))
      effective_synthesis_blocker = fg_pair_blocker;
     else if (disp.attr.tilingMode == 0 && !fg_layout_proven)
      effective_synthesis_blocker =
          "fg_synthesis_tiled_surface_unproven";
     else if (!fg_pixels_coherent &&
              strcmp(fg_coherence_blocker,
                     "fg_pair_coherence_not_evaluated"))
      effective_synthesis_blocker = fg_coherence_blocker;
     else if (!fg_measured_cost_us)
      effective_synthesis_blocker =
          "fg_synthesis_cost_unproven";
     else if (strcmp(fg_decision_blocker, "none"))
      effective_synthesis_blocker = fg_decision_blocker;
    }
    const char *stage2_blocker = stage2_done
        ? "proven"
        : pne_fg_stage2_blocker(stage1_proven,
           fg_substitute_opt_in == 1,
           fg_synthesis_opt_in == 1,
           effective_synthesis_blocker);
    // Dedup on the whole verdict, not stage2 alone: device
    // 2026-12-14 logged fg_stage once with the initial
    // decision=mode_off/pair=missing and never again, so
    // the real decision/pair/cost progression was invisible.
    if (fg_stage_logged_generation == disp.generation &&
        stage2_blocker == last_fg_stage_blocker &&
        fg_decision_blocker == last_fg_stage_decision &&
        fg_pair_blocker == last_fg_stage_pair &&
        fg_measured_cost_us == last_fg_stage_cost_us) {
     // Same generation, same verdict: already logged.
    } else {
    fg_stage_logged_generation = disp.generation;
    last_fg_stage_blocker = stage2_blocker;
    last_fg_stage_decision = fg_decision_blocker;
    last_fg_stage_pair = fg_pair_blocker;
    last_fg_stage_cost_us = fg_measured_cost_us;
    // Console-measured synthesis cost from the one-shot
    // no-present calibration below (0 until it runs). Host
    // numbers (1080p in budget, 4K over) are never fed in;
    // a tiled-storage calibration is logged here as measured
    // but does not feed the synthesis gate (see
    // pne_fg_calibrated_cost_us).
    const uint64_t fg_cost_us = fg_measured_cost_us;
    final_printf("fg_stage stage1=%s stage2=%s "
     "substitute_opt_in=%d synthesis_opt_in=%d "
     "cost_us=%llu cost_blocker=%s interval_us=%llu "
     "budget_us=%llu pixels=%ux%u tiling=%d layout=%d "
     "decision=%s pair=%s pixels_coherent=%d "
     "coherence=%s pending=%d gpu_pending=%d "
     "plan_blocker=%s cadence_intervals=%u surface=%ux%u "
     "mode=%d may_present_generated=%d gen=%llu\n",
     (stage1_proven || stage2_done)
                   ? "proven_raw_copy_only"
                   : "unproven",
     stage2_blocker,
     fg_substitute_opt_in, fg_synthesis_opt_in,
     (unsigned long long)fg_cost_us,
     pne_fg_synthesis_cost_blocker(fg_cost_us,
      plan.interval_us),
     (unsigned long long)plan.interval_us,
     (unsigned long long)(plan.interval_us / 2),
     disp.attr.width, disp.attr.height,
     disp.attr.tilingMode, fg_layout_proven,
     fg_decision_blocker, fg_pair_blocker,
     fg_pixels_coherent, fg_coherence_blocker,
     st.numFlipPending, st.numGpuFlipPending,
     plan.blocker, submit_cadence.intervals,
     disp.attr.width, disp.attr.height,
     pne_nr_runtime_fg_config_mode(),
     stage2_done ? 1 : 0,
     (unsigned long long)disp.generation);
    }
   }
   if (own_flip_exec.state == PNE_OWN_FLIP_IDLE &&
       !atomic_load(&g_fg_substitute_armed) &&
       !strcmp(plan.blocker, "none")) {
    const PneOwnFlipExecInput exec_in = {
     plan, surface_qualified, own_flip_opt_in,
     st_result == 0, st.currentBuffer, disp.start, disp.num,
     st.numGpuFlipPending, own_surface.measured_copy_us,
     disp.generation};
    const char *decide =
     pne_own_flip_exec_decide(&own_flip_exec, &exec_in);
    if (strcmp(decide, "none")) {
     if (decide != last_own_flip_blocker) {
      last_own_flip_blocker = decide;
      final_printf("own_flip decide blocker=%s gen=%llu\n",
       decide, (unsigned long long)disp.generation);
     }
    } else {
     own_flip_attempt_submit(&own_flip_exec, &own_surface,
      &disp, rel, st.currentBuffer, &plan, registered_handle,
      &own_flip_aborts, cadence.last_event_us,
      fg_synthesis_opt_in == 1, submit_cadence.intervals);
    }
   }
   const PneOwnFlipProofInput fproof =
    pne_own_flip_exec_proof(&own_flip_exec);
   const char *own_flip_blocker =
    own_flip_exec.state == PNE_OWN_FLIP_IDLE
     ? pne_own_flip_proof_blocker(&fproof)
     : pne_own_flip_exec_blocker(&own_flip_exec);
   // Neural dispatch alone still waits for the export
   // verdict; FG above already ran without it.
   if (export_done) {
   const uint64_t now = pne_now_us();
   const PneNeuralFgDispatchInput din = {
    nfg, pne_semantics_complete(&sproof),
    atomic_load(&g_descriptor_qualified) ? 1 : 0,
    pne_own_flip_proven(&fproof),
    disp.generation, ++dispatch_sequence, now, now + 8000,
    disp.attr.width, disp.attr.height, 64, 14};
   const PneNeuralFgDispatchVerdict dv =
    pne_neural_fg_dispatch_evaluate(&dispatch_state, &din);
   if (dv.blocker != last_blocker ||
       plan.blocker != last_plan_blocker) {
    last_blocker = dv.blocker;
    last_plan_blocker = plan.blocker;
    final_printf("neural_fg_dispatch authorized=%d blocker=%s "
     "tiles=%llu dispatches=%llu gen=%llu "
     "semantics=%s descriptor=%d own_flip=%s plan=%s "
     "interval_us=%llu jitter_us=%llu min_pending=%d "
     "opt_in=%d executor=absent_log_only\n",
     dv.authorized, dv.blocker,
     (unsigned long long)dv.tiles,
     (unsigned long long)dv.dispatches,
     (unsigned long long)disp.generation,
     // Semantics verdict, not the raw boundary-file
     // blocker: a pinned file with the packed export
     // unverified is still shader_semantics_incomplete,
     // and boundary.blocker alone would print "none".
     pne_semantics_proof_blocker(&sproof),
     din.descriptor_qualified,
     own_flip_blocker, plan.blocker,
     (unsigned long long)plan.interval_us,
     (unsigned long long)plan.jitter_us,
     pending_evidence.min_pending, own_flip_opt_in);
   }
   } else if (last_blocker != "export_verify_pending") {
   // Export thread still dormant/hashing (registration +
   // 10 s, then 147 MB streamed): dispatch is not even
   // evaluated, and silence here read as "gate passed".
   last_blocker = "export_verify_pending";
   final_printf("neural_fg_dispatch authorized=0 "
    "blocker=export_verify_pending gen=%llu "
    "export_state=%d export_verified=%d "
    "dlszika_verified=%d executor=absent_log_only\n",
    (unsigned long long)disp.generation,
    atomic_load(&g_export_state),
    atomic_load(&g_export_verified),
    atomic_load(&g_dlszika_verified));
   }
  }
  // Bubble draw lives above, right after the gate-ready
  // log: it must land before the dispatch/own-flip work,
  // while scanout is still above the top-left bubble.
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

// Evidence/draw thread starts only on toggle ON, never at
// plugin_load (flicker discipline). Input thread is the sole
// caller; unload joins it when started.
static void ensure_flip_thread(void) {
 if (g_flip_thread_started) return;
 if (scePthreadCreate(&g_flip_thread, NULL,
      flip_event_thread, NULL, "pne_flip") == 0)
  g_flip_thread_started = true;
 else
  final_printf("flip_event thread failed; bubble off\n");
}

static void screenshot_poll_request(void) {
 if (atomic_load(&g_screenshot_pending)) return;
 FILE *f = fopen(PNE_SCREENSHOT_REQUEST_PATH, "rb");
 if (!f) return;
 char buf[64] = {0};
 size_t n = fread(buf, 1, sizeof(buf) - 1, f);
 fclose(f);
 remove(PNE_SCREENSHOT_REQUEST_PATH); /* consume: never loop */
 if (n && pne_screenshot_request_valid(buf)) {
  final_printf("screenshot request accepted\n");
  ensure_flip_thread();
  atomic_store(&g_screenshot_pending, true);
 } else {
  final_printf("screenshot request ignored invalid token\n");
 }
}

// Menu app saved profile: read the config store the app
// writes and hand the text to the bridge. Absent/corrupt
// keeps the universal default (fail-closed in the bridge).
#define PNE_CONFIG_PATH "/data/GoldHEN/ps4_neural_engine_config.txt"
// Same FNV-1a fingerprint the menu logs on save
// (installer/fnv1a64.h, shared), so klog can prove the plugin
// exactly the bytes the menu wrote: compare fnv= values.
static uint64_t pne_config_fnv(const char *data, size_t length) {
 return pne_fnv1a64(data, length);
}
static void load_saved_config(void) {
 static char text[8192];
 FILE *f = fopen(PNE_CONFIG_PATH, "rb");
 if (!f) {
  // Absent means universal default, not whatever profile an
  // earlier toggle loaded: reset before logging it.
  pne_nr_runtime_reset_config();
  final_printf("config absent, universal default entries=0\n");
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
  pne_nr_runtime_reset_config();
  final_printf("config %s, universal default entries=0\n",
   oversize ? "oversize" : "read error");
  return;
 }
 text[n] = 0;
 if (pne_nr_runtime_load_config_text(text, (uint32_t)n))
  final_printf("config loaded entries=%u bytes=%u fnv=%016llx "
   "path=%s\n",
   pne_nr_runtime_config_entries(), (unsigned)n,
   (unsigned long long)pne_config_fnv(text, n),
   PNE_CONFIG_PATH);
 else {
  pne_nr_runtime_reset_config();
  final_printf("config corrupt, universal default entries=0 "
   "bytes=%u fnv=%016llx\n", (unsigned)n,
   (unsigned long long)pne_config_fnv(text, n));
 }
}


// Persist a menu save made in game to the same config path
// the menu app writes, tmp+rename with the previous file
// kept as .pne-bak (same discipline as the app). Runs on
// the input thread only, never in the flip hook.
static void save_saved_config(void) {
 static char text[8192];
 uint32_t n = pne_nr_runtime_serialize_config(
  text, (uint32_t)sizeof(text));
 if (n == 0 || n >= sizeof(text)) {
  final_printf("menu config save failed stage=serialize\n");
  return;
 }
 // Serialize returns bytes incl. the NUL terminator; the
 // file holds n-1 text bytes, exactly like the tray app
 // save. Writing all n left a trailing NUL in the config
 // and the next load parsed it as corrupt (same fnv).
 n -= 1;
 const char *tmp_path =
  "/data/GoldHEN/ps4_neural_engine_config.txt.tmp";
 const char *bak_path =
  "/data/GoldHEN/ps4_neural_engine_config.txt.pne-bak";
 FILE *f = fopen(tmp_path, "wb");
 int write_ok = f && fwrite(text, 1, n, f) == n;
 int close_ok = f && fclose(f) == 0;
 if (!write_ok || !close_ok) {
  (void)remove(tmp_path);
  final_printf("menu config save failed stage=tmp_write\n");
  return;
 }
 (void)rename(PNE_CONFIG_PATH, bak_path);
 if (rename(tmp_path, PNE_CONFIG_PATH) != 0) {
  (void)rename(bak_path, PNE_CONFIG_PATH);
  (void)remove(tmp_path);
  final_printf("menu config save failed stage=rename\n");
  return;
 }
 final_printf("menu config saved entries=%u bytes=%u "
  "fnv=%016llx source=ingame\n",
  pne_nr_runtime_config_entries(), (unsigned)n,
  (unsigned long long)pne_config_fnv(text, n));
}

// GPU enhance dispatch readiness, logged after the probe:
// ready only with zero blockers (probe-proven arena/fence,
// embedded image_enhance .sb, descriptor qualified by the
// exact self-test pass, hook submit proven by its label).
// No dispatch is submitted here; the display dispatch is
// staged/submitted by gpu_display_* behind its opt-in.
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
 // Named bits: descriptor(32)+hook_submit(64) clear only
 // from same-load device evidence (exact self-test pass /
 // hook-submitted fence label reported to the bridge);
 // until then ready=0 names the missing evidence, and the
 // display submit itself stays opt-in behind
 // display_submit_order_unproven (gpu_display_enhance.h).
 char names[160];
 names[0] = '\0';
 static const struct { uint32_t bit; const char* name; }
  kBlockerNames[] = {
   {PNE_NR_GPU_BLOCK_SYMBOLS, "symbols"},
   {PNE_NR_GPU_BLOCK_SUBMITS, "submits"},
   {PNE_NR_GPU_BLOCK_ARENA, "arena"},
   {PNE_NR_GPU_BLOCK_FENCE, "fence"},
   {PNE_NR_GPU_BLOCK_SHADER_ABSENT, "shader_absent"},
   {PNE_NR_GPU_BLOCK_DESCRIPTOR, "display_descriptor"},
   {PNE_NR_GPU_BLOCK_HOOK_SUBMIT, "hook_submit"},
   {PNE_NR_GPU_BLOCK_OVERLAY_OFF, "overlay_off"},
   {PNE_NR_GPU_BLOCK_SURFACE, "surface"}};
 for (unsigned i = 0;
      i < sizeof(kBlockerNames) / sizeof(kBlockerNames[0]);
      ++i) {
  if (!(plan.blockers & kBlockerNames[i].bit)) continue;
  const size_t used = strlen(names);
  if (used + 1 < sizeof(names))
   snprintf(names + used, sizeof(names) - used, "%s%s",
    used ? "," : "", kBlockerNames[i].name);
 }
 final_printf("gpu_enhance ready=%d blockers=%u "
  "blocker_names=%s groups=%ux%u pixels=%llu "
  "own_neural=1 multiplier=%u visible=device_proof_pending\n",
  plan.ready, plan.blockers, names[0] ? names : "none",
  plan.groups_x, plan.groups_y,
  (unsigned long long)plan.pixel_count, plan.multiplier);
}

// GPU proof probe + enhance self-test, submitted from the
// flip hook (gpu_hook_submit.h). Device evidence: the input
// thread always sampled AreSubmitsAllowed==0 (50-sample
// polls and bounded retries, builds up to 82acdd0) while
// the title submit-hook context sampled allowed==1
// (hook_allowed=2/2). So the input thread only pre-stages
// (arena alloc/map, DCB build via the driver encoders,
// surface fill, label zero) and arms a state machine; the
// hook, AFTER HOOK_CONTINUE returned the game's own flip,
// rechecks allowed==1 and issues the one evidenced
// SubmitCommandBuffers+SubmitDone pair for our own arena
// DCB. No allocation/mutex/bridge/klog/label-poll in the
// hook. Label polling, probe reporting, enhance arming
// and surface verification stay on the input thread
// (gpu_hook_service, 50 ms poll). Stage order is fence
// first; enhance arms only after the GPU wrote the fence
// label in this load (bridge prepare gate). The arena is
// retained for the process lifetime: after a label timeout
// the GPU write may still land, so freeing it is unsafe.
// Constants mirror gnm_gpu_probe.h.
#define PNE_GPU_PROBE_ARENA_BYTES (2u * 1024u * 1024u)
#define PNE_GPU_PROBE_ARENA_ALIGN (2u * 1024u * 1024u)
#define PNE_GPU_PROBE_MEMORY_TYPE 3 /* WC_GARLIC */
#define PNE_GPU_PROBE_PROTECTION 0x33 /* CPU R/W + GPU R/W */
#define PNE_GPU_PROBE_CPU_PATTERN 0x504e4547u /* "PNEG" */
// Wall-clock expiry for an arm when flips stop (menu or
// pause): the flip window alone would never expire then.
#define PNE_GPU_HOOK_ARM_TIMEOUT_US 10000000u
// Label deadline after the hook submit; the input thread
// polls, never the hook.
#define PNE_GPU_HOOK_LABEL_TIMEOUT_US 2000000u
static void *g_gpu_probe_arena = NULL;
// Enhance arena: PSBC indirect table is a 32-bit user SGPR,
// so table VA must be < 4 GiB; device 2026-12-10 fence arena
// mapped at arena_hi=8 and prepare gate-failed. Enhance gets
// its own arena mapped with a low VA hint, verified before
// prepare; hint ignored => fail-closed, never submit.
static void *g_gpu_enhance_arena = NULL;
static int g_gpu_enhance_arena_tried = 0;
// AreSubmitsAllowed sampled in the title submit-hook
// context vs the input thread: proves the answer is
// contextual in klog alongside each hook submit.
static atomic_uint g_hook_allowed_samples = ATOMIC_VAR_INIT(0);
static atomic_uint g_hook_allowed_ones = ATOMIC_VAR_INIT(0);
static atomic_uint g_hook_allowed_counter = ATOMIC_VAR_INIT(0);
// Hook-submit state machine (gpu_hook_submit.h). The hook
// CASes armed->claimed; every other transition is the
// input thread's. Seq-cst atomics order the pre-staged
// arena/DCB writes before the arm the hook observes.
static atomic_uint g_gpu_hook_state =
 ATOMIC_VAR_INIT(PNE_GPU_HOOK_IDLE);
static atomic_uint g_gpu_hook_flips_waited = ATOMIC_VAR_INIT(0);
static atomic_uint g_gpu_hook_dcb_bytes = ATOMIC_VAR_INIT(0);
static atomic_int g_gpu_hook_submit_result =
 ATOMIC_VAR_INIT(PNE_NR_GPU_PROBE_STEP_NOT_RUN);
static atomic_int g_gpu_hook_done_result =
 ATOMIC_VAR_INIT(PNE_NR_GPU_PROBE_STEP_NOT_RUN);
static atomic_int g_gpu_hook_allowed = ATOMIC_VAR_INIT(0);
static atomic_ullong g_gpu_hook_submit_us = ATOMIC_VAR_INIT(0);
static atomic_uintptr_t g_gpu_hook_dcb_arena =
 ATOMIC_VAR_INIT(0);
// Input-thread-owned bookkeeping (never touched by hook).
static uint32_t g_gpu_hook_arms = 0;
static int g_gpu_hook_stage_enhance = 0;
static int g_gpu_hook_fence_proven = 0;
static int g_gpu_probe_reported = 0;
static int g_gpu_hook_expired_handled = 0;
static int g_gpu_hook_submitted_logged = 0;
static int g_gpu_hook_failed_logged = 0;
static int g_gpu_enhance_optin_logged = 0;
static uint64_t g_gpu_hook_armed_us = 0;
static uint64_t g_gpu_probe_start_us = 0;
static int32_t g_gpu_probe_alloc_result =
 PNE_NR_GPU_PROBE_STEP_NOT_RUN;
static int32_t g_gpu_probe_map_result =
 PNE_NR_GPU_PROBE_STEP_NOT_RUN;
static int g_gpu_probe_cpu_rw_ok = 0;
static PneNrGpuEnhanceSelfTest g_gpu_enhance_t;
static int g_gpu_enhance_prepared = 0;

static volatile uint64_t *gpu_hook_label_of(void *arena) {
 return (volatile uint64_t *)((uint8_t *)arena +
  PNE_GPU_PROBE_ARENA_BYTES - sizeof(uint64_t));
}
static volatile uint64_t *gpu_hook_label(void) {
 return gpu_hook_label_of(g_gpu_enhance_arena
  ? g_gpu_enhance_arena : g_gpu_probe_arena);
}
static int gpu_enhance_arena_low_enough(const void *arena) {
 // Whole descriptor table below 4 GiB (gpu_enhance_encode.h).
 return pne_gpu_enhance_arena_low_enough(
  (uint64_t)(uintptr_t)arena);
}
static int gpu_hook_ensure_enhance_arena(void) {
 if (g_gpu_enhance_arena)
  return gpu_enhance_arena_low_enough(g_gpu_enhance_arena);
 if (gpu_enhance_arena_low_enough(g_gpu_probe_arena)) {
  g_gpu_enhance_arena = g_gpu_probe_arena;
  return 1;
 }
 if (g_gpu_enhance_arena_tried) return 0;
 g_gpu_enhance_arena_tried = 1;
 off_t direct = -1;
 if (sceKernelAllocateDirectMemory(0,
      (off_t)sceKernelGetDirectMemorySize(),
      PNE_GPU_PROBE_ARENA_BYTES, PNE_GPU_PROBE_ARENA_ALIGN,
      PNE_GPU_PROBE_MEMORY_TYPE, &direct) != 0)
  return 0;
 void *hint = (void *)(uintptr_t)0x40000000u;
 void *mapped = hint;
 if (sceKernelMapDirectMemory(&mapped,
      PNE_GPU_PROBE_ARENA_BYTES, PNE_GPU_PROBE_PROTECTION, 0,
      direct, PNE_GPU_PROBE_ARENA_ALIGN) != 0 || !mapped)
  return 0;
 g_gpu_enhance_arena = mapped;
 final_printf("gpu_enhance_arena hint=40000000 arena_hi=%u "
  "low=%d\n",
  (uint32_t)((uint64_t)(uintptr_t)mapped >> 32),
  gpu_enhance_arena_low_enough(mapped));
 return gpu_enhance_arena_low_enough(mapped);
}

// Allocate/map the garlic arena once (input thread);
// retries reuse the retained arena instead of leaking a
// fresh 2 MiB per arm.
static int gpu_hook_ensure_arena(void) {
 if (g_gpu_probe_arena) {
  g_gpu_probe_alloc_result = 0;
  g_gpu_probe_map_result = 0;
 } else {
  off_t direct = -1;
  g_gpu_probe_alloc_result = sceKernelAllocateDirectMemory(0,
   (off_t)sceKernelGetDirectMemorySize(),
   PNE_GPU_PROBE_ARENA_BYTES, PNE_GPU_PROBE_ARENA_ALIGN,
   PNE_GPU_PROBE_MEMORY_TYPE, &direct);
  if (g_gpu_probe_alloc_result == 0)
   g_gpu_probe_map_result = sceKernelMapDirectMemory(
    &g_gpu_probe_arena, PNE_GPU_PROBE_ARENA_BYTES,
    PNE_GPU_PROBE_PROTECTION, 0, direct,
    PNE_GPU_PROBE_ARENA_ALIGN);
 }
 if (g_gpu_probe_map_result != 0 || !g_gpu_probe_arena)
  return 0;
 uint32_t *pattern = (uint32_t *)((uint8_t *)g_gpu_probe_arena +
  4096);
 *pattern = PNE_GPU_PROBE_CPU_PATTERN;
 g_gpu_probe_cpu_rw_ok = *pattern == PNE_GPU_PROBE_CPU_PATTERN;
 return g_gpu_probe_cpu_rw_ok;
}

// Report the fence probe outcome to the bridge exactly
// once and log it in the established gpu_probe format
// plus ctx=hook. submit/done/allowed are the hook's
// recorded values (NOT_RUN/0 when never submitted).
static void gpu_hook_report_probe(int label_seen) {
 if (g_gpu_probe_reported) return;
 g_gpu_probe_reported = 1;
 PneNrGpuProbeResult r = {0};
 r.resolved_mask = 7u; // direct imports; see declarations
 r.submits_allowed = atomic_load(&g_gpu_hook_allowed);
 r.alloc_result = g_gpu_probe_alloc_result;
 r.map_result = g_gpu_probe_map_result;
 r.cpu_rw_ok = g_gpu_probe_cpu_rw_ok;
 r.submit_result = atomic_load(&g_gpu_hook_submit_result);
 r.submit_done_result = atomic_load(&g_gpu_hook_done_result);
 r.label_seen = label_seen;
 r.elapsed_us = (uint32_t)(pne_now_us() - g_gpu_probe_start_us);
 r.arena_base = (uint64_t)(uintptr_t)g_gpu_probe_arena;
 r.submitted_from_hook = 1; // gpu_hook_submit_after_flip
 const uint32_t blockers = pne_nr_runtime_gpu_probe_report(&r);
 final_printf("gpu_probe ctx=hook resolved=%u allowed=%d "
  "alloc=%d map=%d cpu_rw=%d submit=%d done=%d label=%d "
  "elapsed_us=%u blockers=%u submit_blockers=%u "
  "flips_waited=%u hook_allowed=%u/%u\n",
  r.resolved_mask, r.submits_allowed, r.alloc_result,
  r.map_result, r.cpu_rw_ok, r.submit_result,
  r.submit_done_result, r.label_seen, r.elapsed_us, blockers,
  pne_nr_runtime_submit_blockers(),
  atomic_load(&g_gpu_hook_flips_waited),
  atomic_load(&g_hook_allowed_ones),
  atomic_load(&g_hook_allowed_samples));
}

static void gpu_hook_arm_common(uint32_t next_state,
                                uint32_t dcb_bytes) {
 atomic_store(&g_gpu_hook_flips_waited, 0);
 atomic_store(&g_gpu_hook_dcb_bytes, dcb_bytes);
 atomic_store(&g_gpu_hook_submit_result,
  PNE_NR_GPU_PROBE_STEP_NOT_RUN);
 atomic_store(&g_gpu_hook_done_result,
  PNE_NR_GPU_PROBE_STEP_NOT_RUN);
 atomic_store(&g_gpu_hook_allowed, 0);
 atomic_store(&g_gpu_hook_submit_us, 0);
 g_gpu_hook_submitted_logged = 0;
 g_gpu_hook_expired_handled = 0;
 g_gpu_hook_armed_us = pne_now_us();
 atomic_store(&g_gpu_hook_dcb_arena, (uintptr_t)(
  g_gpu_hook_stage_enhance && g_gpu_enhance_arena
   ? g_gpu_enhance_arena : g_gpu_probe_arena));
 ++g_gpu_hook_arms;
 // Publish last: the hook submits only what it sees armed.
 atomic_store(&g_gpu_hook_state, next_state);
 final_printf("gpu_hook_submit armed stage=%s arm=%u/%u "
  "dcb_bytes=%u max_flips=%u\n",
  g_gpu_hook_stage_enhance ? "enhance" : "fence",
  g_gpu_hook_arms, PNE_GPU_HOOK_MAX_ARMS, dcb_bytes,
  PNE_GPU_HOOK_MAX_FLIPS);
}

// Pre-stage + arm the fence-only DCB (input thread).
static void gpu_hook_arm_fence(void) {
 uint32_t next;
 if (!pne_gpu_hook_arm_fence(atomic_load(&g_gpu_hook_state),
      !g_gpu_hook_stage_enhance, &next))
  return;
 g_gpu_hook_stage_enhance = 0;
 if (!gpu_hook_ensure_arena()) {
  final_printf("gpu_hook_submit arm_failed stage=fence "
   "alloc=%d map=%d cpu_rw=%d\n", g_gpu_probe_alloc_result,
   g_gpu_probe_map_result, g_gpu_probe_cpu_rw_ok);
  atomic_store(&g_gpu_hook_state, PNE_GPU_HOOK_FAILED);
  gpu_hook_report_probe(0);
  return;
 }
 *gpu_hook_label() = 0;
 if (!pne_nr_runtime_gpu_probe_build_dcb(
      (uint64_t)(uintptr_t)gpu_hook_label(),
      (uint32_t *)g_gpu_probe_arena)) {
  final_printf("gpu_hook_submit arm_failed stage=fence "
   "reason=dcb_build\n");
  atomic_store(&g_gpu_hook_state, PNE_GPU_HOOK_FAILED);
  gpu_hook_report_probe(0);
  return;
 }
 gpu_hook_arm_common(next, 6u * sizeof(uint32_t));
}

// PM4-direct candidate vs the driver DCB just encoded
// (pm4_direct.h): built in scratch, compared register by
// register, logged, NEVER submitted (submit=0). Runs on
// every enhance arm -- encode success or failure -- because
// the comparison is only decisive against the real driver
// packets of this load; the old probe-only path logged a
// candidate head only when the driver encode had already
// failed, i.e. exactly when there was nothing to compare.
static void pm4_direct_compare_log(const uint32_t *driver_dcb) {
 uint32_t cand[PNE_PM4_MAX_DCB_DWORDS];
 const uint32_t cand_n = pne_pm4_build_compute_dcb(
  g_gpu_enhance_t.stage_registers,
  g_gpu_enhance_t.user_data_dcb,
  PNE_GPU_ENHANCE_USER_DATA_DWORDS, g_gpu_enhance_t.groups_x,
  g_gpu_enhance_t.groups_y, 1,
  (uint64_t)(uintptr_t)gpu_hook_label(), 1, cand,
  PNE_PM4_MAX_DCB_DWORDS);
 uint32_t cand_packets = 0;
 const int cand_valid = cand_n != 0 &&
  pne_pm4_validate_dcb(cand, cand_n, &cand_packets) ==
   PNE_PM4_OK;
 PnePm4Compare cmp;
 pne_pm4_compare_driver(driver_dcb, PNE_GPU_ENHANCE_DCB_DWORDS,
  cand, cand_n, &cmp);
 final_printf("pm4_direct candidate_dwords=%u valid=%d "
  "packets=%u submit=0 compare=%s driver_packets=%u "
  "driver_unknown=%u driver_extra=%u regs=%u/%u/%u "
  "user_data_exact=%d "
  "fence_exact=%d dispatch_groups=%d initiator=%d "
  "first_mismatch=%d head=%08x %08x %08x %08x\n",
  cand_n, cand_valid, cand_packets, cmp.blocker,
  cmp.driver_packets, cmp.driver_unknown_opcodes,
  cmp.driver_extra_packets, cmp.regs_matched,
  cmp.regs_mismatched, cmp.regs_missing,
  cmp.user_data_exact, cmp.fence_exact,
  cmp.dispatch_groups_match, cmp.dispatch_initiator_match,
  cmp.first_mismatch_index,
  cand_n > 0 ? cand[0] : 0, cand_n > 1 ? cand[1] : 0,
  cand_n > 2 ? cand[2] : 0, cand_n > 3 ? cand[3] : 0);
}

// Diagnostic only, never submitted: re-encode
// DispatchDirect into a sentinel scratch buffer at each
// candidate size and log result + written extent + head.
// Regression probe only: device 2026-12-13 already proved
// size=9 -> 0/extent 7 and size=12 -> -1.
static void gpu_enhance_encode_probe(void) {
 for (uint32_t i = 0;
      i < PNE_GPU_ENHANCE_DISPATCH_SIZE_CANDIDATES; ++i) {
  uint32_t scratch[PNE_GPU_ENHANCE_PROBE_SCRATCH_DWORDS];
  pne_gpu_enhance_encode_fill_sentinel(
   scratch, PNE_GPU_ENHANCE_PROBE_SCRATCH_DWORDS);
  const uint32_t size =
   kPneGpuEnhanceDispatchSizeCandidates[i];
  const int32_t result = sceGnmDispatchDirect(
   scratch, size, g_gpu_enhance_t.groups_x,
   g_gpu_enhance_t.groups_y, 1, 0);
  final_printf("gpu_enhance_encode_probe size=%u "
   "result=%d extent=%u head=%08x %08x %08x %08x\n",
   size, result,
   pne_gpu_enhance_encode_extent(
    scratch, PNE_GPU_ENHANCE_PROBE_SCRATCH_DWORDS),
   scratch[0], scratch[1], scratch[2], scratch[3]);
 }
}

// Diagnostic only, never submitted: re-encode SetCsShader
// into sentinel scratch at each candidate size and log
// result + written extent + head. Regression probe only:
// device size=25 -> 0/extent 15 (reserved slot).
static void gpu_enhance_set_encode_probe(void) {
 for (uint32_t i = 0;
      i < PNE_GPU_ENHANCE_SET_SIZE_CANDIDATES; ++i) {
  uint32_t scratch[PNE_GPU_ENHANCE_SET_PROBE_SCRATCH_DWORDS];
  pne_gpu_enhance_encode_fill_sentinel(
   scratch, PNE_GPU_ENHANCE_SET_PROBE_SCRATCH_DWORDS);
  const uint32_t size = kPneGpuEnhanceSetSizeCandidates[i];
  const int32_t result = sceGnmSetCsShader(
   scratch, size, g_gpu_enhance_t.stage_registers);
  final_printf("gpu_enhance_set_encode_probe size=%u "
   "result=%d extent=%u head=%08x %08x %08x %08x "
   "tail14=%08x tail15=%08x tail24=%08x\n",
   size, result,
   pne_gpu_enhance_encode_extent(
    scratch, PNE_GPU_ENHANCE_SET_PROBE_SCRATCH_DWORDS),
   scratch[0], scratch[1], scratch[2], scratch[3],
   scratch[14], scratch[15], scratch[24]);
 }
}

// Pre-stage + arm the enhance dispatch DCB (input thread).
// DCB layout: driver SetCsShader (25 reserved, 15 written
// + 10 NOP pad) + user-data SET_SH_REG (10) + driver
// DispatchDirect (9 reserved, 7 written + 2 NOP pad) +
// proven EOP fence (6) = 50 dwords, surface in our own
// arena. Device 2026-12-13: size is the exact reserved
// slot (Dispatch size=12 -> -1, size=9 -> 0/extent 7).
// The slots are sentinel-filled first and the written
// extent of each driver packet is measured: device
// 2026-12-12 logged disp= all zero with no return codes,
// so a rejected/short encode was indistinguishable from
// stale arena bytes. Only exact extents arm; anything
// else probes the candidate sizes and fails closed.
static void gpu_hook_arm_enhance(void) {
 uint32_t next;
 if (!pne_gpu_hook_arm_enhance(atomic_load(&g_gpu_hook_state),
      g_gpu_hook_fence_proven, g_gpu_hook_stage_enhance,
      &next))
  return;
 g_gpu_hook_stage_enhance = 1;
 if (!gpu_hook_ensure_enhance_arena()) {
  final_printf("gpu_enhance_selftest skipped=arena_high "
   "blocker=gpu_selftest_arena_not_low arena_hi=%u\n",
   (uint32_t)((uint64_t)(uintptr_t)g_gpu_probe_arena >> 32));
  atomic_store(&g_gpu_hook_state, PNE_GPU_HOOK_FAILED);
  return;
 }
 if (!g_gpu_enhance_prepared) {
  // Prepare latches the bridge one-shot; it runs only
  // behind the fence label proven above, and the built
  // DCB below is reused verbatim on an expiry re-arm.
  // Prepare against the LOW enhance arena, not the probe
  // arena: device 2026-12-10 enhance arena mapped low but
  // prepare still received the probe arena (arena_hi=8), so
  // the 32-bit table gate skipped the self-test and the
  // hook stage failed terminally without submitting.
  const char *prepare_blocker = "none";
  if (!pne_nr_runtime_gpu_enhance_selftest_prepare_ex(
       (uint64_t)(uintptr_t)g_gpu_enhance_arena,
       &g_gpu_enhance_t, &prepare_blocker)) {
   final_printf("gpu_enhance_selftest skipped=gate "
    "blocker=%s arena_hi=%u\n", prepare_blocker,
    (uint32_t)((uint64_t)(uintptr_t)g_gpu_enhance_arena >> 32));
   atomic_store(&g_gpu_hook_state, PNE_GPU_HOOK_FAILED);
   return;
  }
  g_gpu_enhance_prepared = 1;
 }
 uint8_t *arena = (uint8_t *)g_gpu_enhance_arena;
 memcpy(arena + g_gpu_enhance_t.code_offset,
  g_gpu_enhance_t.code_data, g_gpu_enhance_t.code_bytes);
 memcpy(arena + g_gpu_enhance_t.table_offset,
  g_gpu_enhance_t.descriptor,
  sizeof(g_gpu_enhance_t.descriptor));
 pne_nr_runtime_gpu_enhance_selftest_fill(
  (uint32_t *)(arena + g_gpu_enhance_t.surface_offset));
 *gpu_hook_label() = 0;
 uint32_t *dcb = (uint32_t *)arena;
 pne_gpu_enhance_encode_fill_sentinel(
  dcb, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS);
 const int32_t set_result = sceGnmSetCsShader(dcb,
  PNE_GPU_ENHANCE_SET_RESERVED_DWORDS,
  g_gpu_enhance_t.stage_registers);
 const uint32_t set_extent = pne_gpu_enhance_encode_extent(
  dcb, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS);
 int pad_ok = pne_gpu_enhance_encode_complete_tail(
  dcb, set_extent, PNE_GPU_ENHANCE_SET_RESERVED_DWORDS);
 memcpy(dcb + PNE_GPU_ENHANCE_SET_RESERVED_DWORDS,
  g_gpu_enhance_t.user_data_dcb,
  sizeof(g_gpu_enhance_t.user_data_dcb));
 const int32_t dispatch_result = sceGnmDispatchDirect(
  dcb + PNE_GPU_ENHANCE_DISPATCH_OFFSET,
  PNE_GPU_ENHANCE_DISPATCH_RESERVED_DWORDS,
  g_gpu_enhance_t.groups_x, g_gpu_enhance_t.groups_y, 1, 0);
 // Measure before the fence overwrites any overrun.
 const uint32_t dispatch_extent =
  pne_gpu_enhance_encode_extent(
   dcb + PNE_GPU_ENHANCE_DISPATCH_OFFSET,
   PNE_GPU_ENHANCE_DCB_GUARD_DWORDS -
    PNE_GPU_ENHANCE_DISPATCH_OFFSET);
 pad_ok = pad_ok && pne_gpu_enhance_encode_complete_tail(
  dcb + PNE_GPU_ENHANCE_DISPATCH_OFFSET, dispatch_extent,
  PNE_GPU_ENHANCE_DISPATCH_RESERVED_DWORDS);
 const int fence_ok = pne_nr_runtime_gpu_probe_build_dcb(
  (uint64_t)(uintptr_t)gpu_hook_label(),
  dcb + PNE_GPU_ENHANCE_FENCE_OFFSET);
 const int guard_intact =
  pne_gpu_enhance_encode_guard_intact(dcb);
 // Packet-stream verdict: extents prove length, not PM4.
 // The DCB arms only if it also tiles exactly, carries our
 // user-data/fence byte-identical, one dispatch with the
 // self-test grid, and the final NUM_THREAD/PGM/RSRC/
 // USER_DATA register state == the staged values.
 uint32_t expected_fence[PNE_GPU_ENHANCE_FENCE_DWORDS];
 (void)pne_nr_runtime_gpu_probe_build_dcb(
  (uint64_t)(uintptr_t)gpu_hook_label(), expected_fence);
 const PneGpuEnhanceDcbVerdict dcb_verdict =
  pne_gpu_enhance_dcb_validate(
   dcb, g_gpu_enhance_t.user_data_dcb, expected_fence,
   g_gpu_enhance_t.groups_x, g_gpu_enhance_t.groups_y,
   g_gpu_enhance_t.stage_registers);
 if (!dcb_verdict.valid) {
  // Full DCB dump on validation failure (0.25): the next
  // driver-shape surprise must be diagnosable from klog.
  for (uint32_t base = 0; base < PNE_GPU_ENHANCE_DCB_DWORDS;
       base += 10)
   final_printf("gpu_enhance_dcb_dump base=%u "
    "%08x %08x %08x %08x %08x %08x %08x %08x %08x %08x\n",
    base, dcb[base], dcb[base+1], dcb[base+2], dcb[base+3],
    dcb[base+4], dcb[base+5], dcb[base+6], dcb[base+7],
    dcb[base+8], dcb[base+9]);
 }
 final_printf("gpu_enhance_encode set=%d set_extent=%u "
  "set0=%08x set_pad=%08x dispatch=%d dispatch_extent=%u "
  "pad_ok=%d fence_ok=%d guard=%d dcb_valid=%d "
  "dcb_blocker=%s dcb_packets=%u "
  "disp=%08x %08x %08x %08x %08x %08x %08x %08x %08x\n",
  set_result, set_extent, dcb[0],
  dcb[PNE_GPU_ENHANCE_SET_WRITTEN_DWORDS], dispatch_result,
  dispatch_extent, pad_ok, fence_ok, guard_intact,
  dcb_verdict.valid, dcb_verdict.blocker, dcb_verdict.packets,
  dcb[35], dcb[36], dcb[37], dcb[38], dcb[39], dcb[40],
  dcb[41], dcb[42], dcb[43]);
 pm4_direct_compare_log(dcb);
 if (!pne_gpu_enhance_encode_ok(set_result, set_extent,
      dispatch_result, dispatch_extent, pad_ok, fence_ok,
      guard_intact) ||
     !dcb_verdict.valid) {
  gpu_enhance_set_encode_probe();
  gpu_enhance_encode_probe();
  const char* encode_blocker = pne_gpu_enhance_encode_blocker(
   set_result, set_extent, dispatch_result, dispatch_extent,
   pad_ok, fence_ok, guard_intact);
  final_printf("gpu_hook_submit arm_failed stage=enhance "
   "blocker=%s set=%d dispatch=%d fence_ok=%d\n",
   encode_blocker[0] == 'n' && encode_blocker[1] == 'o'
    ? dcb_verdict.blocker
    : encode_blocker,
   set_result, dispatch_result, fence_ok);
  atomic_store(&g_gpu_hook_state, PNE_GPU_HOOK_FAILED);
  // Re-log the plan so klog does not end on the pre-probe
  // blockers=111 snapshot when the probe bits have cleared.
  log_gpu_enhance_plan();
  return;
 }
 gpu_hook_arm_common(next,
  PNE_GPU_ENHANCE_DCB_DWORDS * sizeof(uint32_t));
}

// Display enhance dispatch (gpu_display_enhance.h): the
// self-test DCB shape pointed at the queued display buffer
// behind scanout. Pre-staged per registered buffer on the
// input thread (descriptor table slot + DCB slot in the
// low enhance arena, code shared with the self-test),
// submitted post-flip from the hook only behind the
// exact-token opt-in: submit ordering vs the title's
// rendering/scanout of that buffer is the exact unproven
// blocker (display_submit_order_unproven), so a default
// load never submits and the proof run logs every
// submitted/label/skipped verdict. Arena slots: tables at
// +8192+i*64 (self-test table slot reused only after its
// verdict), DCBs at +32768+i*256, label at the arena tail
// shared with the hook stages (single-flight below and
// the self-test terminal state keep them exclusive).
#define PNE_GPU_DISPLAY_TABLE_OFFSET(i) (8192u + (uint32_t)(i) * 64u)
#define PNE_GPU_DISPLAY_DCB_OFFSET(i) (32768u + (uint32_t)(i) * 256u)
static uint64_t g_gpu_display_staged_signature = 0;
// Stage every registered buffer's DCB slot. Input thread
// only; never while a display dispatch is in flight or
// the self-test stage still owns the arena/label.
static void gpu_display_stage(void) {
 // Adapter gate: display dispatch stages only for a
 // qualified registration (hook-fed, item 1).
 if (!atomic_load(&g_adapter_qualified)) return;
 if (!atomic_load(&g_gpu_display_opt_in) ||
     !atomic_load(&g_descriptor_qualified) ||
     !g_gpu_enhance_prepared || !g_gpu_enhance_arena ||
     atomic_load(&g_gpu_display_in_flight) ||
     atomic_load(&g_gpu_display_failed))
  return;
 const uint32_t hook_state = atomic_load(&g_gpu_hook_state);
 if (hook_state != PNE_GPU_HOOK_DONE) return;
 PneDispSnapshot disp;
 (void)disp_snapshot(&disp);
 if (disp.num < 2 || disp.num > PNE_MAX_DISPLAY_BUFFERS ||
     disp.generation == 0)
  return;
 PneNrGpuEnhancePlan plan;
 (void)pne_nr_runtime_gpu_enhance_plan(disp.attr.pixelFormat,
  disp.attr.tilingMode, disp.attr.width, disp.attr.height,
  disp.attr.pitchInPixel, &plan);
 if (!plan.ready) return;
 // Restage only on registration/params change: the slots
 // are read by the GPU, rewriting them per service poll
 // would race a dispatch the in-flight flag already
 // excludes, for zero new information.
 const uint64_t signature = disp.generation * 1000003ull ^
  ((uint64_t)plan.veil_reduction << 48) ^
  ((uint64_t)plan.vibrance << 40) ^
  ((uint64_t)plan.clarity << 32) ^
  ((uint64_t)plan.deep_blacks << 24) ^
  ((uint64_t)(uint32_t)plan.color_temperature << 8) ^
  ((uint64_t)plan.multiplier << 56) ^
  (uint64_t)plan.pixel_count;
 if (atomic_load(&g_gpu_display_staged) &&
     atomic_load(&g_gpu_display_staged_generation) ==
      disp.generation &&
     g_gpu_display_staged_signature == signature)
  return;
 atomic_store(&g_gpu_display_staged, 0);
 uint8_t *arena = (uint8_t *)g_gpu_enhance_arena;
 memcpy(arena + g_gpu_enhance_t.code_offset,
  g_gpu_enhance_t.code_data, g_gpu_enhance_t.code_bytes);
 for (int32_t i = 0; i < disp.num; ++i) {
  if (!disp.buffers[i]) {
   final_printf("gpu_display_enhance staged=0 "
    "blocker=gpu_display_buffer_missing index=%d\n", i);
   return;
  }
  const uint64_t table_addr =
   (uint64_t)(uintptr_t)g_gpu_enhance_arena +
   PNE_GPU_DISPLAY_TABLE_OFFSET(i);
  PneNrGpuEnhanceDisplay staged;
  const char *blocker = "none";
  if (!pne_nr_runtime_gpu_enhance_display_prepare(
       table_addr, (uint64_t)(uintptr_t)disp.buffers[i],
       disp.attr.pixelFormat, disp.attr.tilingMode,
       disp.attr.width, disp.attr.height,
       disp.attr.pitchInPixel, &staged, &blocker)) {
   final_printf("gpu_display_enhance staged=0 blocker=%s "
    "index=%d\n", blocker, i);
   return;
  }
  memcpy(arena + PNE_GPU_DISPLAY_TABLE_OFFSET(i),
   staged.descriptor, sizeof(staged.descriptor));
  uint32_t *dcb =
   (uint32_t *)(arena + PNE_GPU_DISPLAY_DCB_OFFSET(i));
  pne_gpu_enhance_encode_fill_sentinel(
   dcb, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS);
  const int32_t set_result = sceGnmSetCsShader(dcb,
   PNE_GPU_ENHANCE_SET_RESERVED_DWORDS,
   g_gpu_enhance_t.stage_registers);
  const uint32_t set_extent = pne_gpu_enhance_encode_extent(
   dcb, PNE_GPU_ENHANCE_DCB_GUARD_DWORDS);
  int pad_ok = pne_gpu_enhance_encode_complete_tail(
   dcb, set_extent, PNE_GPU_ENHANCE_SET_RESERVED_DWORDS);
  memcpy(dcb + PNE_GPU_ENHANCE_SET_RESERVED_DWORDS,
   staged.user_data_dcb, sizeof(staged.user_data_dcb));
  const int32_t dispatch_result = sceGnmDispatchDirect(
   dcb + PNE_GPU_ENHANCE_DISPATCH_OFFSET,
   PNE_GPU_ENHANCE_DISPATCH_RESERVED_DWORDS,
   staged.groups_x, staged.groups_y, 1, 0);
  const uint32_t dispatch_extent =
   pne_gpu_enhance_encode_extent(
    dcb + PNE_GPU_ENHANCE_DISPATCH_OFFSET,
    PNE_GPU_ENHANCE_DCB_GUARD_DWORDS -
     PNE_GPU_ENHANCE_DISPATCH_OFFSET);
  pad_ok = pad_ok && pne_gpu_enhance_encode_complete_tail(
   dcb + PNE_GPU_ENHANCE_DISPATCH_OFFSET, dispatch_extent,
   PNE_GPU_ENHANCE_DISPATCH_RESERVED_DWORDS);
  const int fence_ok = pne_nr_runtime_gpu_probe_build_dcb(
   (uint64_t)(uintptr_t)gpu_hook_label(),
   dcb + PNE_GPU_ENHANCE_FENCE_OFFSET);
  const int guard_intact =
   pne_gpu_enhance_encode_guard_intact(dcb);
  uint32_t expected_fence[PNE_GPU_ENHANCE_FENCE_DWORDS];
  (void)pne_nr_runtime_gpu_probe_build_dcb(
   (uint64_t)(uintptr_t)gpu_hook_label(), expected_fence);
  const PneGpuEnhanceDcbVerdict verdict =
   pne_gpu_enhance_dcb_validate(
    dcb, staged.user_data_dcb, expected_fence,
    staged.groups_x, staged.groups_y,
    g_gpu_enhance_t.stage_registers);
  if (!pne_gpu_enhance_encode_ok(set_result, set_extent,
       dispatch_result, dispatch_extent, pad_ok, fence_ok,
       guard_intact) || !verdict.valid) {
   for (uint32_t base = 0;
        base < PNE_GPU_ENHANCE_DCB_DWORDS; base += 10)
    final_printf("gpu_display_dcb_dump index=%d base=%u "
     "%08x %08x %08x %08x %08x %08x %08x %08x %08x %08x\n",
     i, base, dcb[base], dcb[base+1], dcb[base+2],
     dcb[base+3], dcb[base+4], dcb[base+5], dcb[base+6],
     dcb[base+7], dcb[base+8], dcb[base+9]);
   final_printf("gpu_display_enhance staged=0 "
    "blocker=%s index=%d set=%d dispatch=%d\n",
    verdict.valid ? pne_gpu_enhance_encode_blocker(
     set_result, set_extent, dispatch_result,
     dispatch_extent, pad_ok, fence_ok, guard_intact)
     : verdict.blocker, i, set_result, dispatch_result);
   return;
  }
 }
 g_gpu_display_staged_signature = signature;
 atomic_store(&g_gpu_display_staged_generation,
  disp.generation);
 // Publish last: the hook submits only staged slots.
 atomic_store(&g_gpu_display_staged, 1);
 final_printf("gpu_display_enhance staged=1 buffers=%d "
  "pixels=%llu groups=%ux%u gen=%llu "
  "own_neural=1 multiplier=%u device_proof=pending\n",
  disp.num, (unsigned long long)plan.pixel_count,
  plan.groups_x, plan.groups_y,
  (unsigned long long)disp.generation, plan.multiplier);
}
// Input-thread service: opt-in re-read while off (proof
// file may land after load), staging, label verdict.
static void gpu_display_service(uint64_t now) {
 static uint64_t last_opt_in_read_us = 0;
 if ((!atomic_load(&g_gpu_display_opt_in) ||
      !atomic_load(&g_gnm_smoke_opt_in)) &&
     now - last_opt_in_read_us >= 1000000u) {
  last_opt_in_read_us = now;
  (void)gpu_display_read_opt_in();
  (void)gnm_smoke_read_opt_in();
 }
 gpu_display_stage();
}

// Toggle ON edge (input thread): start the one-shot
// sequence. Terminal states stay terminal for this load.
static void gpu_hook_start(void) {
 const uint32_t state = atomic_load(&g_gpu_hook_state);
 if (pne_gpu_hook_is_terminal(state) ||
     pne_gpu_hook_is_armed(state) ||
     pne_gpu_hook_is_claimed(state) ||
     state == PNE_GPU_HOOK_FENCE_SUBMITTED ||
     state == PNE_GPU_HOOK_ENHANCE_SUBMITTED) {
  final_printf("gpu_hook_submit start_skipped state=%s\n",
   pne_gpu_hook_state_name(state));
  return;
 }
 g_gpu_hook_arms = 0;
 g_gpu_hook_stage_enhance = 0;
 g_gpu_hook_fence_proven = 0;
 atomic_store(&g_bubble_gpu_fence_proven, false);
 g_gpu_probe_reported = 0;
 g_gpu_hook_failed_logged = 0;
 g_gpu_enhance_optin_logged = 0;
 g_gpu_probe_start_us = pne_now_us();
 if (!pne_nr_runtime_gpu_probe_begin()) {
  final_printf("gpu_hook_submit start_skipped "
   "reason=probe_gate\n");
  return;
 }
 (void)gpu_display_read_opt_in();
 (void)gnm_smoke_read_opt_in();
 final_printf("gpu_probe symbols=linked "
  "sceGnmAreSubmitsAllowed sceGnmSubmitCommandBuffers "
  "submit_done=never_from_hook enhance_opt_in=%d\n",
  atomic_load(&g_gpu_display_opt_in));
 // Fence only: enhance arms later, only behind opt-in.
 gpu_hook_arm_fence();
}

// Toggle OFF: disarm a never-submitted stage so no submit
// lands after the user turned the probe off. A claimed or
// submitted DCB is already the GPU's; service finishes
// reporting it.
static void gpu_hook_disarm(void) {
 uint32_t state = atomic_load(&g_gpu_hook_state);
 uint32_t next;
 if (pne_gpu_hook_on_expire(state, &next) &&
     atomic_compare_exchange_strong(&g_gpu_hook_state, &state,
      next))
  final_printf("gpu_hook_submit disarmed stage=%s\n",
   g_gpu_hook_stage_enhance ? "enhance" : "fence");
}

static void gpu_hook_log_submitted(void) {
 if (g_gpu_hook_submitted_logged) return;
 g_gpu_hook_submitted_logged = 1;
 final_printf("gpu_hook_submit submitted stage=%s "
  "allowed=%d submit=%d done=%d flips_waited=%u "
  "hook_allowed=%u/%u\n",
  g_gpu_hook_stage_enhance ? "enhance" : "fence",
  atomic_load(&g_gpu_hook_allowed),
  atomic_load(&g_gpu_hook_submit_result),
  atomic_load(&g_gpu_hook_done_result),
  atomic_load(&g_gpu_hook_flips_waited),
  atomic_load(&g_hook_allowed_ones),
  atomic_load(&g_hook_allowed_samples));
}

// Input-thread service (50 ms poll): expiry, label
// verdicts, stage advance, verification. Never blocks
// longer than one bridge report/verify.
static void gpu_hook_service(void) {
 const uint64_t now = pne_now_us();
 gpu_display_service(now);
 uint32_t state = atomic_load(&g_gpu_hook_state);
 if (state == PNE_GPU_HOOK_IDLE ||
     state == PNE_GPU_HOOK_DONE)
  return;
 if (pne_gpu_hook_is_armed(state) &&
     now - g_gpu_hook_armed_us > PNE_GPU_HOOK_ARM_TIMEOUT_US) {
  uint32_t next;
  if (pne_gpu_hook_on_expire(state, &next) &&
      atomic_compare_exchange_strong(&g_gpu_hook_state,
       &state, next))
   state = next;
  else
   state = atomic_load(&g_gpu_hook_state);
 }
 if (state == PNE_GPU_HOOK_EXPIRED) {
  if (g_gpu_hook_expired_handled) return;
  g_gpu_hook_expired_handled = 1;
  final_printf("gpu_hook_submit expired stage=%s arm=%u/%u "
   "flips_waited=%u hook_allowed=%u/%u\n",
   g_gpu_hook_stage_enhance ? "enhance" : "fence",
   g_gpu_hook_arms, PNE_GPU_HOOK_MAX_ARMS,
   atomic_load(&g_gpu_hook_flips_waited),
   atomic_load(&g_hook_allowed_ones),
   atomic_load(&g_hook_allowed_samples));
  if (g_gpu_hook_arms < PNE_GPU_HOOK_MAX_ARMS &&
      pne_nr_runtime_overlay_on()) {
   if (g_gpu_hook_stage_enhance) {
    if (atomic_load(&g_gpu_display_opt_in))
     gpu_hook_arm_enhance();
   } else gpu_hook_arm_fence();
  } else if (!g_gpu_hook_stage_enhance) {
   // Nothing ever submitted: report NOT_RUN so the bridge
   // gate rearms for a later toggle.
   gpu_hook_report_probe(0);
  } else {
   final_printf("gpu_enhance_selftest "
    "skipped=hook_expired\n");
  }
  return;
 }
 if (state == PNE_GPU_HOOK_FAILED) {
  if (!g_gpu_hook_failed_logged) {
   g_gpu_hook_failed_logged = 1;
   final_printf("gpu_hook_submit failed stage=%s "
    "allowed=%d submit=%d done=%d flips_waited=%u\n",
    g_gpu_hook_stage_enhance ? "enhance" : "fence",
    atomic_load(&g_gpu_hook_allowed),
    atomic_load(&g_gpu_hook_submit_result),
    atomic_load(&g_gpu_hook_done_result),
    atomic_load(&g_gpu_hook_flips_waited));
   if (!g_gpu_hook_stage_enhance) gpu_hook_report_probe(0);
  }
  return;
 }
 if (state == PNE_GPU_HOOK_FENCE_SUBMITTED) {
  gpu_hook_log_submitted();
  if (*gpu_hook_label() != 0) {
   g_gpu_hook_fence_proven = 1;
   atomic_store(&g_bubble_gpu_fence_proven, true);
   const int first_fence_verdict = !g_gpu_probe_reported;
   gpu_hook_report_probe(1);
   if (first_fence_verdict)
    log_gpu_enhance_plan();
   g_gpu_hook_arms = 0; // enhance gets its own arm budget
   if (atomic_load(&g_gpu_display_opt_in) ||
       atomic_load(&g_gnm_smoke_opt_in))
    gpu_hook_arm_enhance();
   else if (!g_gpu_enhance_optin_logged) {
    // Stay fence-submitted: gpu_display_service re-reads
    // the opt-in file (1 s throttle) and a later exact
    // token arms enhance without a re-toggle.
    g_gpu_enhance_optin_logged = 1;
    final_printf("gpu_enhance_selftest "
     "skipped=opt_in_absent fence_proven=1\n");
    final_printf("gnm_smoke qualified=0 "
     "blocker=gnm_smoke_opt_in_absent opt_in=0\n");
   }
  } else if (now - atomic_load(&g_gpu_hook_submit_us) >
             PNE_GPU_HOOK_LABEL_TIMEOUT_US) {
   uint32_t next;
   if (pne_gpu_hook_complete(state, 0, &next))
    atomic_store(&g_gpu_hook_state, next);
   final_printf("gpu_hook_submit label_timeout "
    "stage=fence\n");
   {
    const PneGnmSmokeSteps smoke = {
     atomic_load(&g_gnm_smoke_opt_in),
     g_gpu_probe_alloc_result, g_gpu_probe_map_result,
     g_gpu_probe_cpu_rw_ok,
     atomic_load(&g_gpu_hook_submit_result), 0, 0, 0};
    final_printf("gnm_smoke qualified=%d blocker=%s "
     "opt_in=%d alloc=%d map=%d cpu_rw=%d submit=%d "
     "fence_label=0\n", pne_gnm_smoke_qualified(&smoke),
     pne_gnm_smoke_blocker(&smoke), smoke.opt_in,
     smoke.alloc_result, smoke.map_result, smoke.cpu_rw_ok,
     smoke.submit_result);
   }
   gpu_hook_report_probe(0);
  }
  return;
 }
 if (state == PNE_GPU_HOOK_ENHANCE_SUBMITTED) {
  gpu_hook_log_submitted();
  const int label_seen = *gpu_hook_label() != 0;
  if (!label_seen &&
      now - atomic_load(&g_gpu_hook_submit_us) <=
       PNE_GPU_HOOK_LABEL_TIMEOUT_US)
   return;
  uint32_t first_index = 0, first_expected = 0, first_got = 0;
  const uint32_t mismatches = label_seen
   ? pne_nr_runtime_gpu_enhance_selftest_verify(
      (uint32_t *)((uint8_t *)g_gpu_enhance_arena +
       g_gpu_enhance_t.surface_offset),
      &first_index, &first_expected, &first_got)
   : g_gpu_enhance_t.pixel_count;
  final_printf("gpu_enhance_selftest ctx=hook submit=%d "
   "done=%d label=%d pixels=%u mismatches=%u first=%u "
   "expected=%08x got=%08x flips_waited=%u\n",
   atomic_load(&g_gpu_hook_submit_result),
   atomic_load(&g_gpu_hook_done_result), label_seen,
   g_gpu_enhance_t.pixel_count, mismatches, first_index,
   first_expected, first_got,
   atomic_load(&g_gpu_hook_flips_waited));
  const PneDescriptorProofInput dproof = {
   atomic_load(&g_gpu_hook_submit_result),
   atomic_load(&g_gpu_hook_done_result), label_seen,
   g_gpu_enhance_t.pixel_count, mismatches,
   (uint64_t)(uintptr_t)g_gpu_enhance_arena +
    g_gpu_enhance_t.table_offset};
  const int descriptor_qualified =
   pne_descriptor_qualified(&dproof);
  atomic_store(&g_descriptor_qualified,
   descriptor_qualified != 0);
  final_printf("descriptor_proof qualified=%d blocker=%s "
   "mismatches=%u pixels=%u label=%d\n",
   descriptor_qualified, pne_descriptor_proof_blocker(&dproof),
   mismatches, g_gpu_enhance_t.pixel_count, label_seen);
  {
   // GNM smoke verdict over the real probe steps: arena
   // alloc/map/cpu-rw, dispatch DCB submit, EOP fence label,
   // readback mismatches. Fail-closed, named blocker.
   const PneGnmSmokeSteps smoke = {
    atomic_load(&g_gnm_smoke_opt_in) ||
        atomic_load(&g_gpu_display_opt_in),
    g_gpu_probe_alloc_result, g_gpu_probe_map_result,
    g_gpu_probe_cpu_rw_ok,
    atomic_load(&g_gpu_hook_submit_result), label_seen,
    g_gpu_enhance_t.pixel_count, mismatches};
   final_printf("gnm_smoke qualified=%d blocker=%s opt_in=%d "
    "alloc=%d map=%d cpu_rw=%d dispatch_submit=%d "
    "fence_label=%d readback_mismatches=%u pixels=%u\n",
    pne_gnm_smoke_qualified(&smoke),
    pne_gnm_smoke_blocker(&smoke), smoke.opt_in,
    smoke.alloc_result, smoke.map_result, smoke.cpu_rw_ok,
    smoke.submit_result, smoke.fence_label_seen,
    smoke.mismatches, smoke.pixels);
  }
  // Feed the raw evidence to the bridge: descriptor +
  // hook-submit blockers clear there only on this exact
  // pass, so the plan below can reach ready=1 in this load.
  (void)pne_nr_runtime_gpu_enhance_selftest_report(
   dproof.submit_result, dproof.done_result, label_seen,
   g_gpu_enhance_t.pixel_count, mismatches,
   dproof.descriptor_table_addr, 1);
  uint32_t next;
  if (pne_gpu_hook_complete(state,
       label_seen && mismatches == 0, &next))
   atomic_store(&g_gpu_hook_state, next);
  log_gpu_enhance_plan();
 }
}

// Hook side: called only AFTER HOOK_CONTINUE returned, so
// the game's flip is already submitted and untouched.
// Bounded work: atomic loads, one allowed query, and on
// the single winning flip the submit pair. No locks, no
// allocation, no klog, no polling -- cannot stall a flip
// beyond the driver submit call itself.
static void gpu_hook_submit_after_flip(int32_t flip_result) {
 uint32_t state = atomic_load(&g_gpu_hook_state);
 if (!pne_gpu_hook_is_armed(state)) return;
 const uint32_t flips =
  atomic_fetch_add(&g_gpu_hook_flips_waited, 1) + 1;
 const int enabled =
  atomic_load_explicit(&g_flip_probe, memory_order_relaxed) ||
  atomic_load_explicit(&g_recording, memory_order_relaxed);
 int32_t allowed = 0;
 if (enabled && flip_result == 0) {
  allowed = sceGnmAreSubmitsAllowed();
  atomic_fetch_add(&g_hook_allowed_samples, 1);
  if (allowed == 1)
   atomic_fetch_add(&g_hook_allowed_ones, 1);
 }
 const uint32_t action = pne_gpu_hook_decide(state, enabled,
  flip_result, allowed, flips, PNE_GPU_HOOK_MAX_FLIPS);
 if (action == PNE_GPU_HOOK_EXPIRE) {
  uint32_t next;
  if (pne_gpu_hook_on_expire(state, &next))
   atomic_compare_exchange_strong(&g_gpu_hook_state, &state,
    next);
  return;
 }
 if (action != PNE_GPU_HOOK_SUBMIT) return;
 uint32_t claimed;
 if (!pne_gpu_hook_claim(state, &claimed)) return;
 // Single-flight: only the CAS winner submits, exactly
 // once per arm, however many threads enter the hook.
 if (!atomic_compare_exchange_strong(&g_gpu_hook_state,
      &state, claimed))
  return;
 const uint32_t dcb_bytes =
  atomic_load(&g_gpu_hook_dcb_bytes);
 int32_t submit_result = -1;
 int32_t done_result = PNE_NR_GPU_PROBE_STEP_NOT_RUN;
 void *dcb_arena =
  (void *)atomic_load(&g_gpu_hook_dcb_arena);
 if (dcb_arena && dcb_bytes != 0 &&
     dcb_bytes <= PNE_GPU_PROBE_ARENA_BYTES) {
  void *dcb_addrs[1] = {dcb_arena};
  uint32_t dcb_sizes[1] = {dcb_bytes};
  // Pre-submit evidence via ring (no klog in hook); no
  // sceGnmSubmitDone sync on the game thread (0.26) --
  // the fence label is the completion proof.
  hook_log_printf("gpu_hook_submit pre_submit stage=%s "
   "dcb_bytes=%u flips_waited=%u\n",
   state == PNE_GPU_HOOK_ENHANCE_CLAIMED ? "enhance"
                                         : "fence",
   dcb_bytes, flips);
  submit_result = sceGnmSubmitCommandBuffers(1, dcb_addrs,
   dcb_sizes, NULL, NULL);
 }
 atomic_store(&g_gpu_hook_allowed, allowed);
 atomic_store(&g_gpu_hook_submit_result, submit_result);
 atomic_store(&g_gpu_hook_done_result, done_result);
 atomic_store(&g_gpu_hook_submit_us,
   (unsigned long long)pne_now_us());
 uint32_t next;
 if (pne_gpu_hook_on_submit(claimed, submit_result, &next))
  atomic_store(&g_gpu_hook_state, next);
}

// Hook side, display enhance: called only AFTER
// HOOK_CONTINUE returned. Bounded: atomic loads, one
// allowed query, at most one pre-staged DCB submit. The
// target is the queued buffer behind scanout published by
// the flip thread; never the buffer flipping now, never
// twice in one presentation cycle, never while the
// previous label is unseen. Default load: opt-in absent,
// first atomic load returns.
static void gpu_display_submit_after_flip(int32_t flip_result,
                                          int32_t flipping_index) {
 if (!atomic_load_explicit(&g_gpu_display_opt_in,
      memory_order_relaxed) || flip_result != 0)
  return;
 const int enabled =
  atomic_load_explicit(&g_flip_probe, memory_order_relaxed) ||
  atomic_load_explicit(&g_recording, memory_order_relaxed);
 if (!enabled || !g_gpu_enhance_arena) return;
 // Reap a finished dispatch here too: the input service
 // polls at 50 ms, per-frame submits need the label
 // verdict inside the frame.
 if (atomic_load(&g_gpu_display_in_flight) &&
     *gpu_hook_label() != 0) {
  atomic_store(&g_gpu_display_in_flight, 0);
  atomic_fetch_add(&g_gpu_display_label_seen, 1);
 }
 const int32_t target_rel =
  atomic_load(&g_gpu_display_target_rel);
 const int32_t start = atomic_load(&g_gpu_display_start);
 if (target_rel < 0 || target_rel >= 16 ||
     flipping_index == start + target_rel)
  return;
 const PneGpuDisplayGateInput gate = {
  1, // opt_in checked above
  atomic_load(&g_descriptor_qualified) ? 1 : 0,
  atomic_load(&g_gpu_display_bubble_ready),
  atomic_load(&g_gpu_display_staged),
  atomic_load(&g_gpu_display_staged_generation),
  atomic_load(&g_gpu_display_generation),
  target_rel, atomic_load(&g_gpu_display_current_rel),
  atomic_load(&g_gpu_display_pending),
  atomic_load(&g_gpu_display_enhanced[target_rel]),
  atomic_load(&g_gpu_display_in_flight),
  atomic_load(&g_gpu_display_failed)};
 if (!pne_gpu_display_may_submit(&gate)) {
  if (gate.dispatch_in_flight)
   atomic_fetch_add(&g_gpu_display_skipped_in_flight, 1);
  return;
 }
 if (sceGnmAreSubmitsAllowed() != 1) return;
 int expected = 0;
 if (!atomic_compare_exchange_strong(
      &g_gpu_display_in_flight, &expected, 1))
  return;
 // Mark before submit: a failed submit latches failed
 // below, so the mark can never cause a compounding
 // re-dispatch of a buffer that may have been enhanced.
 atomic_store(&g_gpu_display_enhanced[target_rel], 1);
 *gpu_hook_label() = 0;
 void *dcb = (uint8_t *)g_gpu_enhance_arena +
  PNE_GPU_DISPLAY_DCB_OFFSET(target_rel);
 void *dcb_addrs[1] = {dcb};
 uint32_t dcb_sizes[1] = {
  PNE_GPU_ENHANCE_DCB_DWORDS * sizeof(uint32_t)};
 hook_log_printf("gpu_display_enhance pre_submit "
  "target_rel=%d pending=%d\n", target_rel,
  atomic_load(&g_gpu_display_pending));
 const int32_t submit_result =
  sceGnmSubmitCommandBuffers(1, dcb_addrs, dcb_sizes,
                             NULL, NULL);
 // No sceGnmSubmitDone from the hook (0.26).
 atomic_store(&g_gpu_display_submit_us,
  (unsigned long long)pne_now_us());
 if (submit_result != 0) {
  atomic_store(&g_gpu_display_failed, 1);
  return;
 }
 atomic_fetch_add(&g_gpu_display_submitted, 1);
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
 // self-test is pre-staged on the input thread and submits
 // post-flip below (gpu_hook_submit.h). Recording (explicit user opt-in
 // diagnostics) re-enables the full path below. The Up+X
 // flip probe is narrower: submit FIRST via HOOK_CONTINUE,
 // then one read-only flip_status sample (burst-then-sparse)
 // with the flip's own handle -- no telemetry, no submit
 // walk, no display access, nothing before the submit.
 if (!PNE_NR_CPU_DISPLAY_WRITE_ENABLED &&
     !atomic_load_explicit(&g_recording, memory_order_relaxed)) {
  // Substitute-next-flip: armed only behind its opt-in and
  // every arm gate; otherwise begin() is one atomic load and
  // this stays the exact passthrough below.
  uint32_t effective_index = displayBufferIndex;
  int32_t substitute_real = -1;
  uint64_t submit_sequence = 0;
  const int substituting = fg_substitute_begin(videoOutHandle,
   displayBufferIndex, flipMode, &effective_index,
   &substitute_real, &submit_sequence);
  int32_t flip_result = HOOK_CONTINUE(sceGnmSubmitAndFlipCommandBuffers,
   int32_t(*)(uint32_t,void**,uint32_t*,void**,uint32_t*,uint32_t,uint32_t,uint32_t,int64_t),
   count,dcbGpuAddrs,dcbSizesInBytes,ccbGpuAddrs,ccbSizesInBytes,videoOutHandle,effective_index,flipMode,flipArg);
  if (substituting)
   flip_result = fg_substitute_finish(videoOutHandle,
    substitute_real, flip_result);
  fg_submit_history_record(flip_result, videoOutHandle,
   displayBufferIndex, flipMode, submit_sequence);
  // Hook-context GPU self-test submit: post-flip only,
  // single-flight, pre-staged DCB (gpu_hook_submit.h).
  gpu_hook_submit_after_flip(flip_result);
  gpu_display_submit_after_flip(flip_result,
   displayBufferIndex);
  queue_flip_record(flip_result, videoOutHandle,
   displayBufferIndex);
  if (atomic_load_explicit(&g_flip_probe, memory_order_relaxed)) {
   sample_flip_status_probe(flip_result, videoOutHandle,
    displayBufferIndex, flipMode, flipArg);
   // allowed context counters, sparse post-submit (1/16
   // flips): the armed self-test above samples every flip
   // inside its bounded window; this keeps the contextual
   // evidence flowing outside that window.
   if ((atomic_fetch_add(&g_hook_allowed_counter, 1) % 16u) == 0) {
    atomic_fetch_add(&g_hook_allowed_samples, 1);
    if (sceGnmAreSubmitsAllowed() == 1)
     atomic_fetch_add(&g_hook_allowed_ones, 1);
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
 uint32_t effective_index = displayBufferIndex;
 int32_t substitute_real = -1;
 uint64_t submit_sequence = 0;
 const int substituting = fg_substitute_begin(videoOutHandle,
  displayBufferIndex, flipMode, &effective_index,
  &substitute_real, &submit_sequence);
 int32_t flip_result = HOOK_CONTINUE(sceGnmSubmitAndFlipCommandBuffers,
  int32_t(*)(uint32_t,void**,uint32_t*,void**,uint32_t*,uint32_t,uint32_t,uint32_t,int64_t),
  count,dcbGpuAddrs,dcbSizesInBytes,ccbGpuAddrs,ccbSizesInBytes,videoOutHandle,effective_index,flipMode,flipArg);
 if (substituting)
  flip_result = fg_substitute_finish(videoOutHandle,
   substitute_real, flip_result);
 fg_submit_history_record(flip_result, videoOutHandle,
  displayBufferIndex, flipMode, submit_sequence);
 gpu_hook_submit_after_flip(flip_result);
 gpu_display_submit_after_flip(flip_result,
  displayBufferIndex);
 record_flip_for_overlay(flip_result, videoOutHandle,
  displayBufferIndex, flipMode, flipArg);
 return flip_result;
}

int32_t sceVideoOutRegisterBuffers_hook(int32_t handle, int32_t startIndex,
 void *const *addresses, int32_t bufferNum,
 const PneVideoOutBufferAttribute *attribute) {
 // Registration bookkeeping only, callable from load: call
 // the game first, then retain pointers/attr on a coherent
 // success. Never dereference a display buffer here.
 int32_t result = HOOK_CONTINUE(sceVideoOutRegisterBuffers,
  PneVideoOutRegisterBuffersFn,
  handle,startIndex,addresses,bufferNum,attribute);
 // Our own generated-surface registration re-enters here:
 // bookkeeping only, never disp_store over the game's
 // buffers/generation. A coincidental game registration
 // matching all three fields in this window would be
 // skipped the same way and the gates fail closed on the
 // stale generation; it cannot write a display buffer.
 if (atomic_load(&g_own_reg_active) && bufferNum == 1 &&
     handle == atomic_load(&g_own_reg_handle) &&
     startIndex == atomic_load(&g_own_reg_index)) {
  final_printf("own_flip_register result=%d handle=%d "
   "index=%d\n", result, handle, startIndex);
  return result;
 }
 uint32_t nulls = 0;
 if (addresses && bufferNum > 0 &&
     bufferNum <= PNE_MAX_DISPLAY_BUFFERS)
  for (int32_t i = 0; i < bufferNum; ++i)
   if (!addresses[i]) ++nulls;
 const int valid = addresses != NULL &&
  pne_display_registration_valid(result, handle, startIndex,
   bufferNum, nulls, attribute != NULL,
   attribute ? attribute->width : 0,
   attribute ? attribute->height : 0,
   attribute ? attribute->pitchInPixel : 0);
 const char *adapter_blocker = pne_adapter_blocker(
  result, handle, startIndex, bufferNum, nulls,
  attribute != NULL, attribute ? attribute->pixelFormat : 0,
  attribute ? attribute->tilingMode : 0,
  attribute ? attribute->width : 0,
  attribute ? attribute->height : 0,
  attribute ? attribute->pitchInPixel : 0);
 const int adapter_qualified = valid &&
     pne_adapter_qualified(result, handle, startIndex,
      bufferNum, nulls, attribute != NULL,
      attribute ? attribute->pixelFormat : 0,
      attribute ? attribute->tilingMode : 0,
      attribute ? attribute->width : 0,
      attribute ? attribute->height : 0,
      attribute ? attribute->pitchInPixel : 0);
 uint64_t generation = 0;
 if (valid) {
  generation = disp_store(handle, startIndex, addresses,
   bufferNum, attribute);
  atomic_store(&g_adapter_qualified, adapter_qualified != 0);
 }
 else {
  PneDispSnapshot disp;
  (void)disp_snapshot(&disp);
  generation = disp.generation;
 }
 // Rare event: always one clear klog line, addresses never
 // logged. stored=0 keeps any previous registration and
 // says so; stored=1 still leaves the bubble gated on
 // scanout timing.
 const PneDisplayRegistrationLog reg = {
  result, valid, handle, startIndex, bufferNum, nulls,
  attribute ? attribute->pixelFormat : 0,
  attribute ? attribute->tilingMode : 0,
  attribute ? attribute->aspectRatio : 0,
  attribute ? attribute->width : 0,
  attribute ? attribute->height : 0,
  attribute ? attribute->pitchInPixel : 0,
  attribute ? attribute->option : 0, generation,
  adapter_qualified, adapter_blocker};
 char line[384];
 if (pne_display_registration_format(line, sizeof(line),
      &reg) > 0)
  final_printf("%s", line);
 // Gated + not recording: registration log above is the
 // whole job; skip the recording probe entirely.
 if (!PNE_NR_CPU_DISPLAY_WRITE_ENABLED &&
     !atomic_load_explicit(&g_recording, memory_order_relaxed))
  return result;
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
// Re-log captured registration on toggle ON: device
// 2026-12-10 disp_num=3 with no display_registration line in
// the capture window (registration predated it / ring moved
// on), leaving log and state incoherent. Snapshot replay
// names exactly what is stored; addresses never logged.
static void log_display_registration_replay(void) {
 PneDispSnapshot disp;
 (void)disp_snapshot(&disp);
 const PneDisplayRegistrationLog reg = {
  disp.num > 0 ? 0 : -1, disp.num > 0, disp.handle,
  disp.start, disp.num, 0, disp.attr.pixelFormat,
  disp.attr.tilingMode, disp.attr.aspectRatio,
  disp.attr.width, disp.attr.height, disp.attr.pitchInPixel,
  disp.attr.option, disp.generation,
  atomic_load(&g_adapter_qualified) ? 1 : 0,
  atomic_load(&g_adapter_qualified) ? "none"
      : "adapter_registration_invalid"};
 char line[384];
 if (pne_display_registration_format(line, sizeof(line),
      &reg) > 0)
  final_printf("display_registration_replay %s", line + 21);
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
 // Light dormant phase, no fixed 20 s wait: device
 // 2026-12-10 no flicker with this thread absent for 20 s,
 // while a sleeping delay thread + registration hook at
 // load were present -- so thread creation/sleeping is not
 // the suspect; UserService/Pad init + 50 ms polling during
 // the HDR transition is. Stay dormant (250 ms sleep
 // slices, no init, no pad open/read) until the title's
 // display registration is captured, settle 2 s, then init.
 // Fallback wake at 20 s only if registration never lands,
 // so the toggle can never be dead. Not device-proven yet.
 {
  const char *reason = "fallback_20s";
  for (int slices = 0; slices < 80 &&
       atomic_load(&g_running); ++slices) {
   PneDispSnapshot disp;
   (void)disp_snapshot(&disp);
   if (disp.num > 0) { reason = "registration"; break; }
   sceKernelUsleep(250000);
  }
  if (!atomic_load(&g_running)) return NULL;
  if (reason[0] == 'r')
   for (int i = 0; i < 8 && atomic_load(&g_running); ++i)
    sceKernelUsleep(250000);
  if (!atomic_load(&g_running)) return NULL;
  final_printf("input_wake reason=%s load_offset_us=%llu\n",
   reason, (unsigned long long)(pne_now_us() - g_load_us));
 }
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
 // Pad suppression detours (see pad_suppress.h): publish this
 // thread's identity first so our own reads bypass, then
 // detour the title's reads. After pad init, never at load.
 atomic_store(&g_input_thread_id, (uintptr_t)pthread_self());
 final_printf("pad_hooks active=0 menu_closed\n");
 bool was_down = false, auth_was_down = false, upload_was_down = false, disconnect_was_down = false, health_was_down = false;
 bool nr_combo_was_down = false;
 uint32_t menu_nav_prev = 0;
 bool menu_nav_latched = true;
 uint32_t menu_nav_held_action = 0;
 uint64_t menu_nav_held_since_us = 0;
 uint64_t menu_nav_last_repeat_us = 0;
 int gpu_service_polls = 0;
 bool pad_was_connected = false;
 bool menu_was_open = false;
 int handle = 0;
 int pad_open_backoff_polls = 0;
 int combo_settle_polls = 0;
 while (atomic_load(&g_running)) {
  // Pad-open retry backoff (~1 s at the 8 ms poll):
  // reopening every poll when no pad is available is pure
  // load.
  if (handle <= 0 && pad_open_backoff_polls-- <= 0) {
   handle = open_pad();
   if (handle <= 0) pad_open_backoff_polls = 125;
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
   const uint32_t health_chord = ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3 | ORBIS_PAD_BUTTON_TRIANGLE;
   const bool health_down = (data.buttons & health_chord) == health_chord;
   if (health_down && !health_was_down) {
    char health[128];
    pne_health_string(health, sizeof health, 1,
     pne_nr_runtime_menu_is_open() != 0, 0, 0, 0, 0);
    NotifyStatic(TEX_ICON_SYSTEM, health);
    final_printf("health_check %s\n", health);
   }
   health_was_down = health_down;
   // Neural toggle combo chosen by Deniz: D-pad Up + Cross (X), plain press. (The earlier Right + Options combo
   // conflicted on device: Options opens the God of War
   // Ragnarok menu.) Constants from OpenOrbis orbis/Pad.h
   // (same header as the chords above). Fail-closed: the bridge
   // only enables neural planning when every preflight gate is
   // green; today it stays observe-only. Validate the new combo
   // against the title's own bindings on device.
   const uint32_t nr_combo = ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_CROSS;
   const bool nr_combo_down = (data.buttons & nr_combo) == nr_combo;
   // Sample every poll (8 ms), not only on level change:
   // the bridge debounce (150 ms) can ignore a fast release,
   // and only repeated samples let it accept the release
   // instead of latching combo_down forever.
   // Idle skip: only sample the bridge while the combo is
   // held or for a few polls after a level change (debounce
   // settle). Sampling every 8 ms forever takes the bridge
   // state lock for no state change.
   if (nr_combo_down != nr_combo_was_down)
    combo_settle_polls = 40;  // ~320 ms at 8 ms poll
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
     log_component_status("toggle");
    if (flags & PNE_NR_FLAG_CHANGED)
     // Honest label: display write is gated until buffer
     // identity is proven, so ON means probe/diag only --
     // no bubble will appear and the image stays untouched.
     NotifyStatic(TEX_ICON_SYSTEM, (flags & PNE_NR_FLAG_OVERLAY_ON)
        ? "PNE: bubble qualifying" : "PNE: probe OFF");
    // One-shot GPU proof on the ON edge, here on the input
    // thread (never in the flip hook); later toggles no-op.
    if ((flags & PNE_NR_FLAG_CHANGED) &&
        !(flags & PNE_NR_FLAG_OVERLAY_ON)) {
     atomic_store(&g_flip_probe, false);
     pne_nr_runtime_set_bubble_write_authorized(0);
     gpu_hook_disarm();
    }
    if ((flags & PNE_NR_FLAG_CHANGED) &&
        (flags & PNE_NR_FLAG_OVERLAY_ON)) {
     // Probe on BEFORE hooks install, counter reset so the
     // burst sequence starts at the first gated flip.
     atomic_store(&g_flip_status_counter, 0);
     flip_identity_reset();
     atomic_store(&g_flip_probe, true);
     log_display_registration_replay();
     install_hooks_once("toggle-on");
     ensure_flip_thread();
     load_saved_config();
     (void)pne_nr_runtime_prepare();
     // Arm the hook-context GPU self-test: pre-staged here,
     // submitted post-flip by the hook when it sees
     // allowed==1, serviced below on this thread.
     gpu_hook_start();
     log_gpu_enhance_plan();
    }
   }
   nr_combo_was_down = nr_combo_down;
   // In-game menu navigation (menu opens on the Up+X ON
   // edge in the bridge). Edge-triggered D-pad/X/O at the
   // 8 ms poll, directions auto-repeat after 400 ms held
   // (then every 120 ms); latched until every nav button is
   // released after opening so the Up+X combo itself cannot
   // move or confirm. The title does not see these presses:
   // the pad detours suppress them while the menu is open
   // (pad_suppress.h). menu_is_open is lock-free now -- the
   // old try-lock read "closed" under flip-thread contention
   // and reset this latch every poll, eating navigation.
   const bool menu_open_now =
    pne_nr_runtime_menu_is_open() != 0;
   if (menu_open_now && !menu_was_open)
    install_pad_hooks();
   if (!menu_open_now && menu_was_open)
    remove_pad_hooks();
   menu_was_open = menu_open_now;
   if (menu_open_now) {
    const uint32_t nav_mask = ORBIS_PAD_BUTTON_UP |
     ORBIS_PAD_BUTTON_DOWN | ORBIS_PAD_BUTTON_LEFT |
     ORBIS_PAD_BUTTON_RIGHT | ORBIS_PAD_BUTTON_CROSS |
     ORBIS_PAD_BUTTON_CIRCLE;
    const uint32_t nav = data.buttons & nav_mask;
    if (menu_nav_latched) {
     if (nav == 0) menu_nav_latched = false;
     menu_nav_held_action = 0;
    } else {
     const uint32_t pressed = nav & ~menu_nav_prev;
     uint32_t action = 0;
     if (pressed & ORBIS_PAD_BUTTON_UP) action = 1;
     else if (pressed & ORBIS_PAD_BUTTON_DOWN) action = 2;
     else if (pressed & ORBIS_PAD_BUTTON_LEFT) action = 3;
     else if (pressed & ORBIS_PAD_BUTTON_RIGHT) action = 4;
     else if (pressed & ORBIS_PAD_BUTTON_CROSS) action = 5;
     else if (pressed & ORBIS_PAD_BUTTON_CIRCLE) action = 6;
     const uint64_t now_us = pne_now_us();
     if (action >= 1 && action <= 4) {
      menu_nav_held_action = action;
      menu_nav_held_since_us = now_us;
      menu_nav_last_repeat_us = now_us;
     } else if (action == 0 && menu_nav_held_action != 0) {
      // Direction still held (no fresh edge): repeat it.
      static const uint32_t held_bit[5] = {0,
       ORBIS_PAD_BUTTON_UP, ORBIS_PAD_BUTTON_DOWN,
       ORBIS_PAD_BUTTON_LEFT, ORBIS_PAD_BUTTON_RIGHT};
      if (!(nav & held_bit[menu_nav_held_action]))
       menu_nav_held_action = 0;
      else if (now_us - menu_nav_held_since_us >= 400000 &&
               now_us - menu_nav_last_repeat_us >= 120000) {
       action = menu_nav_held_action;
       menu_nav_last_repeat_us = now_us;
      }
     }
     if (action != 0 && !nr_combo_down) {
      const uint32_t mflags =
       pne_nr_runtime_menu_action(action);
      final_printf("menu_action action=%u flags=%u\n",
       (unsigned)action, (unsigned)mflags);
      if (mflags & PNE_NR_MENU_FLAG_SAVED)
       save_saved_config();
      if (!(mflags & PNE_NR_MENU_FLAG_OPEN)) {
       menu_nav_latched = true;
       menu_nav_held_action = 0;
      }
     }
    }
    menu_nav_prev = nav;
   } else {
    menu_nav_prev = 0;
    menu_nav_latched = true;
    menu_nav_held_action = 0;
   }
   const uint32_t quit = ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3 |
    ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1 | ORBIS_PAD_BUTTON_SQUARE;
   if ((data.buttons & quit) == quit) {
    atomic_store(&g_flip_probe, false);
    gpu_hook_disarm();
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
  // Hook-context GPU self-test service: expiry, label
  // verdicts, enhance arming, surface verification. Its
  // cadence stays ~50 ms (every 6th poll); the pad poll
  // itself is 8 ms so combo/menu edges land within a frame
  // instead of up to 50 ms late (device 2026-12-13: menu
  // felt slow to open, short taps could fall between polls).
  if (++gpu_service_polls >= 6) {
   gpu_service_polls = 0;
   gpu_hook_service();
   screenshot_poll_request();
   drain_hook_log_ring();
   // Prebuild overlay caches off the flip thread (0.25):
   // bubble digits + menu spans rasterize here; the flip
   // thread only blits prebuilt caches within budget.
   if (pne_nr_runtime_overlay_on()) {
    PneDispSnapshot disp;
    if (disp_snapshot(&disp) && disp.num > 0)
     (void)pne_nr_runtime_overlay_prebuild(
      disp.attr.pixelFormat, disp.attr.tilingMode,
      disp.attr.width, disp.attr.height,
      disp.attr.pitchInPixel, 16667, pne_now_us);
   }
  }
  sceKernelUsleep(8000);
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
 // Component inventory: every component names itself in klog
 // at load, present or blocked (Deniz: log all components).
 // Honest states only: DLSZIKA graph106/plan proven on host,
 // dispatch gated; FG presentation gated off until its
 // device proofs exist (content today is at most the
 // raw-copy proof frame, never a generated frame); menu is
 // a separate package.
 log_component_status("load");
 // Flicker guard proof line: load does no visual work. Any
 // future load-time toast/hook/thread must update this line
 // and the contract test, or the klog claim becomes false.
 final_printf("flicker_guard load_toast=0 "
  "hooks=registration_only input=dormant_until_registration "
  "flip_thread=deferred config_io=deferred\n");
 // No visual loading notification: device 2026-12-09 the
 // screen flickered 10-15 s at plugin loading during the
 // HDR10 transition, with no hooks/display writes at load.
 // The toast is the remaining load-time visual suspect;
 // klog above is the load proof, failure toasts stay.
 atomic_store(&g_shutting_down, false);
 atomic_store(&g_flip_probe, false);
 atomic_store(&g_gpu_hook_state, PNE_GPU_HOOK_IDLE);
 g_frequency = sceKernelGetProcessTimeCounterFrequency();
 g_load_us = pne_now_us();
 // Fail-closed, never fail the title: plugin_load returns 0
 // on every path. A load error here must disable NR, not
 // take the game down with it (0.22 crash discipline).
 if (!g_frequency) {
  final_printf("plugin_load timer_failed nr_disabled "
   "game_unaffected\n");
  atomic_store(&g_running, false);
  pne_nr_runtime_force_off();
  return 0;
 }
 // Bridge starts fail-closed: only "plugin loaded" is evidenced
 // here; firmware/adapter/readback/backend/hashes/activation
 // stay unproven until device evidence sets them.
 disp_clear();
 g_input_thread_started = false;
 g_flip_thread_started = false;
 g_export_thread_started = false;
 pne_nr_runtime_reset();
 final_printf("plugin_load step=runtime_reset_done\n");
 pne_nr_runtime_set_preflight(1, 0, 0, 0, 0, 0, 0, 0);
 // Load while gated: no submit/flip detour, no config file
 // IO, no .sb prepare, no telemetry/GitHub thread, and the
 // input thread stays dormant (no pad init/polling) until
 // display registration. The
 // one load-time hook is registration-only, so the title's
 // sceVideoOutRegisterBuffers is captured instead of missed
 // (disp_num=0 blocker). Failure to install it is logged
 // and retried on the toggle; it does not fail the load.
 atomic_store(&g_running, true);
 (void)install_display_probe_hook();
 final_printf("submit hook deferred until recording/toggle; "
  "input dormant until registration\n");
 if (scePthreadCreate(&g_input_thread, NULL,
      input_thread, NULL, "pne_input") != 0) {
  // Same fail-closed rule: NR off, hooks removed, load
  // still succeeds so the title opens untouched.
  final_printf("plugin_load input_thread_failed "
   "nr_disabled game_unaffected\n");
  atomic_store(&g_running, false);
  remove_hooks();
  pne_nr_runtime_force_off();
  disp_clear();
  return 0;
 }
 g_input_thread_started = true;
 final_printf("plugin_load step=input_thread_started\n");
 // Export verification starts here, at load, in its own
 // thread -- never gated on the toggle, flip registration or
 // bubble gate (see g_export_state). A thread-creation
 // failure is non-fatal for the load: export simply stays
 // unverified and the gate keeps naming export_unverified.
 // It is still terminal in shared state (state=2, reason
 // thread_failed) so the flip thread re-logs it instead of
 // the failure vanishing with the load-time line.
 atomic_store(&g_export_state, 0);
 atomic_store(&g_export_verified, 0);
 atomic_store(&g_export_fed, 0);
 atomic_store(&g_export_reason, PNE_EXPORT_REASON_NONE);
 atomic_store(&g_dlszika_state, 0);
 atomic_store(&g_dlszika_verified, 0);
 atomic_store(&g_dlszika_manifest_fed, 0);
 atomic_store(&g_dlszika_weights_fed, 0);
 atomic_store(&g_dlszika_reason, PNE_EXPORT_REASON_NONE);
 g_export_thread_started = false;
 if (scePthreadCreate(&g_export_thread, NULL,
      export_verify_thread, NULL, "pne_export") == 0) {
  g_export_thread_started = true;
  final_printf("plugin_load step=export_thread_started\n");
 }
 else {
  final_printf("export_verify thread failed; export stays "
   "unverified\n");
  atomic_store(&g_export_reason, PNE_EXPORT_REASON_THREAD_FAILED);
  atomic_store(&g_export_state, 2);
  atomic_store(&g_dlszika_reason,
   PNE_EXPORT_REASON_THREAD_FAILED);
  atomic_store(&g_dlszika_state, 2);
 }
 // No flip-event thread at load: it starts on toggle ON to
 // collect scanout evidence, then draws only if the bubble
 // gate is ready in this load/generation.
 g_flip_thread_started = false;
 pne_nr_runtime_set_bubble_write_authorized(0);
 final_printf("flip_event thread deferred until toggle\n");
 final_printf("plugin_load done\n");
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
 atomic_store(&g_shutting_down, true);
 atomic_store(&g_flip_probe, false);
 pne_nr_runtime_force_off();
 atomic_store(&g_running, false);
 // Join every thread BEFORE removing hooks (0.26): a
 // thread still in install/prebuild/draw must not race
 // hook removal or touch state after reset. The export
 // thread aborts at its next 1 MiB yield once g_running
 // is false, so its join is bounded.
 if (g_export_thread_started) {
  scePthreadJoin(g_export_thread, NULL);
  g_export_thread_started = false;
 }
 if (g_flip_thread_started) {
  scePthreadJoin(g_flip_thread, NULL);
  g_flip_thread_started = false;
 }
 if (g_input_thread_started) {
  scePthreadJoin(g_input_thread, NULL);
  g_input_thread_started = false;
 }
 remove_hooks();
 disp_clear();
 // Hooks removed and threads joined above: no hook can
 // claim a submit now. Arena stays mapped (a submitted
 // DCB's label write may still land into it).
 atomic_store(&g_gpu_hook_state, PNE_GPU_HOOK_IDLE);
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
