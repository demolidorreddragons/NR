/* Keep operation-specific errno details in the persistent install log for remote diagnosis. */
#include <Common.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
/* Runtime installer: POSIX file-copy path with byte-accurate verification. */
/* Bridge transfer uses the same content-addressed filename as the PS4 destination. */
#include <fcntl.h>
#include <sys/types.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>
#include <orbis/libkernel.h>
#include "install_decision.h"
#include "fnv1a64.h"
#include "plugins_ini.h"
#include "title_launch.h"

/* Retry interrupted reads without advancing only one side of a byte comparison. */
static ssize_t read_retry(int fd, void* buffer, size_t capacity) {
    ssize_t n;
    do {
        n = read(fd, buffer, capacity);
    } while (n < 0 && errno == EINTR);
    return n;
}
/* Accumulate short reads so source and destination block sizes are comparable. */
static ssize_t read_block(int fd, void* buffer, size_t capacity) {
    size_t total = 0;
    while (total < capacity) {
        ssize_t n = read_retry(fd, (char*)buffer + total, capacity - total);
        if (n < 0) return -1;
        if (n == 0) break;
        total += (size_t)n;
    }
    return (ssize_t)total;
}


#define SOURCE_PRX "/app0/ps4_neural_engine.prx"
#define DEST_DIR "/data/GoldHEN/plugins"
#define DEST_PRX DEST_DIR "/ps4_neural_engine.prx"
#define DEST_TMP DEST_PRX ".pne-tmp"
#define DEST_BAK DEST_PRX ".pne-bak"
#define DEST_BAK_TMP DEST_BAK ".pne-tmp"
#define CONFIG "/data/GoldHEN/plugins.ini"
#define CONFIG_TMP CONFIG ".pne-tmp"
#define CONFIG_BAK CONFIG ".pne-bak"
#define CONFIG_BAK_TMP CONFIG_BAK ".pne-tmp"
#define STATUS "/data/GoldHEN/ps4_neural_engine_install.log"
/* Proof this exact bundled PRX was installed+registered:
   later launches open the menu only (install_decision.h). */
#define MARKER "/data/GoldHEN/ps4_neural_engine_pkg_installed.txt"
#define MARKER_TMP MARKER ".pne-tmp"
#define MAX_CONFIG 65536

static void notify(const char* message) {
    OrbisNotificationRequest request;
    memset(&request, 0, sizeof(request));
    request.type = NotificationRequest;
    request.useIconImageUri = 1;
    request.targetId = -1;
    strncpy(request.message, message, sizeof(request.message)-1);
    strncpy(request.iconUri, "cxml://psnotification/tex_icon_system", sizeof(request.iconUri)-1);
    sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);
}

static void write_status(const char* message) {
    /* Fresh file so the 0644 mode applies even if a previous log was
       created world-writable. */
    remove(STATUS);
    int fd = open(STATUS, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return;
    char line[512];
    int n = snprintf(line, sizeof(line),
                     "PS4 Neural Engine installer\n%s\n", message);
    if (n > 0) {
        size_t total = (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1;
        size_t offset = 0;
        while (offset < total) {
            ssize_t written = write(fd, line + offset, total - offset);
            if (written < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (written == 0) break;
            offset += (size_t)written;
        }
        fsync(fd);
    }
    close(fd);
}

/* FNV-1a 64 integrity fingerprint (installer/fnv1a64.h, shared
   with the menu and the plugin config proof). Not cryptographic:
   it detects torn/corrupted copies and identifies the backup;
   the byte-for-byte read-back comparison in copy_prx remains
   the strong check. */
static unsigned long long fnv_update(unsigned long long hash,
                                     const char* data, size_t length) {
    return pne_fnv1a64_update(hash, data, length);
}
static int hash_file(const char* path, unsigned long long* hash_out,
                     long long* bytes_out) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    char buffer[16384];
    unsigned long long hash = PNE_FNV1A64_OFFSET;
    long long total = 0;
    for (;;) {
        ssize_t n = read_retry(fd, buffer, sizeof(buffer));
        if (n < 0) {
            int saved_errno = errno;
            close(fd);
            errno = saved_errno;
            return 0;
        }
        if (n == 0) break;
        hash = fnv_update(hash, buffer, (size_t)n);
        total += n;
    }
    if (close(fd) != 0) return 0;
    *hash_out = hash;
    *bytes_out = total;
    return 1;
}
/* Copy src to a fresh 0644 tmp file, fsync, and verify by hash. */
static int copy_file_verified(const char* src, const char* tmp,
                              unsigned long long expected_hash,
                              long long expected_bytes) {
    int in = open(src, O_RDONLY);
    if (in < 0) return 0;
    remove(tmp);
    int out = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (out < 0) { close(in); return 0; }
    char buffer[16384];
    int ok = 1;
    for (;;) {
        ssize_t n = read_retry(in, buffer, sizeof(buffer));
        if (n == 0) break;
        if (n < 0) { ok = 0; break; }
        ssize_t offset = 0;
        while (offset < n) {
            ssize_t written = write(out, buffer + offset, (size_t)(n - offset));
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0) { ok = 0; break; }
            offset += written;
        }
        if (!ok) break;
    }
    if (ok && fsync(out) != 0) ok = 0;
    if (close(in) != 0) ok = 0;
    if (close(out) != 0) ok = 0;
    if (!ok) { remove(tmp); return 0; }
    unsigned long long hash = 0;
    long long bytes = 0;
    if (!hash_file(tmp, &hash, &bytes) || hash != expected_hash ||
        bytes != expected_bytes) {
        remove(tmp);
        return 0;
    }
    return 1;
}
static int make_executable_path(const char* path);

/* Preserve the currently installed PRX as DEST_BAK before it is
   replaced. Returns 1 when a backup exists or none was needed,
   0 (fail-closed) when an existing PRX could not be backed up. */
static int backup_existing_prx(int* had_backup, char* error,
                               size_t error_size) {
    *had_backup = 0;
    unsigned long long hash = 0;
    long long bytes = 0;
    if (!hash_file(DEST_PRX, &hash, &bytes)) {
        if (errno == ENOENT) return 1;
        snprintf(error, error_size,
                 "ERROR: cannot read existing PRX for backup (errno=%d); not replacing it.",
                 errno);
        return 0;
    }
    /* The backup copy is created 0644; a rollback renaming it
       over DEST_PRX would restore a non-executable PRX and
       GoldHEN would load 0 plugins. Make it 0755 first. */
    if (bytes <= 0 ||
        !copy_file_verified(DEST_PRX, DEST_BAK_TMP, hash, bytes) ||
        rename(DEST_BAK_TMP, DEST_BAK) != 0 ||
        !make_executable_path(DEST_BAK)) {
        int saved_errno = errno;
        remove(DEST_BAK_TMP);
        snprintf(error, error_size,
                 "ERROR: cannot back up existing PRX (errno=%d); not replacing it.",
                 saved_errno);
        return 0;
    }
    *had_backup = 1;
    return 1;
}


/* chmod/fchmod resolved at runtime: direct calls would add
   new eboot imports and trip the PKG 018 allowlist gate
   (tools/check_eboot_imports.py). Same bootstrap pattern as
   LoadExec/VideoOut. Failure is reported, never ignored:
   a silently non-executable PRX is the 0.20 Loaded-0 bug. */
typedef int (*PneChmodFn)(const char*, mode_t);
typedef int (*PneFchmodFn)(int, mode_t);
static void* resolve_libkernel_symbol(const char* name) {
    int32_t module = (int32_t)sceKernelLoadStartModule(
        "libkernel.sprx", 0, NULL, 0, NULL, NULL);
    if (module < 0)
        module = (int32_t)sceKernelLoadStartModule(
            "/system/common/lib/libkernel.sprx",
            0, NULL, 0, NULL, NULL);
    void* address = NULL;
    if (module >= 0 &&
        sceKernelDlsym(module, name, &address) == 0)
        return address;
    return NULL;
}
static int make_executable_fd(int fd) {
    PneFchmodFn fn =
        (PneFchmodFn)resolve_libkernel_symbol("fchmod");
    return fn && fn(fd, 0755) == 0;
}
static int make_executable_path(const char* path) {
    PneChmodFn fn =
        (PneChmodFn)resolve_libkernel_symbol("chmod");
    return fn && fn(path, 0755) == 0;
}

/* On success also returns the verified bundled-PRX fingerprint
   so the install marker records exactly what was copied, even
   if the pre-copy hash read failed transiently. */
static int copy_prx(char* error, size_t error_size,
                    unsigned long long* hash_out,
                    long long* bytes_out) {
    int in = open(SOURCE_PRX, O_RDONLY);
    if (in < 0) {
        snprintf(error, error_size, "ERROR: cannot open source PRX %s (errno=%d).", SOURCE_PRX, errno);
        return 0;
    }

    remove(DEST_TMP);
    int out = open(DEST_TMP, O_WRONLY | O_CREAT | O_EXCL, 0755);
    /* GoldHEN loads the plugin with VOP_ACCESS: a 0644 copy
       (no +x) fails 0x8002000d EACCES and Loaded 0 plugins
       (device 2026-12-13, PKG 0.20). The FTP-deployed PRX
       worked because FTP left it executable. Force 0755
       regardless of umask. */
    if (out < 0) {
        int saved_errno = errno;
        close(in);
        snprintf(error, error_size, "ERROR: cannot create temporary PRX in %s (errno=%d).", DEST_DIR, saved_errno);
        return 0;
    }
    if (!make_executable_fd(out)) {
        int saved_errno = errno;
        close(in);
        close(out);
        remove(DEST_TMP);
        snprintf(error, error_size, "ERROR: cannot make temporary PRX executable 0755 (errno=%d); not installing a PRX GoldHEN cannot load.", saved_errno);
        return 0;
    }

    char buffer[16384];
    long long source_bytes = 0;
    long long written_bytes = 0;
    unsigned long long source_hash = PNE_FNV1A64_OFFSET;
    int ok = 1;
    int saved_errno = 0;
    for (;;) {
        ssize_t n = read_retry(in, buffer, sizeof(buffer));
        if (n == 0) break;
        if (n < 0) {
            ok = 0;
            saved_errno = errno;
            break;
        }
        source_bytes += n;
        source_hash = fnv_update(source_hash, buffer, (size_t)n);
        ssize_t offset = 0;
        while (offset < n) {
            ssize_t written = write(out, buffer + offset, (size_t)(n - offset));
            if (written < 0) {
                if (errno == EINTR) continue;
                ok = 0;
                saved_errno = errno;
                break;
            }
            if (written == 0) {
                ok = 0;
                saved_errno = EIO;
                break;
            }
            offset += written;
            written_bytes += written;
        }
        if (!ok) break;
    }

    if (ok && fsync(out) != 0) {
        ok = 0;
        saved_errno = errno;
    }
    if (close(in) != 0 && ok) {
        ok = 0;
        saved_errno = errno;
    }
    if (close(out) != 0 && ok) {
        ok = 0;
        saved_errno = errno;
    }

    if (!ok) {
        remove(DEST_TMP);
        snprintf(error, error_size, "ERROR: PRX copy failed after reading %lld and writing %lld bytes (errno=%d).",
                 source_bytes, written_bytes, saved_errno);
        return 0;
    }
    if (source_bytes <= 0 || written_bytes != source_bytes) {
        remove(DEST_TMP);
        snprintf(error, error_size, "ERROR: PRX copy count mismatch (read=%lld written=%lld).",
                 source_bytes, written_bytes);
        return 0;
    }

    /* Do not trust st_size/fstat here: PS4's observed stat values do not match
       the byte stream. Verify the temporary file by reading and comparing it. */
    int verify_src = open(SOURCE_PRX, O_RDONLY);
    int verify_dst = open(DEST_TMP, O_RDONLY);
    if (verify_src < 0 || verify_dst < 0) {
        saved_errno = errno;
        if (verify_src >= 0) close(verify_src);
        if (verify_dst >= 0) close(verify_dst);
        remove(DEST_TMP);
        snprintf(error, error_size, "ERROR: cannot reopen PRX files for verification (errno=%d).", saved_errno);
        return 0;
    }

    char source_buffer[16384], destination_buffer[16384];
    long long verified_bytes = 0;
    unsigned long long verified_hash = PNE_FNV1A64_OFFSET;
    for (;;) {
        ssize_t a = read_block(verify_src, source_buffer, sizeof(source_buffer));
        if (a < 0) { ok = 0; saved_errno = errno; break; }
        ssize_t b = read_block(verify_dst, destination_buffer, sizeof(destination_buffer));
        if (b < 0) { ok = 0; saved_errno = errno; break; }
        if (a != b || (a > 0 && memcmp(source_buffer, destination_buffer, (size_t)a) != 0)) {
            ok = 0;
            saved_errno = EIO;
            break;
        }
        if (a == 0) break;
        verified_bytes += a;
        verified_hash = fnv_update(verified_hash, destination_buffer, (size_t)b);
    }
    close(verify_src);
    close(verify_dst);

    if (!ok || verified_bytes != source_bytes || verified_hash != source_hash) {
        remove(DEST_TMP);
        snprintf(error, error_size, "ERROR: PRX read-back verification failed (source=%lld verified=%lld errno=%d).",
                 source_bytes, verified_bytes, saved_errno);
        return 0;
    }
    int had_backup = 0;
    if (!backup_existing_prx(&had_backup, error, error_size)) {
        remove(DEST_TMP);
        return 0;
    }
    if (rename(DEST_TMP, DEST_PRX) != 0) {
        saved_errno = errno;
        remove(DEST_TMP);
        snprintf(error, error_size, "ERROR: cannot activate copied PRX (errno=%d).", saved_errno);
        return 0;
    }
    /* The renamed file must be exactly the verified copy; otherwise
       roll back to the backup instead of leaving a torn PRX active. */
    unsigned long long installed_hash = 0;
    long long installed_bytes = 0;
    if (!hash_file(DEST_PRX, &installed_hash, &installed_bytes) ||
        installed_hash != source_hash || installed_bytes != source_bytes) {
        saved_errno = errno;
        int rolled_back = had_backup
                              ? rename(DEST_BAK, DEST_PRX) == 0 &&
                                    make_executable_path(DEST_PRX)
                              : remove(DEST_PRX) == 0;
        snprintf(error, error_size,
                 "ERROR: installed PRX hash mismatch (errno=%d); %s.",
                 saved_errno,
                 rolled_back
                     ? (had_backup
                            ? "previous PRX restored from backup"
                            : "removed, no backup existed")
                     : "ROLLBACK FAILED, check plugins dir via FTP");
        return 0;
    }
    *hash_out = source_hash;
    *bytes_out = source_bytes;
    return 1;
}
static void trim_line(char* line) {
    size_t n = strlen(line);
    while (n && (line[n-1] == '\r' || line[n-1] == '\n' ||
                 isspace((unsigned char)line[n-1]))) line[--n] = 0;
    char* p = line;
    while (*p && isspace((unsigned char)*p)) p++;
    if (p != line) memmove(line, p, strlen(p) + 1);
}

/* Read plugins.ini fully. Returns 1 with the content (empty
   when absent), 0 fail-closed when unreadable or too large:
   a truncated read must never be rewritten over the real
   file, dropping registrations we could not see. */
static int read_config(char* input, size_t capacity, size_t* length,
                       int* existed, char* error, size_t error_size) {
    *length = 0;
    *existed = 0;
    FILE* in = fopen(CONFIG, "rb");
    if (!in) {
        if (errno == ENOENT) {
            input[0] = 0;
            return 1;
        }
        snprintf(error, error_size,
                 "ERROR: cannot read existing plugins.ini (errno=%d); preserving it and the installed PRX.",
                 errno);
        return 0;
    }
    *existed = 1;
    size_t n = fread(input, 1, capacity - 1, in);
    /* Exact-fit is not oversize: a file of exactly
       capacity-1 bytes fills the buffer without setting
       feof, so peek one byte before refusing it. Only a
       real extra byte (or a read error) is too large. */
    int bad = ferror(in);
    if (!bad && !feof(in) && fgetc(in) != EOF) bad = 1;
    if (!bad && ferror(in)) bad = 1;
    int saved_errno = errno;
    fclose(in);
    if (bad) {
        snprintf(error, error_size,
                 "ERROR: plugins.ini is too large or unreadable (errno=%d); preserving it and the installed PRX.",
                 saved_errno);
        return 0;
    }
    input[n] = 0;
    *length = n;
    return 1;
}

/* Read-only loader state: PRX registered under [default] AND
   show_load_notification=true under [settings]. */
static int loader_configured(void) {
    static char input[MAX_CONFIG];
    size_t length = 0;
    int existed = 0;
    char error[128];
    if (!read_config(input, sizeof(input), &length, &existed,
                     error, sizeof(error)))
        return 0;
    PnePluginsIniState state =
        pne_plugins_ini_inspect(input, length, DEST_PRX);
    return state.registered && state.notification;
}

/* Marker holds "<fnv-hex> <bytes>" of the bundled PRX that was
   installed; it matches only that exact PRX, so a newer PKG
   reinstalls while a newer FTP-deployed PRX is preserved.
   Trailing whitespace/CRLF (FTP edit) still matches; any other
   extra content does not. */
static int marker_matches(unsigned long long hash, long long bytes) {
    FILE* in = fopen(MARKER, "rb");
    if (!in) return 0;
    char text[64];
    size_t n = fread(text, 1, sizeof(text) - 1, in);
    /* Same exact-fit peek as read_config. */
    int bad = ferror(in);
    if (!bad && !feof(in) && fgetc(in) != EOF) bad = 1;
    if (!bad && ferror(in)) bad = 1;
    fclose(in);
    if (bad) return 0;
    text[n] = 0;
    trim_line(text);
    char want[64];
    snprintf(want, sizeof(want), "%016llx %lld", hash, bytes);
    return strcmp(text, want) == 0;
}

/* Returns 1 only when the marker is durably in place. A silent
   marker failure would make the next launch reinstall over a
   possibly newer deployed PRX, so the caller must surface it. */
static int write_marker(unsigned long long hash, long long bytes) {
    char text[64];
    int n = snprintf(text, sizeof(text), "%016llx %lld\n", hash, bytes);
    if (n <= 0) return 0;
    remove(MARKER_TMP);
    int fd = open(MARKER_TMP, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return 0;
    size_t offset = 0;
    int ok = 1;
    while (offset < (size_t)n) {
        ssize_t written = write(fd, text + offset, (size_t)n - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) { ok = 0; break; }
        offset += (size_t)written;
    }
    if (ok && fsync(fd) != 0) ok = 0;
    if (close(fd) != 0) ok = 0;
    if (!ok || rename(MARKER_TMP, MARKER) != 0) {
        remove(MARKER_TMP);
        return 0;
    }
    return marker_matches(hash, bytes);
}

/* Write planned plugins.ini content: verified backup of the
   previous file first, tmp+fsync+rename, then read-back byte
   comparison with rollback to the backup on any mismatch. */
static int write_config(const char* planned, size_t planned_len,
                        int existed, char* error, size_t error_size) {
    int had_backup = 0;
    if (existed) {
        unsigned long long hash = 0;
        long long bytes = 0;
        if (!hash_file(CONFIG, &hash, &bytes) ||
            !copy_file_verified(CONFIG, CONFIG_BAK_TMP, hash, bytes) ||
            rename(CONFIG_BAK_TMP, CONFIG_BAK) != 0) {
            int saved_errno = errno;
            remove(CONFIG_BAK_TMP);
            snprintf(error, error_size,
                     "ERROR: cannot back up plugins.ini (errno=%d); not replacing it.",
                     saved_errno);
            return 0;
        }
        had_backup = 1;
    }
    remove(CONFIG_TMP);
    int out = open(CONFIG_TMP, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (out < 0) {
        snprintf(error, error_size,
                 "ERROR: cannot create temporary plugins.ini (errno=%d).",
                 errno);
        return 0;
    }
    int ok = 1;
    size_t offset = 0;
    while (offset < planned_len) {
        ssize_t written =
            write(out, planned + offset, planned_len - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) { ok = 0; break; }
        offset += (size_t)written;
    }
    if (ok && fsync(out) != 0) ok = 0;
    if (close(out) != 0) ok = 0;
    if (!ok || rename(CONFIG_TMP, CONFIG) != 0) {
        int saved_errno = errno;
        remove(CONFIG_TMP);
        snprintf(error, error_size,
                 "ERROR: cannot save updated plugins.ini (errno=%d).",
                 saved_errno);
        return 0;
    }
    static char readback[MAX_CONFIG + 512];
    size_t length = 0;
    int now_existed = 0;
    char read_error[128];
    if (!read_config(readback, sizeof(readback), &length,
                     &now_existed, read_error, sizeof(read_error)) ||
        length != planned_len ||
        memcmp(readback, planned, planned_len) != 0) {
        int rolled_back = had_backup
                              ? rename(CONFIG_BAK, CONFIG) == 0
                              : remove(CONFIG) == 0;
        snprintf(error, error_size,
                 "ERROR: plugins.ini read-back mismatch; %s.",
                 rolled_back ? "previous plugins.ini restored"
                             : "ROLLBACK FAILED, check via FTP");
        return 0;
    }
    return 1;
}

/* Plan + write the plugins.ini guaranteeing the [default] PRX
   entry and [settings] show_load_notification=true. Planning
   is separate so the install path can preflight it BEFORE
   copying the PRX: an unreadable/oversize ini must not leave
   a downgraded PRX behind a failed registration. */
static int plan_config(char* planned, size_t capacity,
                       size_t* planned_len, int* existed,
                       int* changed, char* error, size_t error_size) {
    static char input[MAX_CONFIG];
    size_t length = 0;
    if (!read_config(input, sizeof(input), &length, existed,
                     error, error_size))
        return 0;
    size_t used = pne_plugins_ini_ensure(input, length, DEST_PRX,
                                         planned, capacity, changed);
    if (used == 0) {
        snprintf(error, error_size,
                 "ERROR: plugins.ini exceeds safe output size; preserving it and the installed PRX.");
        return 0;
    }
    *planned_len = used;
    return 1;
}

static int configure_loader(char* error, size_t error_size) {
    static char planned[MAX_CONFIG + 512];
    size_t planned_len = 0;
    int existed = 0, changed = 0;
    if (!plan_config(planned, sizeof(planned), &planned_len,
                     &existed, &changed, error, error_size))
        return 0;
    if (!changed) return 1;
    return write_config(planned, planned_len, existed, error,
                        error_size);
}

/* Config menu screen (installer/menu_app.cpp). */
extern int pne_menu_app_run(void);

/* Append the menu exit code to the install log so a menu
   failure is never hidden behind the install line above it. */
static int run_menu(void) {
    int menu_code = pne_menu_app_run();
    char menu_line[128];
    snprintf(menu_line, sizeof(menu_line),
             "menu exit code=%d (detail: "
             "/data/GoldHEN/ps4_neural_engine_menu.log)",
             menu_code);
    int fd = open(STATUS, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        size_t length = strlen(menu_line);
        size_t offset = 0;
        while (offset < length) {
            ssize_t written = write(fd, menu_line + offset,
                                    length - offset);
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0) break;
            offset += (size_t)written;
        }
        if (offset == length) (void)write(fd, "\n", 1);
        fsync(fd);
        close(fd);
    }
    return menu_code;
}

/* Clean app exit (PKG 019 Exit crash, klog run 49156006239):
   returning from main reaches musl _exit, which Orbis
   rejects with SIGSYS (signal 12, ExceptionCode 12,
   reason 0xc, rip in libkernel_sys) and a coredump -- the
   menu closed, then the app crashed instead of exiting.
   Titles leave through sceSystemServiceLoadExec("exit")
   and wait for the system to close the process. Resolved
   at runtime (VideoOut bootstrap pattern) so the eboot
   gains no new direct import. Never returns: if the call
   cannot be made, wait to be closed from the system UI
   rather than fall through to the crashing _exit. */
static int exit_app(int code) {
    char line[128];
    snprintf(line, sizeof(line),
             "app exit code=%d via LoadExec exit", code);
    int fd = open(STATUS, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        size_t length = strlen(line);
        size_t offset = 0;
        while (offset < length) {
            ssize_t written = write(fd, line + offset,
                                    length - offset);
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0) break;
            offset += (size_t)written;
        }
        if (offset == length) (void)write(fd, "\n", 1);
        fsync(fd);
        close(fd);
    }
    typedef int (*LoadExecFn)(const char*, const char* const*);
    LoadExecFn load_exec = NULL;
    int32_t module = (int32_t)sceKernelLoadStartModule(
        "libSceSystemService.sprx", 0, NULL, 0, NULL, NULL);
    if (module < 0)
        module = (int32_t)sceKernelLoadStartModule(
            "/system/common/lib/libSceSystemService.sprx",
            0, NULL, 0, NULL, NULL);
    void* address = NULL;
    if (module >= 0 &&
        sceKernelDlsym(module, "sceSystemServiceLoadExec",
                       &address) == 0 && address)
        load_exec = (LoadExecFn)address;
    if (load_exec) (void)load_exec("exit", NULL);
    for (;;) sceKernelUsleep(1000000);
    return code; /* unreachable */
}

/* Automation launch (docs/AUTOMATION_PIPELINE.md): if a valid
   request file exists, consume it and launch that title through
   the system launcher, resolved at runtime (no new direct import,
   eboot allowlist intact). Returns 1 only when the system accepted
   the launch; any failure logs and falls through to the menu.
   Not device-proven yet: sandboxed app may be refused by LNC IPC;
   the log line carries the exact rc for that first proof. */
static int try_automation_launch(void) {
    int fd = open(PNE_LAUNCH_REQUEST_PATH, O_RDONLY);
    if (fd < 0) return 0;
    char buf[64] = {0};
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    unlink(PNE_LAUNCH_REQUEST_PATH); /* consume: never loop */
    char title[10];
    if (n <= 0 || !pne_launch_request_parse(buf, title)) {
        write_status("launch request ignored: invalid token/title");
        return 0;
    }
    int32_t user_id = -1;
    int32_t umod = (int32_t)sceKernelLoadStartModule(
        "libSceUserService.sprx", 0, NULL, 0, NULL, NULL);
    void *addr = NULL;
    if (umod >= 0 && sceKernelDlsym(umod,
            "sceUserServiceGetForegroundUser", &addr) == 0 && addr) {
        int32_t (*get_user)(int32_t *) = (int32_t (*)(int32_t *))addr;
        int32_t u = -1;
        if (get_user(&u) == 0 && u >= 0) user_id = u;
    }
    int32_t mod = (int32_t)sceKernelLoadStartModule(
        "libSceSystemService.sprx", 0, NULL, 0, NULL, NULL);
    if (mod < 0) mod = (int32_t)sceKernelLoadStartModule(
        "/system/common/lib/libSceSystemService.sprx",
        0, NULL, 0, NULL, NULL);
    typedef int32_t (*LaunchFn)(const char *, const char *const *,
                                PneLncAppParam *);
    LaunchFn launch = NULL; const char *via = "none";
    addr = NULL;
    if (mod >= 0 && sceKernelDlsym(mod, "sceSystemServiceLaunchApp",
                                   &addr) == 0 && addr) {
        launch = (LaunchFn)addr; via = "sceSystemServiceLaunchApp";
    } else if (mod >= 0 && sceKernelDlsym(mod, "sceLncUtilLaunchApp",
                                          &addr) == 0 && addr) {
        launch = (LaunchFn)addr; via = "sceLncUtilLaunchApp";
    }
    if (!launch) {
        write_status("launch failed: launcher symbol unresolved");
        return 0;
    }
    PneLncAppParam param; pne_lnc_param_init(&param, user_id);
    const char *argv[] = {NULL};
    int32_t rc = launch(title, argv, &param);
    char line[160];
    snprintf(line, sizeof(line),
             "launch title=%s via=%s user=%d rc=%d (0x%08x)",
             title, via, user_id, rc, (uint32_t)rc);
    write_status(line);
    return rc >= 0;
}

int main(void) {
    char error[256];
    if (mkdir("/data/GoldHEN", 0755) != 0 && errno != EEXIST) {
        snprintf(error, sizeof(error), "ERROR: cannot create /data/GoldHEN (errno=%d).", errno);
        write_status(error);
        notify("PNE: falha ao preparar pasta GoldHEN. Veja install.log via FTP.");
        sceKernelUsleep(3000000);
        return exit_app(1);
    }
    if (mkdir(DEST_DIR, 0755) != 0 && errno != EEXIST) {
        snprintf(error, sizeof(error), "ERROR: cannot create plugin directory (errno=%d).", errno);
        write_status(error);
        notify("PNE: falha ao criar pasta de plugins. Veja install.log via FTP.");
        sceKernelUsleep(3000000);
        return exit_app(1);
    }

    if (try_automation_launch()) return exit_app(0);
    /* Menu first: after this PKG installed once, opening the
       app is only the configuration menu -- it must not copy
       the bundled PRX over a newer deployed one, nor block the
       menu on an install step. Presence of the installed PRX
       is an existence check, not a hash: an unreadable-but-
       present PRX must never be treated as missing and
       overwritten. */
    unsigned long long source_hash = 0;
    long long source_bytes = 0;
    int source_ok = hash_file(SOURCE_PRX, &source_hash, &source_bytes) &&
                    source_bytes > 0;
    struct stat dest_stat;
    int dest_stat_ok = stat(DEST_PRX, &dest_stat) == 0;
    /* Only ENOENT proves absence: an unstatable PRX counts as
       present so a matching marker keeps menu-only instead of
       reinstalling over a copy we could not inspect. */
    int dest_present = dest_stat_ok
                           ? S_ISREG(dest_stat.st_mode)
                           : errno != ENOENT;
    /* Repair a previously installed PRX that lacks +x (the
       0644 copy above): without it GoldHEN reports
       VOP_ACCESS 0x8002000d and loads 0 plugins. If the
       repair fails, reinstall instead of menu-only over a
       PRX GoldHEN still cannot load. */
    int exec_repair_failed =
        dest_stat_ok && dest_present &&
        (dest_stat.st_mode & 0111) == 0 &&
        !make_executable_path(DEST_PRX);
    PneInstallDecision decision = PNE_INSTALL_THEN_MENU;
    if (source_ok)
        decision = pne_install_decision(
            marker_matches(source_hash, source_bytes), dest_present,
            loader_configured());
    if (exec_repair_failed) decision = PNE_INSTALL_THEN_MENU;
    if (decision == PNE_MENU_ONLY_ALREADY_INSTALLED) {
        write_status("OK: menu only; this PKG PRX was already installed "
                     "and registered, installed PRX left untouched.");
        return exit_app(run_menu() == 0 ? 0 : 4);
    }
    if (decision == PNE_CONFIGURE_ONLY) {
        /* Only plugins.ini is incomplete: repair it without
           touching the installed (possibly newer) PRX. */
        int install_code = 0;
        if (!configure_loader(error, sizeof(error))) {
            write_status(error);
            notify("PNE: plugins.ini nao atualizado; menu aberto. Veja install.log.");
            install_code = 3;
        } else {
            write_status("OK: configure only; plugins.ini repaired "
                         "([default] entry + show_load_notification), "
                         "installed PRX left untouched.");
        }
        int menu_code = run_menu();
        if (menu_code != 0 && install_code == 0) return exit_app(4);
        return exit_app(install_code);
    }

    /* Preflight plugins.ini before copying: an unreadable or
       oversize ini fails here, with the installed PRX intact,
       instead of after a downgrade copy. */
    static char planned[MAX_CONFIG + 512];
    size_t planned_len = 0;
    int ini_existed = 0, ini_changed = 0;
    int install_code = 0;
    unsigned long long copied_hash = 0;
    long long copied_bytes = 0;
    if (!plan_config(planned, sizeof(planned), &planned_len,
                     &ini_existed, &ini_changed, error, sizeof(error))) {
        write_status(error);
        notify("PNE: plugins.ini ilegivel; PRX nao tocado, menu aberto. Veja install.log.");
        install_code = 3;
    } else if (!copy_prx(error, sizeof(error), &copied_hash,
                         &copied_bytes)) {
        write_status(error);
        notify("PNE: falha ao copiar PRX; menu aberto mesmo assim. Veja install.log.");
        install_code = 2;
    } else if (ini_changed &&
               !write_config(planned, planned_len, ini_existed,
                             error, sizeof(error))) {
        write_status(error);
        notify("PNE: PRX copiado, plugins.ini nao atualizado; menu aberto. Veja install.log.");
        install_code = 3;
    } else if (!write_marker(copied_hash, copied_bytes)) {
        write_status("ERROR: PRX installed and registered but the "
                     "install marker could not be written; next "
                     "launch will reinstall. Check /data/GoldHEN "
                     "via FTP.");
        notify("PNE instalado, marcador falhou; menu aberto. Veja install.log.");
        install_code = 5;
    } else {
        write_status("OK: PRX copied, byte/hash-verified and previous PRX kept as .pne-bak; plugins.ini guarantees [default] entry and show_load_notification=true (previous ini kept as .pne-bak). Restart GoldHEN or reboot to load.");
    }
    /* The config menu is independent of the install outcome:
       it opens even when the copy/registration failed, and the
       install failure stays in the log + exit code. */
    int menu_code = run_menu();
    if (menu_code != 0 && install_code == 0) {
        notify("PNE instalado. Menu indisponivel; reinicie o GoldHEN/PS4.");
        sceKernelUsleep(3000000);
        return exit_app(4);
    }
    return exit_app(install_code);
}
