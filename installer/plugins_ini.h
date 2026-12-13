#ifndef PNE_PLUGINS_INI_H
#define PNE_PLUGINS_INI_H
/* Pure GoldHEN plugins.ini inspection/transform (host-tested
   in tests/test_menu_input.cpp; no PS4 ABI crosses here).
   The installer must guarantee two registrations without
   clobbering anything else in the file:
   - the NR PRX path under [default] (loader entry), and
   - show_load_notification=true under [settings] (without it
     GoldHEN shows no plugin load notification, so a loaded
     plugin is indistinguishable from a missing one).
   Parsing is slice-based: no line-length truncation, CRLF and
   a missing trailing newline are accepted, comments (';'/'#')
   never count as registrations, duplicate sections are
   handled (entry inserted once, notification key normalized
   in every [settings] section so a later duplicate cannot
   silently turn it back off). */
#include <stddef.h>
#include <string.h>

typedef struct PnePluginsIniState {
    int registered;    /* PRX path present under [default] */
    int notification;  /* show_load_notification=true in [settings] */
} PnePluginsIniState;

static inline int pne_ini_is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r';
}

/* Trimmed slice of one line (without the trailing '\n'). */
static inline void pne_ini_trim(const char* line, size_t length,
                                const char** begin, size_t* size) {
    size_t start = 0;
    size_t end = length;
    while (start < end && pne_ini_is_space(line[start])) ++start;
    while (end > start && pne_ini_is_space(line[end - 1])) --end;
    *begin = line + start;
    *size = end - start;
}

static inline int pne_ini_slice_eq(const char* begin, size_t size,
                                   const char* text) {
    size_t n = strlen(text);
    return size == n && memcmp(begin, text, n) == 0;
}

/* Section name of a trimmed line, or NULL when not a header.
   "[ default ]" is accepted; "[default] ; comment" is not a
   header GoldHEN would honor, so it does not count here. */
static inline int pne_ini_section(const char* begin, size_t size,
                                  const char** name, size_t* name_size) {
    if (size < 2 || begin[0] != '[' || begin[size - 1] != ']')
        return 0;
    pne_ini_trim(begin + 1, size - 2, name, name_size);
    return *name_size > 0;
}

/* Value slice of "key=value" for an exact key, else 0. */
static inline int pne_ini_key_value(const char* begin, size_t size,
                                    const char* key,
                                    const char** value,
                                    size_t* value_size) {
    size_t key_len = strlen(key);
    if (size <= key_len || memcmp(begin, key, key_len) != 0)
        return 0;
    size_t pos = key_len;
    while (pos < size && pne_ini_is_space(begin[pos])) ++pos;
    if (pos >= size || begin[pos] != '=') return 0;
    ++pos;
    pne_ini_trim(begin + pos, size - pos, value, value_size);
    return 1;
}

static inline int pne_ini_truthy(const char* begin, size_t size) {
    return pne_ini_slice_eq(begin, size, "true") ||
           pne_ini_slice_eq(begin, size, "1") ||
           pne_ini_slice_eq(begin, size, "yes") ||
           pne_ini_slice_eq(begin, size, "on");
}

enum { PNE_INI_SECTION_NONE = 0, PNE_INI_SECTION_DEFAULT = 1,
       PNE_INI_SECTION_SETTINGS = 2, PNE_INI_SECTION_OTHER = 3 };

static inline PnePluginsIniState pne_plugins_ini_inspect(
    const char* text, size_t length, const char* prx_path) {
    PnePluginsIniState state = {0, 0};
    int section = PNE_INI_SECTION_NONE;
    int settings_seen = 0;
    int notification_off = 0;
    size_t pos = 0;
    while (pos < length) {
        size_t start = pos;
        while (pos < length && text[pos] != '\n') ++pos;
        size_t line_len = pos - start;
        if (pos < length) ++pos;
        const char* begin;
        size_t size;
        pne_ini_trim(text + start, line_len, &begin, &size);
        if (size == 0 || begin[0] == ';' || begin[0] == '#')
            continue;
        const char* name;
        size_t name_size;
        if (pne_ini_section(begin, size, &name, &name_size)) {
            if (pne_ini_slice_eq(name, name_size, "default"))
                section = PNE_INI_SECTION_DEFAULT;
            else if (pne_ini_slice_eq(name, name_size, "settings")) {
                section = PNE_INI_SECTION_SETTINGS;
                settings_seen = 1;
            } else
                section = PNE_INI_SECTION_OTHER;
            continue;
        }
        if (section == PNE_INI_SECTION_DEFAULT &&
            pne_ini_slice_eq(begin, size, prx_path))
            state.registered = 1;
        if (section == PNE_INI_SECTION_SETTINGS) {
            const char* value;
            size_t value_size;
            if (pne_ini_key_value(begin, size,
                                  "show_load_notification",
                                  &value, &value_size)) {
                /* Last value wins inside the loader; any
                   explicit off (even before a later on in a
                   duplicate section) needs normalization. */
                if (pne_ini_truthy(value, value_size))
                    state.notification = 1;
                else {
                    state.notification = 0;
                    notification_off = 1;
                }
            }
        }
    }
    (void)settings_seen;
    if (notification_off && !state.notification)
        state.notification = 0;
    return state;
}

/* Append helper: 0 when out of room (fail-closed). */
static inline int pne_ini_append(char* out, size_t capacity,
                                 size_t* used, const char* text,
                                 size_t length) {
    if (*used + length >= capacity) return 0;
    memcpy(out + *used, text, length);
    *used += length;
    out[*used] = 0;
    return 1;
}

/* Build the plugins.ini content guaranteeing both
   registrations, preserving every other byte. Returns the
   output length, or 0 when it does not fit (caller must not
   write a partial file). *changed reports whether the output
   differs from the input. */
static inline size_t pne_plugins_ini_ensure(
    const char* text, size_t length, const char* prx_path,
    char* out, size_t capacity, int* changed) {
    if (changed) *changed = 0;
    if (!out || capacity == 0 || (!text && length > 0)) return 0;
    PnePluginsIniState state =
        pne_plugins_ini_inspect(text, length, prx_path);
    size_t used = 0;
    out[0] = 0;
    int section = PNE_INI_SECTION_NONE;
    int entry_inserted = state.registered;
    int key_inserted = 0;
    int saw_default = 0;
    int saw_settings = 0;
    size_t pos = 0;
    while (pos < length) {
        size_t start = pos;
        while (pos < length && text[pos] != '\n') ++pos;
        size_t line_len = pos - start;
        int has_newline = pos < length;
        if (has_newline) ++pos;
        const char* begin;
        size_t size;
        pne_ini_trim(text + start, line_len, &begin, &size);
        const char* name;
        size_t name_size;
        int is_header = size > 0 && begin[0] != ';' &&
                        begin[0] != '#' &&
                        pne_ini_section(begin, size, &name, &name_size);
        if (is_header) {
            if (pne_ini_slice_eq(name, name_size, "default")) {
                section = PNE_INI_SECTION_DEFAULT;
                saw_default = 1;
            } else if (pne_ini_slice_eq(name, name_size, "settings")) {
                section = PNE_INI_SECTION_SETTINGS;
                saw_settings = 1;
            } else
                section = PNE_INI_SECTION_OTHER;
        }
        /* Normalize an explicit off value in place: replace
           the whole line so no duplicate section/key can turn
           the load notification back off. */
        const char* value;
        size_t value_size;
        int normalize = section == PNE_INI_SECTION_SETTINGS &&
                        !is_header && size > 0 &&
                        pne_ini_key_value(begin, size,
                                          "show_load_notification",
                                          &value, &value_size) &&
                        !pne_ini_truthy(value, value_size);
        if (normalize) {
            static const char fixed[] =
                "show_load_notification=true";
            if (!pne_ini_append(out, capacity, &used, fixed,
                                sizeof(fixed) - 1))
                return 0;
            if (changed) *changed = 1;
            key_inserted = 1;
        } else {
            if (!pne_ini_append(out, capacity, &used, text + start,
                                line_len))
                return 0;
        }
        if (has_newline) {
            if (!pne_ini_append(out, capacity, &used, "\n", 1))
                return 0;
        }
        if (is_header && section == PNE_INI_SECTION_DEFAULT &&
            !entry_inserted) {
            if (!has_newline &&
                !pne_ini_append(out, capacity, &used, "\n", 1))
                return 0;
            if (!pne_ini_append(out, capacity, &used, prx_path,
                                strlen(prx_path)) ||
                !pne_ini_append(out, capacity, &used, "\n", 1))
                return 0;
            entry_inserted = 1;
            if (changed) *changed = 1;
        }
        if (is_header && section == PNE_INI_SECTION_SETTINGS &&
            !state.notification && !key_inserted) {
            if (!has_newline &&
                !pne_ini_append(out, capacity, &used, "\n", 1))
                return 0;
            static const char key_line[] =
                "show_load_notification=true\n";
            if (!pne_ini_append(out, capacity, &used, key_line,
                                sizeof(key_line) - 1))
                return 0;
            key_inserted = 1;
            if (changed) *changed = 1;
        }
    }
    if (!saw_default || !saw_settings) {
        if (used > 0 && out[used - 1] != '\n' &&
            !pne_ini_append(out, capacity, &used, "\n", 1))
            return 0;
        if (!saw_settings) {
            static const char settings[] =
                "\n[settings]\nshow_load_notification=true\n";
            if (!pne_ini_append(out, capacity, &used, settings,
                                sizeof(settings) - 1))
                return 0;
            if (changed) *changed = 1;
        }
        if (!saw_default) {
            static const char header[] = "\n[default]\n";
            if (!pne_ini_append(out, capacity, &used, header,
                                sizeof(header) - 1) ||
                !pne_ini_append(out, capacity, &used, prx_path,
                                strlen(prx_path)) ||
                !pne_ini_append(out, capacity, &used, "\n", 1))
                return 0;
            if (changed) *changed = 1;
        }
    }
    /* A [settings] section that only carried an off value in a
       later duplicate was normalized above; a settings section
       with no key at all got the key inserted after its first
       header. Both leave inspect() reporting notification=1. */
    return used;
}
#endif
