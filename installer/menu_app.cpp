// NR configuration app screen: opens showing only the render
// config menu (Deniz's product shape). Drawing/input use only
// evidenced surfaces:
// - VideoOut: same call sequence as opengnm/tests/
//   hardware_smoke.c (Open/GetResolutionStatus/direct-memory
//   buffers/SetBufferAttribute/RegisterBuffers/AddFlipEvent/
//   SetFlipRate/SubmitFlip), resolved at runtime with
//   sceKernelDlsym because the pinned OpenOrbis libSceVideoOut
//   stub does not export sceVideoOutRegisterBuffers (proven by
//   the plugin link failure; same pattern as plugin main.c).
// - Pad/UserService/direct-memory/equeue: same calls and
//   constants as the GoldHEN plugin input thread, but NOT
//   direct eboot imports. PKG 018 crashed before main with
//   CE-34878-0 / klog 0xa0020101 PRX_NOT_RESOLVED_FUNCTION
//   and no [PNE] log: its eboot added exactly 14 direct
//   imports over the launching pre-menu eboot (Pad x4,
//   UserService x2, libkernel direct-memory/equeue x6,
//   LoadStartModule+Dlsym). All but the two bootstrap calls
//   (the VideoOut pattern above, also used by the OpenOrbis
//   using_library/piglet samples) are now resolved at
//   runtime; tools/check_eboot_imports.py gates the build
//   so no new direct import can re-enter unnoticed.
// - Menu model + raster: pne::gcn8 render_config_menu /
//   fps_bubble_raster into the linear RGBA8 VideoOut buffer
//   (A8B8G8R8 byte order matches the staging layout).
// Fail-closed: any unresolved symbol or VideoOut failure
// returns nonzero and the installer keeps its notification
// path; nothing here touches the plugin or plugins.ini.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

extern "C" {
#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>
}

#include "../platform/ps4/gcn8/host/fps_bubble_raster.h"
#include "../platform/ps4/gcn8/host/render_config_menu.h"
#include "menu_input.h"
#include "fnv1a64.h"

namespace {

using namespace pne::gcn8;

constexpr const char* kConfigPath =
    "/data/GoldHEN/ps4_neural_engine_config.txt";
constexpr const char* kConfigTmpPath =
    "/data/GoldHEN/ps4_neural_engine_config.txt.pne-tmp";
constexpr const char* kConfigBakPath =
    "/data/GoldHEN/ps4_neural_engine_config.txt.pne-bak";
constexpr const char* kMenuLogPath =
    "/data/GoldHEN/ps4_neural_engine_menu.log";

// Persistent menu proof log (FTP-readable): entered/config/save/
// exit lines, so an installed menu run is provable without a
// screen photo. Append-only; a log failure never blocks menu.
void menu_log(const char* line) {
    const int fd = ::open(kMenuLogPath,
                          O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    std::size_t offset = 0;
    const std::size_t length = std::strlen(line);
    while (offset < length) {
        const ssize_t written =
            ::write(fd, line + offset, length - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) break;
        offset += static_cast<std::size_t>(written);
    }
    (void)::fsync(fd);
    (void)::close(fd);
}

// Every exit path logs its stage: codes 11-17 used to return
// silently, so a failed menu run was indistinguishable from
// one that never started in the proof log.
int menu_exit(int code, const char* stage) {
    char line[96];
    std::snprintf(line, sizeof(line),
                  "menu exit code=%d stage=%s\n", code, stage);
    menu_log(line);
    return code;
}

// FNV-1a 64 fingerprint (installer/fnv1a64.h, shared with
// the installer marker and the plugin config proof): detects
// a torn config copy; not cryptographic.
std::uint64_t fnv1a64(const char* data, std::size_t length) {
    return pne_fnv1a64(data, length);
}

bool hash_file(const char* path, std::uint64_t* hash_out,
               std::size_t* bytes_out) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    char buffer[4096];
    std::uint64_t hash = PNE_FNV1A64_OFFSET;
    std::size_t total = 0;
    for (;;) {
        const std::size_t n = std::fread(buffer, 1, sizeof(buffer), f);
        hash = pne_fnv1a64_update(hash, buffer, n);
        total += n;
        if (n < sizeof(buffer)) break;
    }
    const bool ok = std::ferror(f) == 0;
    std::fclose(f);
    if (!ok) return false;
    *hash_out = hash;
    *bytes_out = total;
    return true;
}
// ~30 s with no connected pad: exit instead of running
// forever on a screen nobody can dismiss. Time-based (the
// poll cadence is 1 ms now, not a frame).
constexpr std::uint64_t kNoPadTimeoutMs = 30000;
// Reopen attempts are throttled to ~256 ms: hammering
// scePadOpen/get-initial-user every poll when no pad
// exists buys nothing and churns the system services the
// menu is waiting on.
constexpr std::uint64_t kPadReopenMs = 256;
// Triple buffer: displayed + flip-queued + being drawn.
// With two buffers a press arriving while a flip was
// queued forced either drawing into the displayed buffer
// (tearing) or waiting for vsync before even sampling
// the pad again; the third buffer lets every press draw
// and submit immediately, polling never blocks on flip.
constexpr int kBufferCount = 3;

struct VideoOutFns {
    int32_t (*open)(int32_t, int32_t, int32_t, void*);
    int32_t (*close)(int32_t);
    int32_t (*get_resolution)(int32_t, OrbisVideoOutResolutionStatus*);
    void (*set_attribute)(OrbisVideoOutBufferAttribute*, uint32_t,
                          uint32_t, uint32_t, uint32_t, uint32_t,
                          uint32_t);
    int32_t (*register_buffers)(int32_t, int32_t, void* const*,
                                int32_t,
                                const OrbisVideoOutBufferAttribute*);
    int32_t (*unregister_buffers)(int32_t, int32_t);
    int32_t (*add_flip_event)(OrbisKernelEqueue, int32_t, void*);
    // Teardown-only, resolved optionally (NULL = skip, the
    // scePadClose pattern): deleting the equeue while its
    // flip event is still registered is the unevidenced
    // order; process exit reclaims anything left behind.
    int32_t (*delete_flip_event)(OrbisKernelEqueue, int32_t,
                                 void*);
    int32_t (*set_flip_rate)(int32_t, int32_t);
    int32_t (*submit_flip)(int32_t, int32_t, int32_t, int64_t);
};

template <typename Fn>
bool resolve(int32_t module, const char* name, Fn* out) {
    void* address = nullptr;
    if (sceKernelDlsym(module, name, &address) != 0 || !address)
        return false;
    *out = reinterpret_cast<Fn>(address);
    return true;
}

bool resolve_video_out(VideoOutFns* fns) {
    int32_t module = static_cast<int32_t>(
        sceKernelLoadStartModule("libSceVideoOut.sprx", 0, nullptr,
                                 0, nullptr, nullptr));
    if (module < 0)
        module = static_cast<int32_t>(sceKernelLoadStartModule(
            "/system/common/lib/libSceVideoOut.sprx", 0, nullptr, 0,
            nullptr, nullptr));
    if (module < 0) return false;
    (void)resolve(module, "sceVideoOutDeleteFlipEvent",
                  &fns->delete_flip_event);
    return resolve(module, "sceVideoOutOpen", &fns->open) &&
           resolve(module, "sceVideoOutClose", &fns->close) &&
           resolve(module, "sceVideoOutGetResolutionStatus",
                   &fns->get_resolution) &&
           resolve(module, "sceVideoOutSetBufferAttribute",
                   &fns->set_attribute) &&
           resolve(module, "sceVideoOutRegisterBuffers",
                   &fns->register_buffers) &&
           resolve(module, "sceVideoOutUnregisterBuffers",
                   &fns->unregister_buffers) &&
           resolve(module, "sceVideoOutAddFlipEvent",
                   &fns->add_flip_event) &&
           resolve(module, "sceVideoOutSetFlipRate",
                   &fns->set_flip_rate) &&
           resolve(module, "sceVideoOutSubmitFlip",
                   &fns->submit_flip);
}

struct RuntimeFns {
    // libkernel direct memory + equeue
    std::size_t (*get_direct_memory_size)();
    int32_t (*allocate_direct_memory)(off_t, off_t, std::size_t,
                                      std::size_t, int32_t, off_t*);
    int32_t (*map_direct_memory)(void**, std::size_t, int32_t,
                                 int32_t, off_t, std::size_t);
    int32_t (*create_equeue)(OrbisKernelEqueue*, const char*);
    int32_t (*delete_equeue)(OrbisKernelEqueue);
    int32_t (*wait_equeue)(OrbisKernelEqueue, OrbisKernelEvent*,
                           int32_t, int32_t*, OrbisKernelUseconds*);
    // libSceUserService
    int32_t (*user_service_initialize)(void*);
    int32_t (*user_service_get_initial_user)(int32_t*);
    // libScePad
    int32_t (*pad_init)();
    int32_t (*pad_open)(int32_t, int32_t, int32_t, void*);
    int32_t (*pad_get_handle)(int32_t, uint32_t, uint32_t);
    int32_t (*pad_read_state)(int32_t, OrbisPadData*);
    // Teardown-only, resolved optionally (NULL = skip): a
    // missing symbol must not keep the menu from opening,
    // and process exit reclaims anything left behind.
    int32_t (*pad_close)(int32_t);
    int32_t (*release_direct_memory)(off_t, std::size_t);
    // Monotonic clock for input repeat timing, resolved
    // optionally (same symbols the plugin uses): the old
    // fake clock advanced 8/16 ms per loop iteration
    // regardless of real raster+flip time, so a held
    // direction repeated far slower than its 80 ms spec.
    std::uint64_t (*get_process_time_counter)();
    std::uint64_t (*get_process_time_counter_frequency)();
};

int32_t load_module(const char* name) {
    int32_t module = static_cast<int32_t>(sceKernelLoadStartModule(
        name, 0, nullptr, 0, nullptr, nullptr));
    if (module >= 0) return module;
    char path[96];
    std::snprintf(path, sizeof(path), "/system/common/lib/%s", name);
    return static_cast<int32_t>(sceKernelLoadStartModule(
        path, 0, nullptr, 0, nullptr, nullptr));
}

// Fail-closed: every pointer must resolve before the menu
// touches VideoOut, so a missing module/symbol is a logged
// menu exit, never an unresolved-function crash.
bool resolve_runtime(RuntimeFns* fns) {
    const int32_t kernel = load_module("libkernel.sprx");
    const int32_t user = load_module("libSceUserService.sprx");
    const int32_t pad = load_module("libScePad.sprx");
    if (kernel < 0 || user < 0 || pad < 0) return false;
    const bool ok =
        resolve(kernel, "sceKernelGetDirectMemorySize",
                   &fns->get_direct_memory_size) &&
           resolve(kernel, "sceKernelAllocateDirectMemory",
                   &fns->allocate_direct_memory) &&
           resolve(kernel, "sceKernelMapDirectMemory",
                   &fns->map_direct_memory) &&
           resolve(kernel, "sceKernelCreateEqueue",
                   &fns->create_equeue) &&
           resolve(kernel, "sceKernelDeleteEqueue",
                   &fns->delete_equeue) &&
           resolve(kernel, "sceKernelWaitEqueue",
                   &fns->wait_equeue) &&
           resolve(user, "sceUserServiceInitialize",
                   &fns->user_service_initialize) &&
           resolve(user, "sceUserServiceGetInitialUser",
                   &fns->user_service_get_initial_user) &&
           resolve(pad, "scePadInit", &fns->pad_init) &&
           resolve(pad, "scePadOpen", &fns->pad_open) &&
           resolve(pad, "scePadGetHandle", &fns->pad_get_handle) &&
           resolve(pad, "scePadReadState", &fns->pad_read_state);
    if (!ok) return false;
    (void)resolve(pad, "scePadClose", &fns->pad_close);
    (void)resolve(kernel, "sceKernelReleaseDirectMemory",
                  &fns->release_direct_memory);
    (void)resolve(kernel, "sceKernelGetProcessTimeCounter",
                  &fns->get_process_time_counter);
    (void)resolve(kernel,
                  "sceKernelGetProcessTimeCounterFrequency",
                  &fns->get_process_time_counter_frequency);
    return true;
}

void load_store(RenderConfigStore* store) {
    *store = RenderConfigStore{};
    FILE* f = std::fopen(kConfigPath, "rb");
    if (!f) {
        menu_log("menu config absent, universal default\n");
        return;
    }
    char text[8192];
    std::size_t n = std::fread(text, 1, sizeof(text) - 1, f);
    // Oversize or unreadable config: keep defaults, never deserialize
    // a silently truncated store.
    const bool oversize =
        n == sizeof(text) - 1 && std::fgetc(f) != EOF;
    const bool read_error = std::ferror(f) != 0;
    std::fclose(f);
    if (oversize || read_error) {
        menu_log("menu config oversize_or_read_error, defaults\n");
        return;
    }
    text[n] = 0;
    // Corrupt text clears to defaults inside deserialize.
    const bool ok = render_config_store_deserialize(store, text, n);
    char line[160];
    std::snprintf(line, sizeof(line),
                  "menu config %s entries=%u bytes=%u fnv=%016llx\n",
                  ok ? "loaded" : "corrupt_defaults",
                  static_cast<unsigned>(store->count),
                  static_cast<unsigned>(n),
                  static_cast<unsigned long long>(fnv1a64(text, n)));
    menu_log(line);
}

bool save_store(const RenderConfigStore& store) {
    char text[8192];
    std::size_t need =
        render_config_store_serialize(&store, text, sizeof(text));
    if (need == 0 || need > sizeof(text)) return false;
    // Atomic replace: write a fresh 0644 tmp file, fsync, rename over
    // the config. A crash mid-save leaves the previous config intact.
    const std::size_t length = need - 1;
    (void)std::remove(kConfigTmpPath);
    const int fd = ::open(kConfigTmpPath, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return false;
    bool ok = true;
    std::size_t offset = 0;
    while (offset < length) {
        const ssize_t written = ::write(fd, text + offset, length - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) { ok = false; break; }
        offset += static_cast<std::size_t>(written);
    }
    if (ok && ::fsync(fd) != 0) ok = false;
    if (::close(fd) != 0) ok = false;
    if (!ok) {
        (void)std::remove(kConfigTmpPath);
        menu_log("menu config save failed stage=tmp_write\n");
        return false;
    }
    // Keep the previous config as .pne-bak before replacing it,
    // so a bad save is recoverable by renaming the backup back.
    // Absent and unreadable are different: an existing config
    // we cannot read must not be overwritten without a backup,
    // and a failed backup rename aborts the save with the
    // previous config still in place (never roll back to a
    // stale .pne-bak from an older save).
    struct stat config_stat {};
    const bool config_exists = ::stat(kConfigPath, &config_stat) == 0;
    std::uint64_t old_hash = 0;
    std::size_t old_bytes = 0;
    const bool had_config = config_exists &&
        hash_file(kConfigPath, &old_hash, &old_bytes);
    if (config_exists && !had_config) {
        (void)std::remove(kConfigTmpPath);
        menu_log("menu config save failed stage=existing_unreadable\n");
        return false;
    }
    bool backed_up = false;
    if (had_config) {
        if (std::rename(kConfigPath, kConfigBakPath) != 0) {
            (void)std::remove(kConfigTmpPath);
            menu_log("menu config save failed stage=backup_rename\n");
            return false;
        }
        backed_up = true;
    }
    if (std::rename(kConfigTmpPath, kConfigPath) != 0) {
        if (backed_up) (void)std::rename(kConfigBakPath, kConfigPath);
        (void)std::remove(kConfigTmpPath);
        menu_log("menu config save failed stage=rename_rolled_back\n");
        return false;
    }
    // Read-back verify: installed bytes must hash to exactly
    // what was serialized; otherwise roll back to the backup.
    const std::uint64_t want = fnv1a64(text, length);
    std::uint64_t got_hash = 0;
    std::size_t got_bytes = 0;
    if (!hash_file(kConfigPath, &got_hash, &got_bytes) ||
        got_hash != want || got_bytes != length) {
        (void)std::remove(kConfigPath);
        if (backed_up) (void)std::rename(kConfigBakPath, kConfigPath);
        menu_log("menu config save failed stage=verify_rolled_back\n");
        return false;
    }
    char line[192];
    std::snprintf(line, sizeof(line),
                  "menu config saved entries=%u bytes=%u "
                  "fnv=%016llx backup=%d\n",
                  static_cast<unsigned>(store.count),
                  static_cast<unsigned>(length),
                  static_cast<unsigned long long>(want),
                  backed_up ? 1 : 0);
    menu_log(line);
    return true;
}

int open_pad(const RuntimeFns& rt) {
    int32_t user = 0;
    if (rt.user_service_get_initial_user(&user) < 0) return 0;
    int h = rt.pad_open(user, 0, 0, nullptr);
    if (h == ORBIS_PAD_ERROR_ALREADY_OPENED)
        h = rt.pad_get_handle(user, 0, 0);
    return h > 0 ? h : 0;
}

// Every acquired resource, so EVERY exit path (not just the
// clean close) releases the same set in the same order.
// The early exits used to leak the direct-memory allocation
// (map/register/flip-event/menu-open failures) and the pad
// handle (menu-open/no-pad/flip-failure), relying on process
// exit to reclaim them while main.c still had to run its
// exit path on a half-torn-down VideoOut.
struct MenuResources {
    int32_t handle = -1;  // VideoOut; valid handles are >= 0
    bool buffers_registered = false;
    bool flip_event_added = false;
    OrbisKernelEqueue queue = 0;
    bool queue_created = false;
    int pad = 0;
    off_t direct = -1;
    bool direct_allocated = false;
    std::size_t direct_size = 0;
};

void teardown_menu(const RuntimeFns& rt, const VideoOutFns& vo,
                   MenuResources* res) {
    if (res->buffers_registered) {
        vo.unregister_buffers(res->handle, 0);
        res->buffers_registered = false;
    }
    if (res->flip_event_added && vo.delete_flip_event)
        (void)vo.delete_flip_event(res->queue, res->handle,
                                   nullptr);
    res->flip_event_added = false;
    if (res->queue_created) {
        (void)rt.delete_equeue(res->queue);
        res->queue_created = false;
    }
    if (res->handle >= 0) {
        vo.close(res->handle);
        res->handle = -1;
    }
    if (res->pad > 0 && rt.pad_close)
        (void)rt.pad_close(res->pad);
    res->pad = 0;
    if (res->direct_allocated && rt.release_direct_memory)
        (void)rt.release_direct_memory(res->direct,
                                       res->direct_size);
    res->direct_allocated = false;
}

}  // namespace

extern "C" int pne_menu_app_run(void) {
    menu_log("menu entered DLSZIKA experimental 0.26 "
             "(PKG 026, APP_VER 01.21)\n");
    RuntimeFns rt{};
    if (!resolve_runtime(&rt))
        return menu_exit(9, "runtime_resolve");
    VideoOutFns vo{};
    if (!resolve_video_out(&vo))
        return menu_exit(10, "videoout_resolve");

    MenuResources res;
    res.handle = vo.open(0, ORBIS_VIDEO_OUT_BUS_MAIN, 0, nullptr);
    if (res.handle < 0) return menu_exit(11, "videoout_open");
    const int32_t handle = res.handle;
    OrbisVideoOutResolutionStatus status{};
    if (vo.get_resolution(handle, &status) != 0) {
        teardown_menu(rt, vo, &res);
        return menu_exit(12, "videoout_resolution");
    }
    // ResolutionStatus carries full (status.width/height,
    // 3840x2160 on a Pro in supersampling/4K) and pane
    // (paneWidth/paneHeight, the 1920x1080 surface a normal
    // app registers). The old code registered a full-sized
    // buffer: VideoOut then presented it anisotropically --
    // device photo 2026-12-13 showed the panel stretched
    // across ~87% of the screen instead of its designed
    // third, glyphs wide, theme washed out. Register the
    // pane size; fall back to full only when the pane
    // fields are absent/implausible.
    const bool pane_ok =
        status.paneWidth >= 640 && status.paneWidth <= 7680 &&
        status.paneHeight >= 480 && status.paneHeight <= 4320;
    // App menu is a 1080p surface (homebrew VideoOut apps
    // register 1920x1080 pane buffers; a 4K buffer quadruples
    // every CPU fill/raster into WC direct memory and was a
    // root cause of the 0.22 navigation lag). Never register
    // larger than 1920x1080 for this menu. Whether VideoOut
    // upscales a 1920x1080 buffer on a 3840x2160 pane (vs
    // presenting it unscaled) is console-proof still owed;
    // the log line below records the geometry it ran with.
    uint32_t width = pane_ok ? status.paneWidth : status.width;
    uint32_t height =
        pane_ok ? status.paneHeight : status.height;
    if (width > 1920) width = 1920;
    if (height > 1080) height = 1080;
    // Fail closed on an implausible resolution instead of
    // allocating/registering buffers for a guessed geometry.
    if (width < 640 || height < 480) {
        teardown_menu(rt, vo, &res);
        return menu_exit(12, "videoout_resolution_bounds");
    }
    {
        char line[128];
        std::snprintf(line, sizeof(line),
                      "menu video full=%ux%u pane=%ux%u "
                      "buffer=%ux%u\n",
                      status.width, status.height,
                      status.paneWidth, status.paneHeight,
                      width, height);
        menu_log(line);
    }
    const std::size_t buffer_size =
        static_cast<std::size_t>(width) * height * 4;
    const std::size_t stride =
        (buffer_size + 0xffffu) & ~std::size_t(0xffffu);
    res.direct_size = stride * kBufferCount;

    if (rt.allocate_direct_memory(
            0, static_cast<off_t>(rt.get_direct_memory_size()),
            res.direct_size, 64 * 1024, 3 /* WC_GARLIC */,
            &res.direct) != 0) {
        teardown_menu(rt, vo, &res);
        return menu_exit(13, "direct_memory_alloc");
    }
    res.direct_allocated = true;
    void* mapped = nullptr;
    const int protection = 0x01 | 0x02 | 0x10;  // CPU R/W + GPU R
    if (rt.map_direct_memory(&mapped, res.direct_size,
                                 protection, 0, res.direct,
                                 64 * 1024) != 0 || !mapped) {
        teardown_menu(rt, vo, &res);
        return menu_exit(14, "direct_memory_map");
    }
    void* addresses[kBufferCount];
    for (int i = 0; i < kBufferCount; ++i)
        addresses[i] =
            static_cast<uint8_t*>(mapped) + stride * i;
    OrbisVideoOutBufferAttribute attr{};
    vo.set_attribute(&attr, ORBIS_VIDEO_OUT_PIXEL_FORMAT_A8B8G8R8_SRGB,
                     ORBIS_VIDEO_OUT_TILING_MODE_LINEAR,
                     ORBIS_VIDEO_OUT_ASPECT_RATIO_16_9, width, height,
                     width);
    if (vo.register_buffers(handle, 0, addresses, kBufferCount,
                            &attr) != 0) {
        teardown_menu(rt, vo, &res);
        return menu_exit(15, "register_buffers");
    }
    res.buffers_registered = true;
    if (rt.create_equeue(&res.queue, "pne menu flips") != 0) {
        teardown_menu(rt, vo, &res);
        return menu_exit(16, "flip_event");
    }
    res.queue_created = true;
    if (vo.add_flip_event(res.queue, handle, nullptr) != 0) {
        teardown_menu(rt, vo, &res);
        return menu_exit(16, "flip_event");
    }
    res.flip_event_added = true;
    vo.set_flip_rate(handle, ORBIS_VIDEO_OUT_FLIP_60HZ);

    OrbisUserServiceInitializeParams params{};
    params.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
    (void)rt.user_service_initialize(&params);
    bool pad_ok = rt.pad_init() >= 0;
    res.pad = pad_ok ? open_pad(rt) : 0;

    RenderConfigStore store;
    load_store(&store);
    RenderMenuState menu{};
    // Tray app: Default + Per-game tabs (L1/R1), Minimal
    // White default panel (Deniz order 2026-12-13).
    if (!render_menu_open_tabs(&menu, &store)) {
        teardown_menu(rt, vo, &res);
        return menu_exit(17, "menu_open");
    }
    {
        // Theme proof line: reopening the app after saving a
        // theme logs the persisted value (5 = Minimal White,
        // the default; order in render_config_menu.h).
        char line[96];
        std::snprintf(line, sizeof(line), "menu theme=%u tabs=default/per-game per_game=%u\n",
                      static_cast<unsigned>(menu.pending.menu_theme),
                      static_cast<unsigned>(menu.per_game_count));
        menu_log(line);
    }
    // Last store known to be on disk. A failed file save
    // restores it AND the pre-confirm menu state (the model
    // already mutated both: saved=pending, submenu closed,
    // profile loaded), so the screen never shows values as
    // saved that are not on disk and confirm retries from
    // exactly where the user was. Closing is blocked while
    // unsaved -- but not forever: a second consecutive close
    // attempt discards explicitly (logged), so a permanently
    // unwritable config cannot trap the user in the app.
    RenderConfigStore persisted_store = store;
    bool unsaved = false;
    int unsaved_close_attempts = 0;

    const PneMenuButtons buttons{ORBIS_PAD_BUTTON_UP,
                                 ORBIS_PAD_BUTTON_DOWN,
                                 ORBIS_PAD_BUTTON_LEFT,
                                 ORBIS_PAD_BUTTON_RIGHT,
                                 ORBIS_PAD_BUTTON_CROSS,
                                 ORBIS_PAD_BUTTON_CIRCLE,
                                 ORBIS_PAD_BUTTON_L1,
                                 ORBIS_PAD_BUTTON_R1};
    PneMenuInput input{0};
    int64_t frame = 0;
    int flip_failures = 0;
    bool running = true;
    bool input_seeded = false;
    // APP loop, separate from the in-game overlay. A press
    // must be instant (Deniz 2026-12-14: 0.23 navigation
    // still very slow). The old loop per press: full
    // 1920x1080 backdrop byte-fill + whole-panel raster
    // with per-pixel blend divisions into WC direct
    // memory, then a blocking wait for the flip event
    // before sampling the pad again, on a fake clock that
    // stretched auto-repeat -- short taps during the
    // raster+wait were lost entirely. Now: poll every
    // 1 ms on a real monotonic clock, never block on
    // flip (triple buffer, events drained non-blocking),
    // and repaint only the changed row bands of the draw
    // buffer (render_app_menu_rasterize_dirty, byte-equal
    // to a full redraw; structural changes repaint fully
    // through the span-filled fast path). Idle = no draw,
    // no flip, just polling.
    bool dirty = true;
    // A rendered buffer whose flip was refused: resubmit
    // it as-is; a newer press redraws it in place
    // (coalesced) instead of queueing stale frames.
    bool flip_pending = false;
    int pending_buffer = -1;
    int next_buffer = 0;
    // What each buffer currently shows, so the dirty
    // raster can patch it to the current state.
    RenderMenuState buffer_state[kBufferCount];
    bool buffer_valid[kBufferCount] = {};
    const std::uint64_t counter_frequency =
        rt.get_process_time_counter &&
                rt.get_process_time_counter_frequency
            ? rt.get_process_time_counter_frequency()
            : 0;
    std::uint64_t fake_ms = 0;
    auto now_ms = [&]() -> std::uint64_t {
        if (counter_frequency > 0) {
            const std::uint64_t counter =
                rt.get_process_time_counter();
            return counter / counter_frequency * 1000 +
                   counter % counter_frequency * 1000 /
                       counter_frequency;
        }
        return fake_ms;
    };
    std::uint64_t last_pad_ms = now_ms();
    std::uint64_t next_pad_reopen_ms = 0;
    while (running) {
        // Drain flip events without blocking: the queue
        // must not fill up, but polling never waits on it.
        for (int i = 0; i < 8; ++i) {
            OrbisKernelEvent event{};
            int out = 0;
            OrbisKernelUseconds timeout_us = 1;
            if (rt.wait_equeue(res.queue, &event, 1, &out,
                               &timeout_us) != 0 ||
                out == 0)
                break;
        }
        const std::uint64_t now = now_ms();
        if (res.pad <= 0 && now >= next_pad_reopen_ms) {
            next_pad_reopen_ms = now + kPadReopenMs;
            if (!pad_ok) pad_ok = rt.pad_init() >= 0;
            if (pad_ok) res.pad = open_pad(rt);
        }
        OrbisPadData data{};
        const bool pad_read = res.pad > 0 &&
            rt.pad_read_state(res.pad, &data) == 0;
        if (res.pad > 0 && !pad_read) {
            // Stale handle (pad disconnected/re-paired):
            // close it before dropping, or the next open
            // returns ALREADY_OPENED -> the same dead handle
            // forever and the menu can never recover a pad.
            if (rt.pad_close) (void)rt.pad_close(res.pad);
            res.pad = 0;
            next_pad_reopen_ms = 0;
            pne_menu_input_seed(&input, 0);
            input_seeded = false;
        }
        const bool pad_connected = pad_read && data.connected;
        if (pad_connected) {
            last_pad_ms = now;
            if (!input_seeded) {
                // First sample after launch/reconnect: seed
                // held buttons so the Cross that launched
                // the app does not confirm a row by itself.
                pne_menu_input_seed(&input, data.buttons);
                input_seeded = true;
            }
            PneMenuAction action = pne_menu_input_sample_at(
                &input, &buttons, data.buttons, now);
            if (action != PNE_MENU_NONE) {
                dirty = true;
                const RenderMenuState menu_before = menu;
                RenderMenuVerdict verdict = render_menu_update(
                    &menu, &store,
                    static_cast<RenderMenuAction>(action));
                if (verdict.saved) {
                    if (save_store(store)) {
                        persisted_store = store;
                        unsaved = false;
                        unsaved_close_attempts = 0;
                    } else {
                        store = persisted_store;
                        menu = menu_before;
                        unsaved = true;
                        unsaved_close_attempts = 0;
                        menu_log("menu config unsaved; close blocked until a save lands or close is repeated to discard\n");
                    }
                }
                if (!verdict.open && unsaved) {
                    if (++unsaved_close_attempts >= 2) {
                        menu_log("menu config unsaved discarded by repeated close\n");
                        running = false;
                    } else {
                        menu.open = true;
                    }
                } else if (!verdict.open) {
                    running = false;
                }
            }
        } else {
            input_seeded = false;
            if (now - last_pad_ms > kNoPadTimeoutMs) {
                if (unsaved)
                    menu_log("menu config unsaved discarded by no-pad timeout\n");
                teardown_menu(rt, vo, &res);
                return menu_exit(18, "no_pad_timeout");
            }
        }
        if ((dirty || flip_pending) && running) {
            const int index =
                flip_pending ? pending_buffer : next_buffer;
            bool rendered = !dirty;
            if (dirty) {
                auto* pixels =
                    static_cast<uint8_t*>(addresses[index]);
                Rgba8Staging staging{pixels, width, height,
                                     width * 4};
                const std::uint32_t written =
                    buffer_valid[index]
                        ? render_app_menu_rasterize_dirty(
                              buffer_state[index], menu,
                              &staging)
                        : render_app_menu_rasterize(menu,
                                                    &staging);
                if (written == 0) {
                    // Nothing drawn: flipping would present
                    // a stale buffer as the new state. Fail
                    // bounded like a refused flip instead.
                    if (++flip_failures > 500) {
                        teardown_menu(rt, vo, &res);
                        return menu_exit(19, "rasterize_failed");
                    }
                } else {
                    rendered = true;
                    buffer_state[index] = menu;
                    buffer_valid[index] = true;
                }
            }
            if (rendered) {
                if (vo.submit_flip(handle, index,
                                   ORBIS_VIDEO_OUT_FLIP_VSYNC,
                                   frame) != 0) {
                    // Flip queue full: keep the rendered
                    // buffer pending and retry next poll;
                    // a screen that never flips is
                    // indistinguishable from a hang, so give
                    // up loudly after ~0.5 s of refusals.
                    flip_pending = true;
                    pending_buffer = index;
                    if (++flip_failures > 500) {
                        teardown_menu(rt, vo, &res);
                        return menu_exit(19, "submit_flip_failed");
                    }
                } else {
                    flip_pending = false;
                    pending_buffer = -1;
                    dirty = false;
                    flip_failures = 0;
                    ++frame;
                    next_buffer =
                        (index + 1) % kBufferCount;
                }
            }
        }
        sceKernelUsleep(1000);
        fake_ms += 1;
    }
    teardown_menu(rt, vo, &res);
    return menu_exit(0, "closed");
}
