/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "model/settings.h"
#include <strings.h>
#include "base/secret.h"
#include "base/log.h"
#include "port/port.h"

/* --------------------------------------------------------- option tables */
/* Shared with the settings and player pages so the same value can never be
 * shown or stepped differently in the two places. */

static const SettingsOption bitrate_items[] = {
    { 300,  "300 kbps" },  { 500,  "500 kbps" },  { 700,  "700 kbps" },
    { 1000, "1000 kbps" }, { 1500, "1500 kbps" }, { 2000, "2000 kbps" },
    { 2800, "2800 kbps" }, { 3500, "3500 kbps" }
};
const SettingsOptions settings_bitrates = {
    bitrate_items, (int)PF_ARRAY_LEN(bitrate_items)
};

static const SettingsOption poster_cache_items[] = {
    { 4, "4 MB" },     { 8, "8 MB" },     { 16, "16 MB" },
    { 24, "24 MB" },   { 32, "32 MB" },   { 64, "64 MB" },
    { 128, "128 MB" }, { 256, "256 MB" }, { 512, "512 MB" }
};
const SettingsOptions settings_poster_caches = {
    poster_cache_items, (int)PF_ARRAY_LEN(poster_cache_items)
};

static const SettingsOption video_cache_items[] = {
    { 128, "128 MB" }, { 256, "256 MB" }, { 512, "512 MB" },
    { 1024, "1024 MB" }, { 2048, "2048 MB" }
};
const SettingsOptions settings_video_caches = {
    video_cache_items, (int)PF_ARRAY_LEN(video_cache_items)
};

static const SettingsOption button_repeat_items[] = {
    { 0, "Off" },    { 100, "100 ms" }, { 150, "150 ms" },
    { 200, "200 ms" }, { 300, "300 ms" }, { 500, "500 ms" }
};
const SettingsOptions settings_button_repeats = {
    button_repeat_items, (int)PF_ARRAY_LEN(button_repeat_items)
};

/* The player has always stored the delay in 100 ms steps from -2000 to 2000;
 * the settings page now offers exactly the same range. */
static const SettingsOption sub_delay_items[] = {
    { -2000, "-2000 ms" }, { -1900, "-1900 ms" }, { -1800, "-1800 ms" },
    { -1700, "-1700 ms" }, { -1600, "-1600 ms" }, { -1500, "-1500 ms" },
    { -1400, "-1400 ms" }, { -1300, "-1300 ms" }, { -1200, "-1200 ms" },
    { -1100, "-1100 ms" }, { -1000, "-1000 ms" }, { -900, "-900 ms" },
    { -800, "-800 ms" },   { -700, "-700 ms" },   { -600, "-600 ms" },
    { -500, "-500 ms" },   { -400, "-400 ms" },   { -300, "-300 ms" },
    { -200, "-200 ms" },   { -100, "-100 ms" },   { 0, "+0 ms" },
    { 100, "+100 ms" },    { 200, "+200 ms" },    { 300, "+300 ms" },
    { 400, "+400 ms" },    { 500, "+500 ms" },    { 600, "+600 ms" },
    { 700, "+700 ms" },    { 800, "+800 ms" },    { 900, "+900 ms" },
    { 1000, "+1000 ms" },  { 1100, "+1100 ms" },  { 1200, "+1200 ms" },
    { 1300, "+1300 ms" },  { 1400, "+1400 ms" },  { 1500, "+1500 ms" },
    { 1600, "+1600 ms" },  { 1700, "+1700 ms" },  { 1800, "+1800 ms" },
    { 1900, "+1900 ms" },  { 2000, "+2000 ms" }
};
const SettingsOptions settings_sub_delays = {
    sub_delay_items, (int)PF_ARRAY_LEN(sub_delay_items)
};

static const SettingsOption cpu_speed_items[] = {
    { 222, "222 MHz" }, { 266, "266 MHz" }, { 333, "333 MHz" }
};
const SettingsOptions settings_cpu_speeds = {
    cpu_speed_items, (int)PF_ARRAY_LEN(cpu_speed_items)
};

static const SettingsOption ui_size_items[] = {
    { 0, "Default" }, { 1, "Small" }, { 2, "Extra small" }
};
const SettingsOptions settings_ui_sizes = {
    ui_size_items, (int)PF_ARRAY_LEN(ui_size_items)
};

static const SettingsLang audio_lang_items[] = {
    { "", "Default" },       { "eng", "English" },
    { "jpn", "Japanese" },   { "spa", "Spanish" },
    { "fre", "French" },     { "ger", "German" },
    { "rus", "Russian" },    { "ukr", "Ukrainian" },
    { "bel", "Belarusian" }, { "bul", "Bulgarian" },
    { "srp", "Serbian" },    { "mkd", "Macedonian" },
    { "kaz", "Kazakh" }
};
const SettingsLangs settings_audio_langs = {
    audio_lang_items, (int)PF_ARRAY_LEN(audio_lang_items)
};

static const SettingsLang sub_lang_items[] = {
    { "off", "Off" },        { "eng", "English" },
    { "jpn", "Japanese" },   { "spa", "Spanish" },
    { "fre", "French" },     { "ger", "German" },
    { "rus", "Russian" },    { "ukr", "Ukrainian" },
    { "bel", "Belarusian" }, { "bul", "Bulgarian" },
    { "srp", "Serbian" },    { "mkd", "Macedonian" },
    { "kaz", "Kazakh" }
};
const SettingsLangs settings_sub_langs = {
    sub_lang_items, (int)PF_ARRAY_LEN(sub_lang_items)
};

int settings_option_count(const SettingsOptions *options)
{
    return options ? options->count : 0;
}

int settings_option_value(const SettingsOptions *options, int index)
{
    if (!options || index < 0 || index >= options->count) return 0;
    return options->items[index].value;
}

const char *settings_option_label(const SettingsOptions *options, int index)
{
    if (!options || index < 0 || index >= options->count) return "";
    return options->items[index].label ? options->items[index].label : "";
}

int settings_find_index(const SettingsOptions *options, int value)
{
    int i;
    if (!options) return 0;
    for (i = 0; i < options->count; i++)
        if (options->items[i].value == value) return i;
    return 0;
}

int settings_option_cycle(const SettingsOptions *options, int value, int dir)
{
    int count = settings_option_count(options);
    int i;
    if (count <= 0) return value;
    i = (settings_find_index(options, value) + dir + count) % count;
    return settings_option_value(options, i);
}

int settings_lang_count(const SettingsLangs *langs)
{
    return langs ? langs->count : 0;
}

const char *settings_lang_code(const SettingsLangs *langs, int index)
{
    if (!langs || index < 0 || index >= langs->count) return "";
    return langs->items[index].code;
}

const char *settings_lang_label(const SettingsLangs *langs, const char *code)
{
    int i;
    if (!code) code = "";
    /* "off" is only a subtitle code, but the old shared label helper showed
     * it as Off for either track. */
    if (!strcmp(code, "off")) return "Off";
    if (langs) {
        for (i = 0; i < langs->count; i++)
            if (!strcmp(langs->items[i].code, code))
                return langs->items[i].label;
    }
    return code[0] ? code : "Default";
}

int settings_lang_index(const SettingsLangs *langs, const char *code)
{
    int i;
    if (!langs) return 0;
    if (!code) code = "";
    for (i = 0; i < langs->count; i++)
        if (!strcmp(langs->items[i].code, code)) return i;
    return 0;
}

/* ------------------------------------------------------- persistence keys */
/* One descriptor per saved value.  The table order is the order in which
 * settings_save writes the file, so the on-disk format stays byte-identical
 * to the old hand-written list.  Credentials, the token and the device name
 * stay outside the table: they have their own sealed-storage and migration
 * rules. */
typedef enum {
    SETTINGS_INT_FIELD,
    SETTINGS_TEXT_FIELD
} SettingsFieldKind;

typedef struct SettingsField {
    const char *key;
    SettingsFieldKind kind;
    size_t      offset;
    size_t      size;
    int         def_int;
    const char *def_text;
} SettingsField;

#define SETTINGS_INT(key, field, def)                                      \
    { key, SETTINGS_INT_FIELD, offsetof(Settings, field), 0, def, NULL }
#define SETTINGS_TEXT(key, field, def)                                     \
    { key, SETTINGS_TEXT_FIELD, offsetof(Settings, field),                  \
      sizeof(((Settings *)0)->field), 0, def }

static const SettingsField settings_fields[] = {
    SETTINGS_TEXT("server_name",     conn.server_name, ""),
    SETTINGS_TEXT("user_id",         user_id,          ""),
    SETTINGS_TEXT("server_version",  server_version,   ""),
    SETTINGS_TEXT("device_id",       device_id,        ""),
    SETTINGS_INT("theme",            theme,             PF_THEME_NIGHT),
    SETTINGS_INT("logging",          logging,           0),
    SETTINGS_INT("debug_overlay",    debug_overlay,     0),
    SETTINGS_INT("cpu_mhz",          cpu_mhz,           222),
    SETTINGS_INT("boost_mhz",        boost_mhz,         333),
    SETTINGS_INT("remember_password", remember_password, 1),
    SETTINGS_INT("home_resume",      home_resume,       1),
    SETTINGS_INT("home_nextup",      home_nextup,       1),
    SETTINGS_INT("sort_mode",        sort_mode,         PF_SORT_NAME),
    SETTINGS_INT("filter_mode",      filter_mode,       PF_FILTER_ALL),
    SETTINGS_INT("library_titles",   library_titles,    1),
    SETTINGS_INT("library_view",     library_view,      0),
    SETTINGS_INT("cache_mb",         cache_mb,          32),
    SETTINGS_INT("bitrate_kbps",     bitrate_kbps,      1000),
    SETTINGS_INT("video_buffer",     video_buffer,      PF_BUFFER_RAM),
    SETTINGS_INT("video_cache_mb",   video_cache_mb,    512),
    /* The stored key predates the rename to a global held-button setting. */
    SETTINGS_INT("seek_repeat_ms",   button_repeat_ms,  200),
    SETTINGS_INT("sub_render",       sub_render,        PF_SUB_RENDER_SERVER),
    SETTINGS_INT("sub_size",         sub_size,          PF_SUB_SIZE_MEDIUM),
    SETTINGS_INT("sub_position",     sub_position,      PF_SUB_POS_BOTTOM),
    SETTINGS_INT("sub_outline",      sub_outline,       1),
    SETTINGS_INT("sub_background",   sub_background,    0),
    SETTINGS_INT("sub_delay_ms",     sub_delay_ms,      0),
    SETTINGS_INT("audio_boost_db",   audio_boost_db,    0),
    SETTINGS_INT("autoplay_next",    autoplay_next,     0),
    SETTINGS_INT("ui_size",          ui_size,           0),
    SETTINGS_TEXT("ui_font",         ui_font,           ""),
    SETTINGS_INT("vpn_enabled",      vpn_enabled,       0),
    SETTINGS_INT("network_profile",  network_profile,   0),
    SETTINGS_TEXT("audio_lang",      audio_lang,        ""),
    SETTINGS_TEXT("sub_lang",        sub_lang,          "off"),
    SETTINGS_TEXT("search_recent_0", recent_searches[0], ""),
    SETTINGS_TEXT("search_recent_1", recent_searches[1], ""),
    SETTINGS_TEXT("search_recent_2", recent_searches[2], ""),
    SETTINGS_TEXT("search_recent_3", recent_searches[3], ""),
    SETTINGS_TEXT("search_recent_4", recent_searches[4], ""),
    SETTINGS_INT("setup_done",       setup_done,        0)
};

static int *field_int(Settings *s, const SettingsField *f)
{
    return (int *)(void *)((char *)s + f->offset);
}

static char *field_text(Settings *s, const SettingsField *f)
{
    return (char *)s + f->offset;
}

void settings_defaults(Settings *s)
{
    size_t i;
    memset(s, 0, sizeof(*s));
    pf_conn_defaults(&s->conn);
    for (i = 0; i < PF_ARRAY_LEN(settings_fields); i++) {
        const SettingsField *f = &settings_fields[i];
        if (f->kind == SETTINGS_TEXT_FIELD)
            pf_strlcpy(field_text(s, f), f->def_text, f->size);
        else
            *field_int(s, f) = f->def_int;
    }
}

void settings_ensure_device_id(Settings *s)
{
    if (s->device_id[0]) return;
    snprintf(s->device_id, sizeof(s->device_id), "aglantha-%08x%08x",
             (unsigned)port_random(), (unsigned)port_random());
    s->dirty = 1;
}

void settings_set_conn(Settings *s, const PfConnConfig *c)
{
    s->conn = *c;
    s->dirty = 1;
}

/* --------------------------------------------------------- recent searches */
static void recent_trim(char *dst, size_t cap, const char *src)
{
    const char *start = src ? src : "";
    const char *end;
    size_t n;
    while (*start == ' ' || *start == '\t') start++;
    end = start + strlen(start);
    while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
    n = (size_t)(end - start);
    if (n >= cap) n = cap - 1;
    memcpy(dst, start, n);
    dst[n] = 0;
}

int settings_recent_search_add(Settings *s, const char *query)
{
    char text[PF_RECENT_SEARCH_MAX];
    int i, found = -1;
    if (!s) return 0;
    recent_trim(text, sizeof(text), query);
    if (!text[0]) return 0;
    for (i = 0; i < PF_RECENT_SEARCHES; i++) {
        if (!s->recent_searches[i][0]) continue;
        if (!strcasecmp(s->recent_searches[i], text)) {
            found = i;
            break;
        }
    }
    if (found == 0) return 0;
    if (found < 0) found = PF_RECENT_SEARCHES - 1;
    for (i = found; i > 0; i--)
        pf_strlcpy(s->recent_searches[i], s->recent_searches[i - 1],
                   PF_RECENT_SEARCH_MAX);
    pf_strlcpy(s->recent_searches[0], text, PF_RECENT_SEARCH_MAX);
    s->dirty = 1;
    return 1;
}

void settings_recent_search_clear(Settings *s)
{
    int i;
    if (!s) return;
    for (i = 0; i < PF_RECENT_SEARCHES; i++)
        s->recent_searches[i][0] = 0;
    s->dirty = 1;
}

/* ----------------------------------------------------- library visibility */
static int lib_id_listed(const char list[][PF_LIBRARY_ID_MAX], const char *id)
{
    int i;
    if (!list || !id || !id[0]) return 0;
    for (i = 0; i < PF_LIBRARY_LIST_MAX; i++)
        if (!strcmp(list[i], id)) return 1;
    return 0;
}

static void lib_id_list_add(char list[][PF_LIBRARY_ID_MAX], const char *id)
{
    int i;
    if (!list || !id || !id[0] || lib_id_listed(list, id)) return;
    for (i = 0; i < PF_LIBRARY_LIST_MAX; i++) {
        if (!list[i][0]) {
            pf_strlcpy(list[i], id, PF_LIBRARY_ID_MAX);
            return;
        }
    }
}

static void lib_id_list_remove(char list[][PF_LIBRARY_ID_MAX], const char *id)
{
    int i, j;
    if (!list || !id || !id[0]) return;
    for (i = 0; i < PF_LIBRARY_LIST_MAX; i++) {
        if (strcmp(list[i], id)) continue;
        for (j = i; j + 1 < PF_LIBRARY_LIST_MAX; j++)
            memcpy(list[j], list[j + 1], PF_LIBRARY_ID_MAX);
        list[PF_LIBRARY_LIST_MAX - 1][0] = 0;
        i--;
    }
}

int settings_library_visible(const Settings *s, const char *id)
{
    if (!s || !id || !id[0]) return 1;
    return !lib_id_listed(s->hidden_libraries, id);
}

int settings_library_recent_shown(const Settings *s, const char *id)
{
    if (!settings_library_visible(s, id)) return 0;
    if (!s || !id || !id[0]) return 1;
    return !lib_id_listed(s->hidden_recent_libraries, id);
}

void settings_library_set_visible(Settings *s, const char *id, int shown)
{
    if (!s || !id || !id[0]) return;
    if (shown) lib_id_list_remove(s->hidden_libraries, id);
    else lib_id_list_add(s->hidden_libraries, id);
    s->dirty = 1;
}

void settings_library_set_recent(Settings *s, const char *id, int shown)
{
    if (!s || !id || !id[0]) return;
    if (shown) lib_id_list_remove(s->hidden_recent_libraries, id);
    else lib_id_list_add(s->hidden_recent_libraries, id);
    s->dirty = 1;
}

static int lib_id_known(const char *const *ids, int count, const char *id)
{
    int i;
    for (i = 0; i < count; i++)
        if (ids[i] && !strcmp(ids[i], id)) return 1;
    return 0;
}

static void lib_id_list_prune(char list[][PF_LIBRARY_ID_MAX],
                              const char *const *ids, int count, int *changed)
{
    int i, j;
    for (i = 0; i < PF_LIBRARY_LIST_MAX; i++) {
        int keep;
        if (!list[i][0]) continue;
        keep = lib_id_known(ids, count, list[i]);
        for (j = 0; keep && j < i; j++)
            if (!strcmp(list[j], list[i])) keep = 0;
        if (keep) continue;
        for (j = i; j + 1 < PF_LIBRARY_LIST_MAX; j++)
            memcpy(list[j], list[j + 1], PF_LIBRARY_ID_MAX);
        list[PF_LIBRARY_LIST_MAX - 1][0] = 0;
        i--;
        *changed = 1;
    }
}

void settings_library_prune(Settings *s, const char *const *ids, int count)
{
    int changed = 0;
    if (!s || !ids || count <= 0) return;
    lib_id_list_prune(s->hidden_libraries, ids, count, &changed);
    lib_id_list_prune(s->hidden_recent_libraries, ids, count, &changed);
    if (changed) s->dirty = 1;
}

PfResult settings_load(Settings *s, const char *path)
{
    PfPrefs p;
    size_t i;
    settings_defaults(s);
    pf_prefs_clear(&p);
    if (pf_prefs_load(&p, path) != PF_OK) {
        settings_ensure_device_id(s);
        return PF_E_NOTFOUND;
    }
    pf_conn_from_prefs(&s->conn, &p);
    /* Not in the descriptor table: the token is only read here so an older
     * plain-text settings.txt can be migrated to sealed storage. */
    pf_strlcpy(s->token, pf_prefs_get(&p, "token", ""), sizeof(s->token));
    pf_strlcpy(s->conn.device_name, pf_prefs_get(&p, "device_name", "PSP"),
               sizeof(s->conn.device_name));
    for (i = 0; i < PF_ARRAY_LEN(settings_fields); i++) {
        const SettingsField *f = &settings_fields[i];
        if (f->kind == SETTINGS_TEXT_FIELD)
            pf_strlcpy(field_text(s, f),
                       pf_prefs_get(&p, f->key, f->def_text), f->size);
        else
            *field_int(s, f) = pf_prefs_get_int(&p, f->key, *field_int(s, f));
    }
    /* Per-language subtitle styles are keyed by slot, so they stay out of the
     * descriptor table (which cannot address a two-dimensional field). */
    for (i = 0; i < PF_SUB_PROFILE_MAX; i++) {
        char key[24];
        snprintf(key, sizeof(key), "sub_profile%u", (unsigned)i);
        pf_strlcpy(s->sub_profiles[i], pf_prefs_get(&p, key, ""),
                   sizeof(s->sub_profiles[i]));
    }
    for (i = 0; i < PF_LIBRARY_LIST_MAX; i++) {
        char key[32];
        snprintf(key, sizeof(key), "hidden_library_%u", (unsigned)i);
        pf_strlcpy(s->hidden_libraries[i], pf_prefs_get(&p, key, ""),
                   PF_LIBRARY_ID_MAX);
        snprintf(key, sizeof(key), "hidden_recent_%u", (unsigned)i);
        pf_strlcpy(s->hidden_recent_libraries[i],
                   pf_prefs_get(&p, key, ""), PF_LIBRARY_ID_MAX);
    }
    if (!s->device_id[0]) settings_ensure_device_id(s);
    /* Migration reads this before the sealed file is considered: a password
     * the user asked us to forget must not be moved into it. */
    if (!s->remember_password) s->conn.password[0] = 0;
    {
        /* Credentials live in settings.txt.secrets, sealed with this console's
         * identity.  A settings.txt from an older build still holds them in
         * plain text; move them over and rewrite the file without them. */
        char secpath[400];
        PfSecrets sec;
        int had_plain = s->conn.password[0] || s->token[0];
        memset(&sec, 0, sizeof(sec));
        pf_secret_path(path, secpath, sizeof(secpath));
        switch (pf_secret_load(secpath, &sec)) {
        case PF_OK:
            pf_strlcpy(s->conn.password, sec.password, sizeof(s->conn.password));
            pf_strlcpy(s->token, sec.token, sizeof(s->token));
            if (!s->remember_password) s->conn.password[0] = 0;
            memset(&sec, 0, sizeof(sec));
            break;
        case PF_E_NOTFOUND:
            if (had_plain) {
                pf_strlcpy(sec.password, s->conn.password, sizeof(sec.password));
                pf_strlcpy(sec.token, s->token, sizeof(sec.token));
                if (pf_secret_save(secpath, &sec) == PF_OK) {
                    pf_prefs_erase(&p, "password");
                    pf_prefs_erase(&p, "token");
                    if (pf_prefs_save(&p, path) == PF_OK)
                        pf_logf("secrets: moved credentials out of settings.txt");
                }
                memset(&sec, 0, sizeof(sec));
            }
            break;
        case PF_E_UNSUPPORTED:
            pf_logf("secrets: no hardware id; credentials not persisted");
            s->conn.password[0] = 0;
            s->token[0] = 0;
            s->secrets_locked = 1;
            break;
        default:
            pf_logf("secrets: cannot open %s; credentials cleared", secpath);
            s->conn.password[0] = 0;
            s->token[0] = 0;
            s->secrets_locked = 1;
            break;
        }
    }
    settings_sanitize(s);
    s->dirty = 0;
    return PF_OK;
}

PfResult settings_save(Settings *s, const char *path)
{
    PfPrefs p;
    size_t i;
    if (!s || !path) return PF_E_ARG;
    settings_ensure_device_id(s);
    pf_prefs_clear(&p);
    pf_conn_to_prefs(&s->conn, &p, 0);
    pf_prefs_erase(&p, "password");
    for (i = 0; i < PF_ARRAY_LEN(settings_fields); i++) {
        const SettingsField *f = &settings_fields[i];
        if (f->kind == SETTINGS_TEXT_FIELD)
            pf_prefs_set(&p, f->key, field_text(s, f));
        else
            pf_prefs_set_int(&p, f->key, *field_int(s, f));
    }
    for (i = 0; i < PF_SUB_PROFILE_MAX; i++) {
        char key[24];
        snprintf(key, sizeof(key), "sub_profile%u", (unsigned)i);
        pf_prefs_set(&p, key, s->sub_profiles[i]);
    }
    for (i = 0; i < PF_LIBRARY_LIST_MAX; i++) {
        char key[32];
        if (s->hidden_libraries[i][0]) {
            snprintf(key, sizeof(key), "hidden_library_%u", (unsigned)i);
            pf_prefs_set(&p, key, s->hidden_libraries[i]);
        }
        if (s->hidden_recent_libraries[i][0]) {
            snprintf(key, sizeof(key), "hidden_recent_%u", (unsigned)i);
            pf_prefs_set(&p, key, s->hidden_recent_libraries[i]);
        }
    }
    if (pf_prefs_save(&p, path) != PF_OK) return PF_E_IO;
    {
        char secpath[400];
        PfSecrets sec;
        memset(&sec, 0, sizeof(sec));
        if (s->remember_password)
            pf_strlcpy(sec.password, s->conn.password, sizeof(sec.password));
        pf_strlcpy(sec.token, s->token, sizeof(sec.token));
        pf_secret_path(path, secpath, sizeof(secpath));
        if (s->secrets_locked && !sec.password[0] && !sec.token[0]) {
            /* Nothing new to store and the old file may still be readable on
             * the console that owns it: leave it alone. */
        } else if (pf_secret_save(secpath, &sec) == PF_OK) {
            s->secrets_locked = 0;
        } else {
            pf_logf("secrets: cannot write %s", secpath);
        }
        memset(&sec, 0, sizeof(sec));
    }
    s->dirty = 0;
    return PF_OK;
}

/* ------------------------------------------------------------- sanitizing */

/* Snap a number to the closest value the UI offers.  The tables are sorted,
 * so values outside the ends clamp to the first/last entry. */
static int sanitize_option(const SettingsOptions *options, int value)
{
    int i, best = 0, best_diff = 0;
    int count = settings_option_count(options);
    if (count <= 0) return value;
    if (value <= options->items[0].value) return options->items[0].value;
    if (value >= options->items[count - 1].value)
        return options->items[count - 1].value;
    for (i = 0; i < count; i++) {
        int diff = value - options->items[i].value;
        if (diff < 0) diff = -diff;
        if (i == 0 || diff < best_diff) {
            best = i;
            best_diff = diff;
        }
    }
    return options->items[best].value;
}

void settings_sanitize(Settings *s)
{
    if (!s) return;

    s->theme         = PF_CLAMP(s->theme, 0, PF_THEME_COUNT - 1);
    s->logging       = s->logging ? 1 : 0;
    s->debug_overlay = s->debug_overlay ? 1 : 0;
    s->cpu_mhz       = sanitize_option(&settings_cpu_speeds, s->cpu_mhz);
    s->remember_password = s->remember_password ? 1 : 0;
    s->home_resume   = s->home_resume ? 1 : 0;
    s->home_nextup   = s->home_nextup ? 1 : 0;
    s->sort_mode     = PF_CLAMP(s->sort_mode, 0, PF_SORT_COUNT - 1);
    s->filter_mode   = PF_CLAMP(s->filter_mode, 0, PF_FILTER_COUNT - 1);
    s->library_titles = s->library_titles ? 1 : 0;
    s->library_view  = s->library_view ? 1 : 0;
    s->cache_mb      = sanitize_option(&settings_poster_caches, s->cache_mb);
    s->bitrate_kbps  = sanitize_option(&settings_bitrates, s->bitrate_kbps);
    s->video_buffer  = PF_CLAMP(s->video_buffer, 0, PF_BUFFER_COUNT - 1);
    s->video_cache_mb = sanitize_option(&settings_video_caches,
                                        s->video_cache_mb);
    s->button_repeat_ms = sanitize_option(&settings_button_repeats,
                                          s->button_repeat_ms);
    s->sub_render    = PF_CLAMP(s->sub_render, 0, PF_SUB_RENDER_COUNT - 1);
    s->sub_size      = PF_CLAMP(s->sub_size, 0, PF_SUB_SIZE_COUNT - 1);
    s->sub_position  = PF_CLAMP(s->sub_position, 0, PF_SUB_POS_COUNT - 1);
    s->sub_outline   = s->sub_outline ? 1 : 0;
    s->sub_background = s->sub_background ? 1 : 0;
    s->sub_delay_ms  = sanitize_option(&settings_sub_delays, s->sub_delay_ms);
    if (s->audio_boost_db < 0) s->audio_boost_db = 0;
    if (s->audio_boost_db > 18) s->audio_boost_db = 18;
    s->audio_boost_db -= s->audio_boost_db % 3;
    s->autoplay_next = s->autoplay_next ? 1 : 0;
    s->ui_size       = sanitize_option(&settings_ui_sizes, s->ui_size);
    s->vpn_enabled   = s->vpn_enabled ? 1 : 0;
    if (s->network_profile < 0 || s->network_profile > 8)
        s->network_profile = 0;
    s->setup_done    = s->setup_done ? 1 : 0;

    if (s->conn.port <= 0 || s->conn.port > 65535) s->conn.port = 8096;
    if (!s->conn.device_name[0])
        pf_strlcpy(s->conn.device_name, "PSP", sizeof(s->conn.device_name));
    if (!s->remember_password) s->conn.password[0] = 0;
}

/* ------------------------------------------------------------- name tables */

static const SettingsOption sort_names[] = {
    { PF_SORT_NAME,   "Name" },
    { PF_SORT_DATE,   "Date added" },
    { PF_SORT_RATING, "Rating" }
};

static const SettingsOption filter_names[] = {
    { PF_FILTER_ALL,       "All" },
    { PF_FILTER_UNWATCHED, "Unwatched" },
    { PF_FILTER_FAVORITES, "Favourites" }
};

static const SettingsOption theme_names[] = {
    { PF_THEME_NIGHT,    "Night" },
    { PF_THEME_MIDNIGHT, "Midnight" },
    { PF_THEME_CONTRAST, "High contrast" }
};

static const SettingsOption buffer_names[] = {
    { PF_BUFFER_RAM, "RAM" },
    { PF_BUFFER_SD,  "SD card" }
};

static const SettingsOption sub_render_names[] = {
    { PF_SUB_RENDER_SERVER, "Server burn-in" },
    { PF_SUB_RENDER_LOCAL,  "Local render" }
};

static const SettingsOption sub_size_names[] = {
    { PF_SUB_SIZE_SMALL,  "Small" },
    { PF_SUB_SIZE_MEDIUM, "Medium" },
    { PF_SUB_SIZE_LARGE,  "Large" },
    { PF_SUB_SIZE_HUGE,   "Huge" }
};

static const SettingsOption sub_pos_names[] = {
    { PF_SUB_POS_BOTTOM, "Bottom" },
    { PF_SUB_POS_MIDDLE, "Middle" },
    { PF_SUB_POS_TOP,    "Top" }
};

static const char *lookup_name(const SettingsOption *items, int count,
                               int value, const char *fallback)
{
    int i;
    for (i = 0; i < count; i++)
        if (items[i].value == value) return items[i].label;
    return fallback;
}

const char *settings_sort_name(int mode)
{
    return lookup_name(sort_names, (int)PF_ARRAY_LEN(sort_names), mode, "Name");
}

const char *settings_filter_name(int mode)
{
    return lookup_name(filter_names, (int)PF_ARRAY_LEN(filter_names), mode,
                       "All");
}

const char *settings_theme_name(int theme)
{
    return lookup_name(theme_names, (int)PF_ARRAY_LEN(theme_names), theme,
                       "Night");
}

const char *settings_buffer_name(int mode)
{
    return lookup_name(buffer_names, (int)PF_ARRAY_LEN(buffer_names), mode,
                       "RAM");
}

const char *settings_sub_render_name(int mode)
{
    return lookup_name(sub_render_names, (int)PF_ARRAY_LEN(sub_render_names),
                       mode, "Server burn-in");
}

const char *settings_sub_size_name(int size)
{
    return lookup_name(sub_size_names, (int)PF_ARRAY_LEN(sub_size_names), size,
                       "Medium");
}

const char *settings_sub_pos_name(int pos)
{
    return lookup_name(sub_pos_names, (int)PF_ARRAY_LEN(sub_pos_names), pos,
                       "Bottom");
}

int settings_sub_style_shown(const Settings *s)
{
    return s && s->sub_render == PF_SUB_RENDER_LOCAL;
}

const int pf_audio_boost_steps[PF_AUDIO_BOOST_COUNT] = { 0, 3, 6, 9, 12, 15, 18 };

static const char *const boost_names[PF_AUDIO_BOOST_COUNT] = {
    "Off", "+3 dB", "+6 dB", "+9 dB", "+12 dB", "+15 dB", "+18 dB"
};

const char *settings_boost_name(int db)
{
    int i;
    for (i = 0; i < PF_AUDIO_BOOST_COUNT; i++)
        if (pf_audio_boost_steps[i] == db) return boost_names[i];
    return boost_names[0];
}

/* ------------------------------------------------- subtitle style memory */

void settings_sub_profile_key(const char *lang, char *buf, size_t cap)
{
    size_t i, n;
    if (!buf || cap == 0) return;
    if (!lang || !lang[0]) {
        pf_strlcpy(buf, "und", cap);
        return;
    }
    n = strlen(lang);
    if (n >= cap) n = cap - 1;
    for (i = 0; i < n; i++) {
        char c = lang[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        buf[i] = (c == ',' || c == ' ' || c == '\r' || c == '\n') ? '_' : c;
    }
    buf[n] = 0;
    if (!buf[0]) pf_strlcpy(buf, "und", cap);
}

int settings_sub_profile_lookup(const Settings *s, const char *key,
                                int *delay_ms, int *size)
{
    int i;
    if (!s || !key) return 0;
    for (i = 0; i < PF_SUB_PROFILE_MAX; i++) {
        char lang[16] = "";
        int d = 0, sz = 0;
        if (!s->sub_profiles[i][0]) continue;
        if (sscanf(s->sub_profiles[i], "%15[^,],%d,%d", lang, &d, &sz) != 3)
            continue;
        if (strcmp(lang, key)) continue;
        if (delay_ms) *delay_ms = d;
        if (size) *size = sz;
        return 1;
    }
    return 0;
}

void settings_sub_profile_store(Settings *s, const char *key, int delay_ms,
                                int size)
{
    unsigned h = 0;
    int i, slot = -1;
    const char *p;
    if (!s || !key || !key[0]) return;
    for (i = 0; i < PF_SUB_PROFILE_MAX; i++) {
        char lang[16] = "";
        int d = 0, sz = 0;
        if (!s->sub_profiles[i][0]) {
            if (slot < 0) slot = i;
            continue;
        }
        if (sscanf(s->sub_profiles[i], "%15[^,],%d,%d", lang, &d, &sz) == 3 &&
            !strcmp(lang, key)) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        for (p = key; *p; p++) h = h * 31u + (unsigned char)*p;
        slot = (int)(h % PF_SUB_PROFILE_MAX);
    }
    snprintf(s->sub_profiles[slot], sizeof(s->sub_profiles[slot]),
             "%s,%d,%d", key, delay_ms, size);
}
