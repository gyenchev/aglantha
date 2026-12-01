/* SPDX-License-Identifier: GPL-3.0-or-later */
/* App preferences, including the saved server description and auth token. */
#ifndef MODEL_SETTINGS_H
#define MODEL_SETTINGS_H

#include "base/config.h"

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

typedef struct Settings {
    PfConnConfig conn;
    char token[300];
    char user_id[40];
    char server_version[32];
    char device_id[40];

    int  theme;
    int  logging;
    int  cpu_mhz;
    int  boost_mhz;
    int  remember_password;

    int  home_libraries;
    int  home_resume;
    int  home_nextup;
    int  home_latest;

    int  sort_mode;
    int  filter_mode;
    int  library_titles;
    int  library_view;
    int  cache_mb;
    int  bitrate_kbps;
    int  video_buffer;       /* PF_BUFFER_RAM / PF_BUFFER_SD */
    int  video_cache_mb;     /* SD playback cache limit */
    int  seek_repeat_ms;     /* held-seek repeat interval, 0 = off */
    int  sub_render;         /* PF_SUB_RENDER_SERVER / LOCAL */
    int  sub_size;           /* PF_SUB_SIZE_* */
    int  sub_position;       /* PF_SUB_POS_* */
    int  sub_outline;
    int  sub_background;
    int  sub_delay_ms;       /* positive shows subtitles later */
    int  audio_boost_db;     /* digital pre-amp: 0..18 in 3 dB steps */
    int  autoplay_next;
    int  ui_size;
    char ui_font[64];        /* file name in <data>/fonts, "" = default */
    int  vpn_enabled;
    int  network_profile;      /* 0 = auto, otherwise 1-based APCTL profile */
    char vpn_config_path[200];

    char audio_lang[12];
    char sub_lang[12];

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
void     settings_ensure_device_id(Settings *s);
void     settings_set_conn(Settings *s, const PfConnConfig *c);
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

/* Volume boost choices, shared by the settings page and the player deck. */
#define PF_AUDIO_BOOST_COUNT 7
extern const int pf_audio_boost_steps[PF_AUDIO_BOOST_COUNT];
const char *settings_boost_name(int db);

#endif
