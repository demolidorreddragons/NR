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
// ~30 s at the 60 Hz flip cadence with no connected pad: exit instead
// of running forever on a screen nobody can dismiss.
constexpr int kMaxFramesWithoutPad = 1800;
constexpr int kBufferCount = 2;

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

}  // namespace

extern "C" int pne_menu_app_run(void) {
    menu_log("menu entered DLSZIKA experimental 0.22 "
             "(PKG 022, APP_VER 01.17)\n");
    RuntimeFns rt{};
    if (!resolve_runtime(&rt))
        return menu_exit(9, "runtime_resolve");
    VideoOutFns vo{};
    if (!resolve_video_out(&vo))
        return menu_exit(10, "videoout_resolve");

    int32_t handle = vo.open(0, ORBIS_VIDEO_OUT_BUS_MAIN, 0, nullptr);
    if (handle < 0) return menu_exit(11, "videoout_open");
    OrbisVideoOutResolutionStatus status{};
    if (vo.get_resolution(handle, &status) != 0) {
        vo.close(handle);
        return menu_exit(12, "videoout_resolution");
    }
    // ResolutionStatus carries full (status.width/height,
    // 3840x2160 on a Pro in supersampling/4K) and pane
    // (paneWidth/paneHeight, the 1920x1080 surface a normal
    // app registers). The old code registered a full-sized
    // buffer: VideoOut then presented it anisotropically --
    // device photo 2026-12-13 showed the panel stretched
    // across ~87% of the screen instead of its designed
    // third, glyphs wide, Carbon Pro washed out. Register
    // the pane size; fall back to full only when the pane
    // fields are absent/implausible.
    const bool pane_ok =
        status.paneWidth >= 640 && status.paneWidth <= 7680 &&
        status.paneHeight >= 480 && status.paneHeight <= 4320;
    const uint32_t width =
        pane_ok ? status.paneWidth : status.width;
    const uint32_t height =
        pane_ok ? status.paneHeight : status.height;
    // Fail closed on an implausible resolution instead of
    // allocating/registering buffers for a guessed geometry.
    if (width < 640 || width > 7680 || height < 480 ||
        height > 4320) {
        vo.close(handle);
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

    off_t direct = -1;
    if (rt.allocate_direct_memory(
            0, static_cast<off_t>(rt.get_direct_memory_size()),
            stride * kBufferCount, 64 * 1024, 3 /* WC_GARLIC */,
            &direct) != 0) {
        vo.close(handle);
        return menu_exit(13, "direct_memory_alloc");
    }
    void* mapped = nullptr;
    const int protection = 0x01 | 0x02 | 0x10;  // CPU R/W + GPU R
    if (rt.map_direct_memory(&mapped, stride * kBufferCount,
                                 protection, 0, direct,
                                 64 * 1024) != 0) {
        vo.close(handle);
        return menu_exit(14, "direct_memory_map");
    }
    void* addresses[kBufferCount] = {
        mapped,
        static_cast<uint8_t*>(mapped) + stride};
    OrbisVideoOutBufferAttribute attr{};
    vo.set_attribute(&attr, ORBIS_VIDEO_OUT_PIXEL_FORMAT_A8B8G8R8_SRGB,
                     ORBIS_VIDEO_OUT_TILING_MODE_LINEAR,
                     ORBIS_VIDEO_OUT_ASPECT_RATIO_16_9, width, height,
                     width);
    if (vo.register_buffers(handle, 0, addresses, kBufferCount,
                            &attr) < 0) {
        vo.close(handle);
        return menu_exit(15, "register_buffers");
    }
    OrbisKernelEqueue queue = 0;
    if (rt.create_equeue(&queue, "pne menu flips") != 0 ||
        vo.add_flip_event(queue, handle, nullptr) != 0) {
        vo.unregister_buffers(handle, 0);
        if (queue) (void)rt.delete_equeue(queue);
        vo.close(handle);
        return menu_exit(16, "flip_event");
    }
    vo.set_flip_rate(handle, ORBIS_VIDEO_OUT_FLIP_60HZ);

    OrbisUserServiceInitializeParams params{};
    params.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
    (void)rt.user_service_initialize(&params);
    const bool pad_ok = rt.pad_init() >= 0;
    int pad = pad_ok ? open_pad(rt) : 0;

    RenderConfigStore store;
    load_store(&store);
    RenderMenuState menu{};
    // Tray app: Default + Per-game tabs (L1/R1), same
    // Carbon Pro panel the in-game menu draws.
    if (!render_menu_open_tabs(&menu, &store)) {
        vo.unregister_buffers(handle, 0);
        (void)rt.delete_equeue(queue);
        vo.close(handle);
        return menu_exit(17, "menu_open");
    }
    {
        // Theme proof line: reopening the app after saving a
        // theme logs the persisted value (3 = Carbon Pro,
        // the default; order in render_config_menu.h).
        char line[96];
        std::snprintf(line, sizeof(line), "menu theme=%u tabs=default/per-game per_game=%u\n",
                      static_cast<unsigned>(menu.pending.menu_theme),
                      static_cast<unsigned>(menu.per_game_count));
        menu_log(line);
    }
    // Last store known to be on disk. A failed file save
    // restores it (the model already mutated `store`) and
    // blocks closing until a save actually lands, so the
    // user can never leave believing an unsaved config
    // persisted.
    RenderConfigStore persisted_store = store;
    bool unsaved = false;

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
    int frames_without_pad = 0;
    int flip_failures = 0;
    bool running = true;
    while (running) {
        if (pad <= 0 && pad_ok) pad = open_pad(rt);
        OrbisPadData data{};
        const bool pad_read = pad > 0 &&
            rt.pad_read_state(pad, &data) == 0;
        if (pad > 0 && !pad_read) {
            // Stale handle (pad disconnected/re-paired): drop
            // it so the next frame reopens instead of reading
            // a dead handle until the no-pad timeout.
            pad = 0;
            input.previous = 0;
        }
        const bool pad_connected = pad_read && data.connected;
        if (pad_connected) {
            frames_without_pad = 0;
            PneMenuAction action = pne_menu_input_sample(
                &input, &buttons, data.buttons);
            if (action != PNE_MENU_NONE) {
                RenderMenuVerdict verdict = render_menu_update(
                    &menu, &store,
                    static_cast<RenderMenuAction>(action));
                if (verdict.saved) {
                    if (save_store(store)) {
                        persisted_store = store;
                        unsaved = false;
                    } else {
                        store = persisted_store;
                        unsaved = true;
                        menu_log("menu config unsaved; close blocked until a save lands\n");
                    }
                }
                if (!verdict.open && !unsaved) {
                    running = false;
                } else if (!verdict.open && unsaved) {
                    // Back/close after a failed save: reopen
                    // instead of discarding into a false
                    // "saved" state; confirm retries the save.
                    menu.open = true;
                }
            }
        } else if (++frames_without_pad > kMaxFramesWithoutPad) {
            vo.unregister_buffers(handle, 0);
            (void)rt.delete_equeue(queue);
            vo.close(handle);
            return menu_exit(18, "no_pad_timeout");
        }
        const int index = static_cast<int>(frame % kBufferCount);
        auto* pixels = static_cast<uint8_t*>(addresses[index]);
        // Opaque background fill. The old memset(0x10) set
        // alpha=16, so the shell/previous frame bled through
        // and washed the Carbon Pro panel out on device.
        // A8B8G8R8 packs R in the low byte: 0xFF0E0A08 is
        // RGB(8,10,14) with alpha 255. Slight vertical
        // gradient so the card sits on a backdrop, not a void.
        {
            auto* px32 = reinterpret_cast<uint32_t*>(pixels);
            for (uint32_t y = 0; y < height; ++y) {
                const uint32_t lift = y * 10 / height;
                const uint32_t bg =
                    0xff000000u | ((14 + lift) << 16) |
                    ((10 + lift) << 8) | (8 + lift);
                for (uint32_t x = 0; x < width; ++x)
                    px32[static_cast<std::size_t>(y) * width +
                         x] = bg;
            }
        }
        (void)buffer_size;
        Rgba8Staging staging{pixels, width, height, width * 4};
        (void)render_menu_rasterize(menu, &staging);
        if (vo.submit_flip(handle, index,
                           ORBIS_VIDEO_OUT_FLIP_VSYNC, frame) != 0) {
            // A screen that never flips is indistinguishable
            // from a hang; give up loudly after ~2 s of
            // consecutive failures instead of looping forever.
            if (++flip_failures > 120) {
                vo.unregister_buffers(handle, 0);
                (void)rt.delete_equeue(queue);
                vo.close(handle);
                return menu_exit(19, "submit_flip_failed");
            }
        } else {
            flip_failures = 0;
        }
        ++frame;
        // Pace on the flip event (bounded 50 ms) instead of a
        // fixed sleep: the next buffer is only redrawn after
        // the display consumed the previous flip, so input
        // latency and tearing do not depend on sleep drift.
        OrbisKernelEvent event{};
        int out = 0;
        OrbisKernelUseconds timeout_us = 50000;
        if (rt.wait_equeue(queue, &event, 1, &out,
                                &timeout_us) != 0 || out < 1)
            sceKernelUsleep(1000);
    }
    vo.unregister_buffers(handle, 0);
    (void)rt.delete_equeue(queue);
    vo.close(handle);
    if (pad > 0 && rt.pad_close) (void)rt.pad_close(pad);
    if (rt.release_direct_memory)
        (void)rt.release_direct_memory(direct,
                                       stride * kBufferCount);
    return menu_exit(0, "closed");
}
