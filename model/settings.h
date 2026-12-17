/* SPDX-License-Identifier: GPL-3.0-or-later */
/* App preferences, including the saved server description and auth token. */
#ifndef MODEL_SETTINGS_H
#define MODEL_SETTINGS_H

#include "base/config.h"

#define PF_RECENT_SEARCHES 5
#define PF_RECENT_SEARCH_MAX 64
/* Bounded per-library Home visibility lists; ids match PF_ID_MAX. */
#define PF_LIBRARY_LIST_MAX 16
#define PF_LIBRARY_ID_MAX 40

typedef enum {
    PF_SORT_NAME = 0,
    PF_SORT_DATE,
    PF_SORT_RATING,
    PF_SORT_COUNT
} PfSortMode;

typedef enum {
    PF_FILTER_ALL = 0,
    PF_FILTER_UNWATCHED,
    PF_FILTER_FAVORITES,
    PF_FILTER_COUNT
} PfFilterMode;

typedef enum {
    PF_THEME_NIGHT = 0,
    PF_THEME_MIDNIGHT,
    PF_THEME_CONTRAST,
    PF_THEME_COUNT
} PfThemeId;

typedef enum {
    PF_BUFFER_RAM = 0,
    PF_BUFFER_SD,
    PF_BUFFER_COUNT
} PfBufferMode;

typedef enum {
    PF_SUB_RENDER_SERVER = 0,
    PF_SUB_RENDER_LOCAL,
    PF_SUB_RENDER_COUNT
} PfSubRenderMode;

typedef enum {
    PF_SUB_SIZE_SMALL = 0,
    PF_SUB_SIZE_MEDIUM,
    PF_SUB_SIZE_LARGE,
    PF_SUB_SIZE_HUGE,
    PF_SUB_SIZE_COUNT
} PfSubSize;

typedef enum {
    PF_SUB_POS_BOTTOM = 0,
    PF_SUB_POS_MIDDLE,
    PF_SUB_POS_TOP,
    PF_SUB_POS_COUNT
} PfSubPosition;

/* Per-language subtitle style memory slots. */
#define PF_SUB_PROFILE_MAX 8

/* Option tables shared by the settings and player pages.  value is the stored
 * integer and label is the exact string the UI shows for it. */
typedef struct SettingsOption {
    int         value;
    const char *label;
} SettingsOption;

typedef struct SettingsOptions {
    const SettingsOption *items;
    int                   count;
} SettingsOptions;

/* Language choices carry a Jellyfin code plus its display label. */
typedef struct SettingsLang {
    const char *code;
    const char *label;
} SettingsLang;

typedef struct SettingsLangs {
    const SettingsLang *items;
    int                 count;
} SettingsLangs;

extern const SettingsOptions settings_bitrates;
extern const SettingsOptions settings_poster_caches;
extern const SettingsOptions settings_video_caches;
extern const SettingsOptions settings_button_repeats;
extern const SettingsOptions settings_sub_delays;
extern const SettingsOptions settings_cpu_speeds;
extern const SettingsOptions settings_ui_sizes;
extern const SettingsLangs   settings_audio_langs;
extern const SettingsLangs   settings_sub_langs;

int         settings_option_count(const SettingsOptions *options);
int         settings_option_value(const SettingsOptions *options, int index);
const char *settings_option_label(const SettingsOptions *options, int index);
/* Index of value, or 0 when the table does not contain it. */
int         settings_find_index(const SettingsOptions *options, int value);
/* Next/previous value, wrapping at the ends. */
int         settings_option_cycle(const SettingsOptions *options, int value,
                                  int dir);

int         settings_lang_count(const SettingsLangs *langs);
const char *settings_lang_code(const SettingsLangs *langs, int index);
/* Display label for code; unknown codes are shown unchanged, "" is Default. */
const char *settings_lang_label(const SettingsLangs *langs, const char *code);
/* Index of code, or 0 when the table does not contain it. */
int         settings_lang_index(const SettingsLangs *langs, const char *code);

typedef struct Settings {
    PfConnConfig conn;
    char token[300];
    char user_id[40];
    char server_version[32];
    char device_id[40];

    int  theme;
    int  logging;
    int  debug_overlay;
    int  cpu_mhz;
    int  boost_mhz;
    int  remember_password;

    int  home_resume;
    int  home_nextup;
    char hidden_libraries[PF_LIBRARY_LIST_MAX][PF_LIBRARY_ID_MAX];
    char hidden_recent_libraries[PF_LIBRARY_LIST_MAX][PF_LIBRARY_ID_MAX];

    int  sort_mode;
    int  filter_mode;
    int  library_titles;
    int  library_view;
    int  cache_mb;
    int  bitrate_kbps;
    int  video_buffer;       /* PF_BUFFER_RAM / PF_BUFFER_SD */
    int  video_cache_mb;     /* SD playback cache limit */
    int  button_repeat_ms;   /* held navigation repeat interval, 0 = off */
    int  sub_render;         /* PF_SUB_RENDER_SERVER / LOCAL */
    int  sub_size;           /* PF_SUB_SIZE_* */
    int  sub_position;       /* PF_SUB_POS_* */
    int  sub_outline;
    int  sub_background;
    int  sub_delay_ms;       /* positive shows subtitles later */
    int  audio_boost_db;     /* digital pre-amp: 0..18 in 3 dB steps */
    int  autoplay_next;
    char sub_profiles[PF_SUB_PROFILE_MAX][40];  /* "lang,delay,size" */
    int  ui_size;
    char ui_font[64];        /* file name in <data>/fonts, "" = default */
    int  vpn_enabled;
    int  network_profile;      /* 0 = auto, otherwise 1-based APCTL profile */
    char vpn_config_path[200];

    char audio_lang[12];
    char sub_lang[12];

    /* Newest first; the search screen uses this as its "recent" list. */
    char recent_searches[PF_RECENT_SEARCHES][PF_RECENT_SEARCH_MAX];

    int  setup_done;
    int  dirty;
    /* Set when settings_load could not open the sealed credentials (tampered,
     * sealed on another console, or no hardware id yet).  A save must not
     * delete that file unless new credentials replace it. */
    int  secrets_locked;
} Settings;

void     settings_defaults(Settings *s);
PfResult settings_load(Settings *s, const char *path);
PfResult settings_save(Settings *s, const char *path);
/* Repair hand-edited values after loading: out-of-range enums are clamped,
 * numbers snap to the nearest offered option.  Valid values are untouched. */
void     settings_sanitize(Settings *s);
void     settings_ensure_device_id(Settings *s);
void     settings_set_conn(Settings *s, const PfConnConfig *c);
/* Per-library Home visibility.  Visible libraries default on and also gate the
 * Recently added lanes; the Recently added toggles only hide their own lane. */
int  settings_library_visible(const Settings *s, const char *id);
int  settings_library_recent_shown(const Settings *s, const char *id);
void settings_library_set_visible(Settings *s, const char *id, int shown);
void settings_library_set_recent(Settings *s, const char *id, int shown);
/* Drop saved ids that are no longer in the server's library list (and any
 * duplicates), so changed servers do not leave stale hidden preferences. */
void settings_library_prune(Settings *s, const char *const *ids, int count);
const char *settings_sort_name(int mode);
const char *settings_filter_name(int mode);
const char *settings_theme_name(int theme);
const char *settings_buffer_name(int mode);
const char *settings_sub_render_name(int mode);
const char *settings_sub_size_name(int size);
const char *settings_sub_pos_name(int pos);

/* Conditional rows: the local style only applies while the device draws the
 * subtitles. Track and Render are always available. */
int settings_sub_style_shown(const Settings *s);

/* Recent searches: trimmed, case-insensitively de-duplicated, newest first.
 * An empty query is ignored; returns 1 when the list changed. */
int  settings_recent_search_add(Settings *s, const char *query);
void settings_recent_search_clear(Settings *s);

/* Volume boost choices, shared by the settings page and the player deck. */
#define PF_AUDIO_BOOST_COUNT 7
extern const int pf_audio_boost_steps[PF_AUDIO_BOOST_COUNT];
const char *settings_boost_name(int db);

/* Per-language subtitle style memory (PLY-11).  The key is the track
 * language, or "und" when the server did not name one.  The stored delay and
 * size are applied when that language becomes the active track. */
void settings_sub_profile_key(const char *lang, char *buf, size_t cap);
int  settings_sub_profile_lookup(const Settings *s, const char *key,
                                 int *delay_ms, int *size);
void settings_sub_profile_store(Settings *s, const char *key, int delay_ms,
                                int size);

#endif
