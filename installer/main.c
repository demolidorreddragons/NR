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

/* FNV-1a 64 integrity fingerprint. Not cryptographic: it detects
   torn/corrupted copies and identifies the backup; the byte-for-byte
   read-back comparison in copy_prx remains the strong check. */
#define FNV_OFFSET 1469598103934665603ULL
#define FNV_PRIME 1099511628211ULL
static unsigned long long fnv_update(unsigned long long hash,
                                     const char* data, size_t length) {
    for (size_t i = 0; i < length; ++i) {
        hash ^= (unsigned char)data[i];
        hash *= FNV_PRIME;
    }
    return hash;
}
static int hash_file(const char* path, unsigned long long* hash_out,
                     long long* bytes_out) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    char buffer[16384];
    unsigned long long hash = FNV_OFFSET;
    long long total = 0;
    for (;;) {
        ssize_t n = read_retry(fd, buffer, sizeof(buffer));
        if (n < 0) { close(fd); return 0; }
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
    if (bytes <= 0 ||
        !copy_file_verified(DEST_PRX, DEST_BAK_TMP, hash, bytes) ||
        rename(DEST_BAK_TMP, DEST_BAK) != 0) {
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

static int copy_prx(char* error, size_t error_size) {
    int in = open(SOURCE_PRX, O_RDONLY);
    if (in < 0) {
        snprintf(error, error_size, "ERROR: cannot open source PRX %s (errno=%d).", SOURCE_PRX, errno);
        return 0;
    }

    remove(DEST_TMP);
    int out = open(DEST_TMP, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (out < 0) {
        int saved_errno = errno;
        close(in);
        snprintf(error, error_size, "ERROR: cannot create temporary PRX in %s (errno=%d).", DEST_DIR, saved_errno);
        return 0;
    }

    char buffer[16384];
    long long source_bytes = 0;
    long long written_bytes = 0;
    unsigned long long source_hash = FNV_OFFSET;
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
    unsigned long long verified_hash = FNV_OFFSET;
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
        if (had_backup) rename(DEST_BAK, DEST_PRX);
        else remove(DEST_PRX);
        snprintf(error, error_size,
                 "ERROR: installed PRX hash mismatch (errno=%d); %s.",
                 saved_errno,
                 had_backup ? "previous PRX restored from backup"
                            : "removed, no backup existed");
        return 0;
    }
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

/* Read-only: is DEST_PRX already registered under [default]? */
static int loader_registered(void) {
    char input[MAX_CONFIG];
    FILE* in = fopen(CONFIG, "rb");
    if (!in) return 0;
    size_t length = fread(input, 1, sizeof(input)-1, in);
    int bad = ferror(in) || !feof(in);
    fclose(in);
    if (bad) return 0;
    input[length] = 0;
    int in_default = 0, found = 0;
    size_t pos = 0;
    while (pos < length) {
        size_t start = pos;
        while (pos < length && input[pos] != '\n') pos++;
        if (pos < length) pos++;
        char line[512];
        size_t line_len = pos - start;
        size_t copy_len = line_len < sizeof(line)-1 ? line_len : sizeof(line)-1;
        memcpy(line, input + start, copy_len);
        line[copy_len] = 0;
        trim_line(line);
        if (line[0] == '[') in_default = strcmp(line, "[default]") == 0;
        if (in_default && strcmp(line, DEST_PRX) == 0) found = 1;
    }
    return found;
}

/* Marker holds "<fnv-hex> <bytes>" of the bundled PRX that was
   installed; it matches only that exact PRX, so a newer PKG
   reinstalls while a newer FTP-deployed PRX is preserved. */
static int marker_matches(unsigned long long hash, long long bytes) {
    FILE* in = fopen(MARKER, "rb");
    if (!in) return 0;
    char text[64];
    size_t n = fread(text, 1, sizeof(text)-1, in);
    fclose(in);
    text[n] = 0;
    char want[64];
    snprintf(want, sizeof(want), "%016llx %lld\n", hash, bytes);
    return strcmp(text, want) == 0;
}

static void write_marker(unsigned long long hash, long long bytes) {
    char text[64];
    int n = snprintf(text, sizeof(text), "%016llx %lld\n", hash, bytes);
    if (n <= 0) return;
    remove(MARKER_TMP);
    int fd = open(MARKER_TMP, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return;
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
    if (!ok || rename(MARKER_TMP, MARKER) != 0) remove(MARKER_TMP);
}

static int configure_loader(char* error, size_t error_size) {
    char input[MAX_CONFIG];
    char output[MAX_CONFIG + 256];
    size_t length = 0, used = 0;
    FILE* in = fopen(CONFIG, "rb");
    if (in) {
        length = fread(input, 1, sizeof(input)-1, in);
        if (ferror(in) || !feof(in)) {
            fclose(in);
            snprintf(error, error_size, "ERROR: plugins.ini is too large or unreadable.");
            return 0;
        }
        fclose(in);
    } else if (errno != ENOENT) {
        snprintf(error, error_size, "ERROR: cannot read existing plugins.ini (errno=%d); preserving it.", errno);
        return 0;
    }
    input[length] = 0;

    int in_default = 0, found_default = 0, found_entry = 0;
    size_t pos = 0;
    while (pos < length) {
        size_t start = pos;
        while (pos < length && input[pos] != '\n') pos++;
        if (pos < length) pos++;
        size_t line_len = pos - start;
        char line[512];
        size_t copy_len = line_len < sizeof(line)-1 ? line_len : sizeof(line)-1;
        memcpy(line, input + start, copy_len);
        line[copy_len] = 0;
        trim_line(line);
        if (line[0] == '[') {
            in_default = strcmp(line, "[default]") == 0;
            if (in_default) found_default = 1;
        }
        if (in_default && strcmp(line, DEST_PRX) == 0) found_entry = 1;
    }
    if (found_entry) return 1;

    in_default = 0;
    pos = 0;
    while (pos < length) {
        size_t start = pos;
        while (pos < length && input[pos] != '\n') pos++;
        if (pos < length) pos++;
        size_t line_len = pos - start;
        char line[512];
        size_t copy_len = line_len < sizeof(line)-1 ? line_len : sizeof(line)-1;
        memcpy(line, input + start, copy_len);
        line[copy_len] = 0;
        trim_line(line);

        if (line[0] == '[') in_default = strcmp(line, "[default]") == 0;
        if (used + line_len + 1 >= sizeof(output)) {
            snprintf(error, error_size, "ERROR: plugins.ini exceeds safe output size.");
            return 0;
        }
        memcpy(output + used, input + start, line_len);
        used += line_len;

        if (in_default && strcmp(line, "[default]") == 0) {
            if (used && output[used-1] != '\n') output[used++] = '\n';
            int n = snprintf(output + used, sizeof(output)-used, "%s\n", DEST_PRX);
            if (n < 0 || (size_t)n >= sizeof(output)-used) {
                snprintf(error, error_size, "ERROR: no room to add Neural Engine to plugins.ini.");
                return 0;
            }
            used += (size_t)n;
        }
    }

    if (!found_default) {
        if (used && output[used-1] != '\n') output[used++] = '\n';
        const char* suffix = "\n[default]\n" DEST_PRX "\n";
        size_t n = strlen(suffix);
        if (used + n >= sizeof(output)) {
            snprintf(error, error_size, "ERROR: no room to create [default] in plugins.ini.");
            return 0;
        }
        memcpy(output + used, suffix, n);
        used += n;
    }

    remove(CONFIG_TMP);
    int out = open(CONFIG_TMP, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (out < 0) {
        snprintf(error, error_size, "ERROR: cannot create temporary plugins.ini (errno=%d).", errno);
        return 0;
    }
    int ok = 1;
    size_t offset = 0;
    while (offset < used) {
        ssize_t written = write(out, output + offset, used - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) { ok = 0; break; }
        offset += (size_t)written;
    }
    if (ok && fsync(out) != 0) ok = 0;
    if (close(out) != 0) ok = 0;
    if (!ok || rename(CONFIG_TMP, CONFIG) != 0) {
        int saved_errno = errno;
        remove(CONFIG_TMP);
        snprintf(error, error_size, "ERROR: cannot save updated plugins.ini (errno=%d).", saved_errno);
        return 0;
    }
    return 1;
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
    int fd = open(STATUS, O_WRONLY | O_APPEND);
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

int main(void) {
    char error[256];
    if (mkdir("/data/GoldHEN", 0755) != 0 && errno != EEXIST) {
        snprintf(error, sizeof(error), "ERROR: cannot create /data/GoldHEN (errno=%d).", errno);
        write_status(error);
        notify("PNE: falha ao preparar pasta GoldHEN. Veja install.log via FTP.");
        sceKernelUsleep(3000000);
        return 1;
    }
    if (mkdir(DEST_DIR, 0755) != 0 && errno != EEXIST) {
        snprintf(error, sizeof(error), "ERROR: cannot create plugin directory (errno=%d).", errno);
        write_status(error);
        notify("PNE: falha ao criar pasta de plugins. Veja install.log via FTP.");
        sceKernelUsleep(3000000);
        return 1;
    }

    /* Menu first: after this PKG installed once, opening the
       app is only the configuration menu -- it must not copy
       the bundled PRX over a newer deployed one, nor block the
       menu on an install step. */
    unsigned long long source_hash = 0, dest_hash = 0;
    long long source_bytes = 0, dest_bytes = 0;
    int source_ok = hash_file(SOURCE_PRX, &source_hash, &source_bytes) &&
                    source_bytes > 0;
    int dest_present = hash_file(DEST_PRX, &dest_hash, &dest_bytes) &&
                       dest_bytes > 0;
    if (source_ok &&
        pne_install_decision(marker_matches(source_hash, source_bytes),
                             dest_present, loader_registered()) ==
            PNE_MENU_ONLY_ALREADY_INSTALLED) {
        write_status("OK: menu only; this PKG PRX was already installed "
                     "and registered, installed PRX left untouched.");
        return run_menu() == 0 ? 0 : 4;
    }

    int install_code = 0;
    if (!copy_prx(error, sizeof(error))) {
        write_status(error);
        notify("PNE: falha ao copiar PRX; menu aberto mesmo assim. Veja install.log.");
        install_code = 2;
    } else if (!configure_loader(error, sizeof(error))) {
        write_status(error);
        notify("PNE: PRX copiado, plugins.ini nao atualizado; menu aberto. Veja install.log.");
        install_code = 3;
    } else {
        if (source_ok) write_marker(source_hash, source_bytes);
        write_status("OK: PRX copied, byte/hash-verified and previous PRX kept as .pne-bak; plugins.ini was updated without replacing existing entries. Restart GoldHEN or reboot to load.");
    }
    /* The config menu is independent of the install outcome:
       it opens even when the copy/registration failed, and the
       install failure stays in the log + exit code. */
    int menu_code = run_menu();
    if (menu_code != 0 && install_code == 0) {
        notify("PNE instalado. Menu indisponivel; reinicie o GoldHEN/PS4.");
        sceKernelUsleep(3000000);
        return 4;
    }
    return install_code;
}
