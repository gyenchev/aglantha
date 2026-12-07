/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "page/page.h"
#include "base/log.h"
#include "model/bandwidth.h"
#include "view/metrics.h"
#include "view/widget.h"
#include "view/buttons.h"
#include "view/font.h"
#include "port/port.h"

enum {
    SR_HOST = 0,
    SR_PORT,
    SR_USER,
    SR_PASSWORD,
    SR_SIGNIN,
    SR_NETWORK,
    SR_VPN,
    SR_VPN_PROFILE,
    SR_VPN_DETAILS,
    SR_BANDWIDTH,
    SR_DEVICE,
    SR_THEME,
    SR_UI_SIZE,
    SR_FONT,
    SR_HOME_LIBS,
    SR_HOME_RESUME,
    SR_HOME_NEXTUP,
    SR_HOME_LATEST,
    SR_SORT,
    SR_FILTER,
    SR_LIB_TITLES,
    SR_LIB_VIEW,
    SR_AUDIO,
    SR_BOOST,
    SR_SUBS,
    SR_SUB_RENDER,
    SR_SUB_SIZE,
    SR_SUB_POS,
    SR_SUB_OUTLINE,
    SR_SUB_BG,
    SR_SUB_DELAY,
    SR_BITRATE,
    SR_VIDEO_BUFFER,
    SR_VIDEO_CACHE,
    SR_BUTTON_REPEAT,
    SR_AUTOPLAY,
    SR_CPU,
    SR_LOGGING,
    SR_DEBUG,
    SR_CACHE,
    SR_PRELOAD,
    SR_CLEAR_CACHE,
    SR_UPDATE,
    SR_DIAG,
    SR_QUIT,
    SR_BACK,
    SR_COUNT
};

#define SLIDER_X 204
#define SLIDER_W 140
#define TOGGLE_X 434
#define TOGGLE_W 34

enum { TAB_ACCOUNT = 0, TAB_NETWORK, TAB_LIBRARY, TAB_PLAYBACK, TAB_SYSTEM, TAB_COUNT };

static const int tab_account_rows[] = {
    SR_USER, SR_PASSWORD, SR_SIGNIN, SR_DEVICE
};
static const int tab_network_rows[] = {
    SR_HOST, SR_PORT, SR_NETWORK, SR_VPN, SR_VPN_PROFILE, SR_VPN_DETAILS,
    SR_BANDWIDTH
};
static const int tab_library_rows[] = {
    SR_HOME_LIBS, SR_HOME_RESUME, SR_HOME_NEXTUP, SR_HOME_LATEST,
    SR_SORT, SR_FILTER, SR_LIB_TITLES, SR_LIB_VIEW
};
static const int tab_playback_rows[] = {
    SR_BITRATE, SR_VIDEO_BUFFER, SR_VIDEO_CACHE, SR_AUTOPLAY,
    SR_AUDIO, SR_BOOST, SR_SUBS, SR_SUB_RENDER, SR_SUB_SIZE, SR_SUB_POS,
    SR_SUB_OUTLINE, SR_SUB_BG, SR_SUB_DELAY
};
static const int tab_system_rows[] = {
    SR_THEME, SR_UI_SIZE, SR_BUTTON_REPEAT, SR_FONT, SR_CPU, SR_LOGGING,
    SR_DEBUG, SR_CACHE, SR_PRELOAD, SR_CLEAR_CACHE, SR_UPDATE, SR_DIAG, SR_QUIT
};

typedef struct SettingsTab {
    const char *name;
    const int  *rows;
    int         count;
} SettingsTab;

static const SettingsTab settings_tabs[TAB_COUNT] = {
    { "Account", tab_account_rows, (int)PF_ARRAY_LEN(tab_account_rows) },
    { "Network", tab_network_rows, (int)PF_ARRAY_LEN(tab_network_rows) },
    { "Library", tab_library_rows, (int)PF_ARRAY_LEN(tab_library_rows) },
    { "Playback", tab_playback_rows, (int)PF_ARRAY_LEN(tab_playback_rows) },
    { "System", tab_system_rows, (int)PF_ARRAY_LEN(tab_system_rows) }
};

static int settings_rows_y(void)
{
    const UiMetrics *m = ui_metrics();
    return m->header_h + m->tab_h + 4;
}

static int settings_visible_rows(void)
{
    const UiMetrics *m = ui_metrics();
    int avail = PORT_SCREEN_H - m->footer_h - settings_rows_y();
    int rows = avail / m->row_h;
    return rows > 0 ? rows : 1;
}

static int active_tab(const App *a)
{
    int tab = a->settings_tab;
    return tab >= 0 && tab < TAB_COUNT ? tab : 0;
}

/* Rows that depend on another option are left out of the tab entirely, so
 * navigation and scrolling only ever see what is on screen. */
static int settings_row_visible(const App *a, int row)
{
    switch (row) {
    case SR_SUB_SIZE:
    case SR_SUB_POS:
    case SR_SUB_OUTLINE:
    case SR_SUB_BG:
    case SR_SUB_DELAY:
        return settings_sub_style_shown(&a->cfg);
    case SR_VIDEO_CACHE:
        return a->cfg.video_buffer == PF_BUFFER_SD;
    case SR_VPN_PROFILE:
    case SR_VPN_DETAILS:
        return a->cfg.vpn_enabled != 0;
    default:
        return 1;
    }
}

static int tab_visible_rows(const App *a, int tab)
{
    const SettingsTab *t;
    int i, count = 0;
    if (tab < 0 || tab >= TAB_COUNT) tab = 0;
    t = &settings_tabs[tab];
    for (i = 0; i < t->count; i++)
        if (settings_row_visible(a, t->rows[i])) count++;
    return count;
}

static int tab_row_at(const App *a, int tab, int index)
{
    const SettingsTab *t;
    int i;
    if (tab < 0 || tab >= TAB_COUNT) tab = 0;
    t = &settings_tabs[tab];
    for (i = 0; i < t->count; i++) {
        if (!settings_row_visible(a, t->rows[i])) continue;
        if (index-- == 0) return t->rows[i];
    }
    return t->rows[0];
}

static int active_rows(const App *a)
{
    return tab_visible_rows(a, active_tab(a));
}

static int active_row(const App *a, int index)
{
    return tab_row_at(a, active_tab(a), index);
}

static void cycle_index(int *value, int count, int dir)
{
    *value = (*value + dir + count) % count;
}

static const char *option_label(const SettingsOptions *options, int value)
{
    return settings_option_label(options,
                                 settings_find_index(options, value));
}

static int find_int_index(const int *values, int count, int value)
{
    int i;
    for (i = 0; i < count; i++)
        if (values[i] == value) return i;
    return 0;
}

#define FONT_PICK_MAX 12

static char g_font_files[FONT_PICK_MAX][64];
static int  g_font_files_count;

static int font_file_name(const char *name)
{
    size_t n = strlen(name);
    if (n < 4) return 0;
    return !strcmp(name + n - 4, ".ttf") || !strcmp(name + n - 4, ".TTF") ||
           !strcmp(name + n - 4, ".otf") || !strcmp(name + n - 4, ".OTF");
}

static void font_pick_cb(const char *name, void *ctx)
{
    (void)ctx;
    /* macOS AppleDouble files (._Foo.ttf) are metadata, not faces. */
    if (name[0] == '.') return;
    /* The default face has its own row; listing the same file twice is noise. */
    if (!strcmp(name, font_default_name())) return;
    if (g_font_files_count >= FONT_PICK_MAX || !font_file_name(name)) return;
    pf_strlcpy(g_font_files[g_font_files_count], name, 64);
    g_font_files_count++;
}

static void font_label(const char *file, char *out, size_t cap)
{
    size_t n, i;
    if (!file || !file[0]) {
        pf_strlcpy(out, "DejaVu Sans", cap);
        return;
    }
    pf_strlcpy(out, file, cap);
    n = strlen(out);
    if (n > 4) {
        i = n - 4;
        if (out[i] == '.' &&
            (out[i + 1] == 't' || out[i + 1] == 'T') &&
            (out[i + 2] == 't' || out[i + 2] == 'T') &&
            (out[i + 3] == 'f' || out[i + 3] == 'F'))
            out[i] = 0;
    }
    for (i = 0; out[i]; i++)
        if (out[i] == '-' || out[i] == '_') out[i] = ' ';
}

static void settings_scan_fonts(void)
{
    char dir[320];
    g_font_files_count = 0;
    snprintf(dir, sizeof(dir), "%s/fonts", port_data_dir());
    port_fs_list_dir(dir, font_pick_cb, NULL);
}

static int settings_font_index(const App *a)
{
    int i;
    if (!a->cfg.ui_font[0]) return 0;
    for (i = 0; i < g_font_files_count; i++)
        if (!strcmp(g_font_files[i], a->cfg.ui_font)) return i + 1;
    return 0;
}

/* Enumerated rows are drawn as a slider and adjusted with left/right. */
static int settings_slider(const App *a, int row, int *steps, int *index)
{
    switch (row) {
    case SR_THEME:
        *steps = PF_THEME_COUNT;
        *index = a->cfg.theme;
        return 1;
    case SR_UI_SIZE:
        *steps = settings_option_count(&settings_ui_sizes);
        *index = settings_find_index(&settings_ui_sizes, a->cfg.ui_size);
        return 1;
    case SR_FONT:
        *steps = g_font_files_count + 1;
        *index = settings_font_index(a);
        return 1;
    case SR_HOME_LIBS:
        *steps = 2; *index = a->cfg.home_libraries ? 1 : 0; return 1;
    case SR_HOME_RESUME:
        *steps = 2; *index = a->cfg.home_resume ? 1 : 0; return 1;
    case SR_HOME_NEXTUP:
        *steps = 2; *index = a->cfg.home_nextup ? 1 : 0; return 1;
    case SR_HOME_LATEST:
        *steps = 2; *index = a->cfg.home_latest ? 1 : 0; return 1;
    case SR_SORT:
        *steps = PF_SORT_COUNT; *index = a->cfg.sort_mode; return 1;
    case SR_FILTER:
        *steps = PF_FILTER_COUNT; *index = a->cfg.filter_mode; return 1;
    case SR_LIB_TITLES:
        *steps = 2; *index = a->cfg.library_titles ? 1 : 0; return 1;
    case SR_LIB_VIEW:
        *steps = 2; *index = a->cfg.library_view ? 1 : 0; return 1;
    case SR_AUDIO:
        *steps = settings_lang_count(&settings_audio_langs);
        *index = settings_lang_index(&settings_audio_langs,
                                     a->cfg.audio_lang);
        return 1;
    case SR_BOOST:
        *steps = PF_AUDIO_BOOST_COUNT;
        *index = find_int_index(pf_audio_boost_steps, *steps,
                                a->cfg.audio_boost_db);
        return 1;
    case SR_SUBS:
        *steps = settings_lang_count(&settings_sub_langs);
        *index = settings_lang_index(&settings_sub_langs, a->cfg.sub_lang);
        return 1;
    case SR_SUB_RENDER:
        *steps = PF_SUB_RENDER_COUNT;
        *index = a->cfg.sub_render;
        return 1;
    case SR_SUB_SIZE:
        *steps = PF_SUB_SIZE_COUNT;
        *index = a->cfg.sub_size;
        return 1;
    case SR_SUB_POS:
        *steps = PF_SUB_POS_COUNT;
        *index = a->cfg.sub_position;
        return 1;
    case SR_SUB_OUTLINE:
        *steps = 2;
        *index = a->cfg.sub_outline ? 1 : 0;
        return 1;
    case SR_SUB_BG:
        *steps = 2;
        *index = a->cfg.sub_background ? 1 : 0;
        return 1;
    case SR_SUB_DELAY:
        *steps = settings_option_count(&settings_sub_delays);
        *index = settings_find_index(&settings_sub_delays,
                                     a->cfg.sub_delay_ms);
        return 1;
    case SR_BITRATE:
        *steps = settings_option_count(&settings_bitrates);
        *index = settings_find_index(&settings_bitrates, a->cfg.bitrate_kbps);
        return 1;
    case SR_VIDEO_BUFFER:
        *steps = PF_BUFFER_COUNT;
        *index = a->cfg.video_buffer == PF_BUFFER_SD ? 1 : 0;
        return 1;
    case SR_VIDEO_CACHE:
        *steps = settings_option_count(&settings_video_caches);
        *index = settings_find_index(&settings_video_caches,
                                     a->cfg.video_cache_mb);
        return 1;
    case SR_BUTTON_REPEAT:
        *steps = settings_option_count(&settings_button_repeats);
        *index = settings_find_index(&settings_button_repeats,
                                     a->cfg.button_repeat_ms);
        return 1;
    case SR_AUTOPLAY:
        *steps = 2; *index = a->cfg.autoplay_next ? 1 : 0; return 1;
    case SR_CPU:
        *steps = settings_option_count(&settings_cpu_speeds);
        *index = settings_find_index(&settings_cpu_speeds, a->cfg.cpu_mhz);
        return 1;
    case SR_LOGGING:
        *steps = 2; *index = a->cfg.logging ? 1 : 0; return 1;
    case SR_DEBUG:
        *steps = 2; *index = a->cfg.debug_overlay ? 1 : 0; return 1;
    case SR_CACHE:
        *steps = settings_option_count(&settings_poster_caches);
        *index = settings_find_index(&settings_poster_caches, a->cfg.cache_mb);
        return 1;
    case SR_VPN:
        *steps = 2; *index = a->cfg.vpn_enabled ? 1 : 0; return 1;
    default:
        return 0;
    }
}

static void settings_info(App *a, int row, char *label, size_t lcap,
                          char *value, size_t vcap)
{
    Page *p = app_page(a);
    NwStats st;
    memset(&st, 0, sizeof(st));
    if (a->worker) nw_get_stats(a->worker, &st);
    label[0] = 0;
    value[0] = 0;
    switch (row) {
    case SR_HOST:
        pf_strlcpy(label, "Server address", lcap);
        pf_strlcpy(value, a->cfg.conn.host[0] ? a->cfg.conn.host : "(not set)", vcap);
        break;
    case SR_PORT:
        pf_strlcpy(label, "Port", lcap);
        snprintf(value, vcap, "%d", a->cfg.conn.port);
        break;
    case SR_USER:
        pf_strlcpy(label, "Account", lcap);
        pf_strlcpy(value, a->cfg.conn.user[0] ? a->cfg.conn.user : "(open server)", vcap);
        break;
    case SR_PASSWORD:
        pf_strlcpy(label, "Password", lcap);
        pf_strlcpy(value, a->cfg.remember_password && a->cfg.conn.password[0]
                            ? "saved" : "not saved", vcap);
        break;
    case SR_SIGNIN:
        pf_strlcpy(label, "Sign in / reconnect", lcap);
        pf_strlcpy(value, a->cfg.token[0] ? "signed in" : "signed out", vcap);
        break;
    case SR_NETWORK:
        pf_strlcpy(label, "PSP network settings", lcap);
        pf_strlcpy(value, port_on_psp() ? "open dialog" : "PSP only", vcap);
        break;
    case SR_VPN:
        pf_strlcpy(label, "VPN (WireGuard)", lcap);
        pf_strlcpy(value, a->cfg.vpn_enabled ? "On" : "Off", vcap);
        break;
    case SR_VPN_PROFILE:
        pf_strlcpy(label, "VPN profile", lcap);
        if (st.vpn_profile[0]) pf_strlcpy(value, st.vpn_profile, vcap);
        else if (a->cfg.vpn_config_path[0]) {
            const char *slash = strrchr(a->cfg.vpn_config_path, '/');
            pf_strlcpy(value, slash ? slash + 1 : a->cfg.vpn_config_path, vcap);
        } else pf_strlcpy(value, "(none)", vcap);
        break;
    case SR_VPN_DETAILS:
        pf_strlcpy(label, "VPN details", lcap);
        if (!a->cfg.vpn_enabled) pf_strlcpy(value, "Off · select to open", vcap);
        else if (st.vpn_up) {
            uint32_t age = st.vpn.handshake_ms
                         ? (port_now_ms() - st.vpn.handshake_ms) / 1000u : 0;
            snprintf(value, vcap, "Connected · %lus · open", (unsigned long)age);
        } else if (st.vpn_error[0]) pf_strlcpy(value, "Error · open", vcap);
        else pf_strlcpy(value, "Connecting · open", vcap);
        break;
    case SR_BANDWIDTH:
        pf_strlcpy(label, a->bw_via_vpn ? "Bandwidth test via VPN"
                                        : "Bandwidth test (direct)", lcap);
        if (a->bw_state == APP_BW_RUNNING) {
            int pct = st.bw_progress;
            if (pct < 0) pct = 0;
            if (pct > 99) pct = 99;
            snprintf(value, vcap, "Testing... %d%%", pct);
        } else if (a->bw_state == APP_BW_DONE) {
            snprintf(value, vcap, "%d.%d Mbps · %s · %d%s",
                     a->bw_kbps / 1000, (a->bw_kbps % 1000) / 100,
                     pf_bandwidth_quality_name(a->bw_quality),
                     a->bw_suggested_kbps,
                     a->bw_fallback ? " · fallback" : "");
        } else if (a->bw_state == APP_BW_FAILED) {
            snprintf(value, vcap, "Failed · %s", a->bw_msg);
        } else {
            pf_strlcpy(value, "Cross to run", vcap);
        }
        break;
    case SR_DEVICE:
        pf_strlcpy(label, "Device name", lcap);
        pf_strlcpy(value, a->cfg.conn.device_name, vcap);
        break;
    case SR_THEME:
        pf_strlcpy(label, "Theme", lcap);
        pf_strlcpy(value, settings_theme_name(a->cfg.theme), vcap);
        break;
    case SR_UI_SIZE:
        pf_strlcpy(label, "UI size", lcap);
        pf_strlcpy(value, option_label(&settings_ui_sizes, a->cfg.ui_size),
                   vcap);
        break;
    case SR_FONT:
        pf_strlcpy(label, "Font", lcap);
        if (a->cfg.ui_font[0]) font_label(a->cfg.ui_font, value, vcap);
        else pf_strlcpy(value, "DejaVu Sans", vcap);
        break;
    case SR_HOME_LIBS:
        pf_strlcpy(label, "Home: libraries", lcap);
        pf_strlcpy(value, a->cfg.home_libraries ? "Shown" : "Hidden", vcap);
        break;
    case SR_HOME_RESUME:
        pf_strlcpy(label, "Home: continue watching", lcap);
        pf_strlcpy(value, a->cfg.home_resume ? "Shown" : "Hidden", vcap);
        break;
    case SR_HOME_NEXTUP:
        pf_strlcpy(label, "Home: next up", lcap);
        pf_strlcpy(value, a->cfg.home_nextup ? "Shown" : "Hidden", vcap);
        break;
    case SR_HOME_LATEST:
        pf_strlcpy(label, "Home: recently added", lcap);
        pf_strlcpy(value, a->cfg.home_latest ? "Shown" : "Hidden", vcap);
        break;
    case SR_SORT:
        pf_strlcpy(label, "Library sort", lcap);
        pf_strlcpy(value, settings_sort_name(a->cfg.sort_mode), vcap);
        break;
    case SR_FILTER:
        pf_strlcpy(label, "Library filter", lcap);
        pf_strlcpy(value, settings_filter_name(a->cfg.filter_mode), vcap);
        break;
    case SR_LIB_TITLES:
        pf_strlcpy(label, "Library titles", lcap);
        pf_strlcpy(value, a->cfg.library_titles ? "Shown" : "Hidden", vcap);
        break;
    case SR_LIB_VIEW:
        pf_strlcpy(label, "Library view", lcap);
        pf_strlcpy(value, a->cfg.library_view ? "List" : "Grid", vcap);
        break;
    case SR_AUDIO:
        pf_strlcpy(label, "Preferred audio", lcap);
        pf_strlcpy(value, settings_lang_label(&settings_audio_langs,
                                              a->cfg.audio_lang), vcap);
        break;
    case SR_BOOST:
        pf_strlcpy(label, "Volume boost", lcap);
        pf_strlcpy(value, settings_boost_name(a->cfg.audio_boost_db), vcap);
        break;
    case SR_SUBS:
        pf_strlcpy(label, "Preferred subtitles", lcap);
        pf_strlcpy(value, settings_lang_label(&settings_sub_langs,
                                              a->cfg.sub_lang), vcap);
        break;
    case SR_SUB_RENDER:
        pf_strlcpy(label, "Subtitle render", lcap);
        pf_strlcpy(value, settings_sub_render_name(a->cfg.sub_render), vcap);
        break;
    case SR_SUB_SIZE:
        pf_strlcpy(label, "Subtitle size", lcap);
        pf_strlcpy(value, settings_sub_size_name(a->cfg.sub_size), vcap);
        break;
    case SR_SUB_POS:
        pf_strlcpy(label, "Subtitle position", lcap);
        pf_strlcpy(value, settings_sub_pos_name(a->cfg.sub_position), vcap);
        break;
    case SR_SUB_OUTLINE:
        pf_strlcpy(label, "Subtitle outline", lcap);
        pf_strlcpy(value, a->cfg.sub_outline ? "On" : "Off", vcap);
        break;
    case SR_SUB_BG:
        pf_strlcpy(label, "Subtitle background", lcap);
        pf_strlcpy(value, a->cfg.sub_background ? "On" : "Off", vcap);
        break;
    case SR_SUB_DELAY:
        pf_strlcpy(label, "Subtitle delay", lcap);
        pf_strlcpy(value, option_label(&settings_sub_delays,
                                       a->cfg.sub_delay_ms), vcap);
        break;
    case SR_BITRATE:
        pf_strlcpy(label, "Video bitrate", lcap);
        pf_strlcpy(value, option_label(&settings_bitrates, a->cfg.bitrate_kbps),
                   vcap);
        break;
    case SR_VIDEO_BUFFER:
        pf_strlcpy(label, "Playback buffer", lcap);
        pf_strlcpy(value, settings_buffer_name(a->cfg.video_buffer), vcap);
        break;
    case SR_VIDEO_CACHE:
        pf_strlcpy(label, "Buffer size", lcap);
        snprintf(value, vcap, "%s (SD)",
                 option_label(&settings_video_caches, a->cfg.video_cache_mb));
        break;
    case SR_BUTTON_REPEAT:
        pf_strlcpy(label, "Button press repeat", lcap);
        pf_strlcpy(value, option_label(&settings_button_repeats,
                                       a->cfg.button_repeat_ms), vcap);
        break;
    case SR_AUTOPLAY:
        pf_strlcpy(label, "Autoplay next episode", lcap);
        pf_strlcpy(value, a->cfg.autoplay_next ? "On" : "Off", vcap);
        break;
    case SR_CPU:
        pf_strlcpy(label, "CPU clock", lcap);
        snprintf(value, vcap, "%d MHz", port_cpu_mhz());
        break;
    case SR_LOGGING:
        pf_strlcpy(label, "Logging", lcap);
        pf_strlcpy(value, a->cfg.logging ? "On" : "Off", vcap);
        break;
    case SR_DEBUG:
        pf_strlcpy(label, "Debug overlay", lcap);
        pf_strlcpy(value, a->cfg.debug_overlay ? "On" : "Off", vcap);
        break;
    case SR_CACHE:
        pf_strlcpy(label, "Poster cache", lcap);
        snprintf(value, vcap, "%s (restart)",
                 option_label(&settings_poster_caches, a->cfg.cache_mb));
        break;
    case SR_PRELOAD:
        pf_strlcpy(label, "Preload posters", lcap);
        if (st.preload_active) {
            if (st.preload_total > 0)
                snprintf(value, vcap, "%d / %d", st.preload_done,
                         st.preload_total);
            else pf_strlcpy(value, "Starting...", vcap);
        } else if (st.preload_total > 0 && st.preload_done >= st.preload_total) {
            snprintf(value, vcap, "Done · %d", st.preload_done);
        } else if (st.preload_total > 0) {
            snprintf(value, vcap, "Stopped · %d / %d", st.preload_done,
                     st.preload_total);
        } else {
            pf_strlcpy(value, UI_BTN_CROSS, vcap);
        }
        break;
    case SR_CLEAR_CACHE:
        pf_strlcpy(label, "Clear poster cache", lcap);
        pf_strlcpy(value, UI_BTN_CROSS, vcap);
        break;
    case SR_UPDATE:
        pf_strlcpy(label, "Software update", lcap);
        pf_strlcpy(value, "installed " PF_VERSION, vcap);
        break;
    case SR_DIAG:
        pf_strlcpy(label, "Diagnostics", lcap);
        pf_strlcpy(value, ">", vcap);
        break;
    case SR_QUIT:
        pf_strlcpy(label, "Quit Aglantha", lcap);
        pf_strlcpy(value, UI_BTN_CROSS, vcap);
        break;
    case SR_BACK:
        pf_strlcpy(label, "Back", lcap);
        pf_strlcpy(value, UI_BTN_CIRCLE, vcap);
        break;
    default:
        break;
    }
    (void)p;
}

static int settings_is_cycle(int row)
{
    return (row >= SR_THEME && row <= SR_DEBUG) || row == SR_CACHE ||
           row == SR_VPN;
}

static void settings_apply_font(App *a, int index)
{
    int steps = g_font_files_count + 1;
    if (steps < 1) steps = 1;
    if (index < 0 || index >= steps) index = 0;
    if (index == 0) {
        a->cfg.ui_font[0] = 0;
        font_select("");
    } else {
        pf_strlcpy(a->cfg.ui_font, g_font_files[index - 1],
                   sizeof(a->cfg.ui_font));
        if (font_select(a->cfg.ui_font) != 0) {
            a->cfg.ui_font[0] = 0;
            font_select("");
            app_toast(a, "Font unavailable", 1);
        }
    }
}

static void settings_cycle(App *a, int row, int dir)
{
    int i;
    switch (row) {
    case SR_THEME:
        cycle_index(&a->cfg.theme, PF_THEME_COUNT, dir);
        break;
    case SR_UI_SIZE:
        cycle_index(&a->cfg.ui_size,
                    settings_option_count(&settings_ui_sizes), dir);
        app_apply_ui_scale(a);
        break;
    case SR_FONT:
        i = settings_font_index(a);
        i = (i + dir + g_font_files_count + 1) % (g_font_files_count + 1);
        settings_apply_font(a, i);
        break;
    case SR_HOME_LIBS: a->cfg.home_libraries = !a->cfg.home_libraries; break;
    case SR_HOME_RESUME: a->cfg.home_resume = !a->cfg.home_resume; break;
    case SR_HOME_NEXTUP: a->cfg.home_nextup = !a->cfg.home_nextup; break;
    case SR_HOME_LATEST: a->cfg.home_latest = !a->cfg.home_latest; break;
    case SR_SORT: cycle_index(&a->cfg.sort_mode, PF_SORT_COUNT, dir); break;
    case SR_FILTER: cycle_index(&a->cfg.filter_mode, PF_FILTER_COUNT, dir); break;
    case SR_LIB_TITLES: a->cfg.library_titles = !a->cfg.library_titles; break;
    case SR_LIB_VIEW: a->cfg.library_view = !a->cfg.library_view; break;
    case SR_AUDIO: {
        int count = settings_lang_count(&settings_audio_langs);
        i = settings_lang_index(&settings_audio_langs, a->cfg.audio_lang);
        if (count > 0) {
            i = (i + dir + count) % count;
            pf_strlcpy(a->cfg.audio_lang,
                       settings_lang_code(&settings_audio_langs, i),
                       sizeof(a->cfg.audio_lang));
        }
        break;
    }
    case SR_BOOST:
        for (i = 0; i < PF_AUDIO_BOOST_COUNT; i++)
            if (pf_audio_boost_steps[i] == a->cfg.audio_boost_db) break;
        if (i == PF_AUDIO_BOOST_COUNT) i = 0;
        i = (i + dir + PF_AUDIO_BOOST_COUNT) % PF_AUDIO_BOOST_COUNT;
        a->cfg.audio_boost_db = pf_audio_boost_steps[i];
        port_audio_set_boost_db(a->cfg.audio_boost_db);
        break;
    case SR_SUBS: {
        int count = settings_lang_count(&settings_sub_langs);
        i = settings_lang_index(&settings_sub_langs, a->cfg.sub_lang);
        if (count > 0) {
            i = (i + dir + count) % count;
            pf_strlcpy(a->cfg.sub_lang,
                       settings_lang_code(&settings_sub_langs, i),
                       sizeof(a->cfg.sub_lang));
        }
        break;
    }
    case SR_SUB_RENDER:
        cycle_index(&a->cfg.sub_render, PF_SUB_RENDER_COUNT, dir);
        break;
    case SR_SUB_SIZE:
        cycle_index(&a->cfg.sub_size, PF_SUB_SIZE_COUNT, dir);
        break;
    case SR_SUB_POS:
        cycle_index(&a->cfg.sub_position, PF_SUB_POS_COUNT, dir);
        break;
    case SR_SUB_OUTLINE:
        a->cfg.sub_outline = !a->cfg.sub_outline;
        break;
    case SR_SUB_BG:
        a->cfg.sub_background = !a->cfg.sub_background;
        break;
    case SR_SUB_DELAY:
        a->cfg.sub_delay_ms = settings_option_cycle(&settings_sub_delays,
                                                    a->cfg.sub_delay_ms, dir);
        break;
    case SR_BITRATE:
        a->cfg.bitrate_kbps = settings_option_cycle(&settings_bitrates,
                                                    a->cfg.bitrate_kbps, dir);
        break;
    case SR_VIDEO_BUFFER:
        a->cfg.video_buffer = a->cfg.video_buffer == PF_BUFFER_SD
            ? PF_BUFFER_RAM : PF_BUFFER_SD;
        break;
    case SR_VIDEO_CACHE:
        a->cfg.video_cache_mb = settings_option_cycle(&settings_video_caches,
                                                      a->cfg.video_cache_mb,
                                                      dir);
        break;
    case SR_BUTTON_REPEAT:
        a->cfg.button_repeat_ms =
            settings_option_cycle(&settings_button_repeats,
                                  a->cfg.button_repeat_ms, dir);
        break;
    case SR_AUTOPLAY:
        a->cfg.autoplay_next = !a->cfg.autoplay_next;
        break;
    case SR_CPU:
        a->cfg.cpu_mhz = settings_option_cycle(&settings_cpu_speeds,
                                               a->cfg.cpu_mhz, dir);
        port_cpu_set(a->cfg.cpu_mhz);
        break;
    case SR_LOGGING:
        a->cfg.logging = !a->cfg.logging;
        pf_log_set_enabled(a->cfg.logging);
        break;
    case SR_DEBUG:
        a->cfg.debug_overlay = !a->cfg.debug_overlay;
        a->debug_rate_at = 0;
        break;
    case SR_CACHE:
        a->cfg.cache_mb = settings_option_cycle(&settings_poster_caches,
                                                a->cfg.cache_mb, dir);
        break;
    case SR_VPN:
        a->cfg.vpn_enabled = !a->cfg.vpn_enabled;
        a->cfg.dirty = 1;
        app_apply_settings(a, 0);
        if (a->worker) nw_request_vpn(a->worker);
        app_toast(a, a->cfg.vpn_enabled
                        ? "VPN starting; using wireguard.conf"
                        : "VPN off; using local Wi-Fi", 0);
        break;
    default:
        return;
    }
    a->cfg.dirty = 1;
}

static void settings_activate(App *a, int row)
{
    switch (row) {
    case SR_HOST: app_begin_edit(a, APP_EDIT_HOST); break;
    case SR_PORT: app_begin_edit(a, APP_EDIT_PORT); break;
    case SR_USER: app_begin_edit(a, APP_EDIT_USER); break;
    case SR_PASSWORD: app_begin_edit(a, APP_EDIT_PASSWORD); break;
    case SR_DEVICE: app_begin_edit(a, APP_EDIT_DEVICE); break;
    case SR_SIGNIN:
        app_apply_settings(a, 1);
        app_sign_in(a);
        app_toast(a, "Signing in...", 0);
        break;
    case SR_NETWORK:
        app_open_netconf(a);
        break;
    case SR_VPN_PROFILE:
    case SR_VPN_DETAILS: {
        Page *p = app_push(a, PAGE_VPN, "VPN");
        app_enter_page(a, p);
        break;
    }
    case SR_BANDWIDTH:
        if (a->bw_state == APP_BW_DONE && a->bw_suggested_kbps > 0) {
            if (a->cfg.bitrate_kbps == a->bw_suggested_kbps)
                app_toast(a, "Already using the suggested bitrate", 0);
            else
                app_confirm_bandwidth(a);
        } else {
            app_start_bandwidth(a);
        }
        break;
    case SR_PRELOAD: {
        NwStats st;
        if (!a->worker) break;
        memset(&st, 0, sizeof(st));
        nw_get_stats(a->worker, &st);
        nw_preload_toggle(a->worker);
        app_toast(a, st.preload_active
                        ? "Poster preload stopped"
                        : "Preloading posters; press Cross again to stop", 0);
        break;
    }
    case SR_CLEAR_CACHE:
        if (a->worker) nw_request_clear_cache(a->worker);
        app_toast(a, "Clearing poster cache", 0);
        break;
    case SR_UPDATE: {
        Page *p = app_push(a, PAGE_UPDATE, "Software update");
        app_enter_page(a, p);
        break;
    }
    case SR_DIAG: {
        Page *p = app_push(a, PAGE_DIAGNOSTICS, "Diagnostics");
        app_enter_page(a, p);
        break;
    }
    case SR_QUIT:
        a->quit_after_save = 1;
        break;
    case SR_BACK:
        app_pop(a);
        break;
    default:
        if (settings_is_cycle(row)) settings_cycle(a, row, 1);
        break;
    }
    a->cfg.dirty = 1;
}

void page_settings_enter(App *a)
{
    Page *p = app_page(a);
    settings_scan_fonts();
    a->settings_scroll = 0;
    a->settings_tab_from = a->settings_tab;
    a->settings_tab_at = 0;
    a->settings_focus_from = p ? p->detail_focus : 0;
    a->settings_focus_at = 0;
}

static int circle_dx(int radius, int dy)
{
    int limit = radius * radius - dy * dy;
    int dx = 0;
    if (limit < 0) return 0;
    while ((dx + 1) * (dx + 1) <= limit) dx++;
    return dx;
}

static void settings_draw_pill(int x, int y, int w, int h, uint16_t color)
{
    /* Round the two ends so a short switch looks like an iOS/Android pill. */
    static const uint8_t cap[8] = { 5, 3, 2, 1, 1, 0, 0, 0 };
    int i;
    for (i = 0; i < h; i++) {
        int d = i < h / 2 ? i : h - 1 - i;
        int inset = d < (int)PF_ARRAY_LEN(cap) ? cap[d] : 0;
        port_rect(x + inset, y + i, w - inset * 2, 1, color);
    }
}

static void settings_draw_toggle(const Theme *t, int x, int y, int on,
                                 int focused)
{
    uint16_t fill = on ? t->accent : t->bar_bg;
    uint16_t knob = on ? t->on_accent : (focused ? t->accent : t->text_faint);
    int h = ui_metrics()->toggle_h;
    int cx = on ? x + TOGGLE_W - 8 : x + 8;
    int cy = y + h / 2;
    int dy, radius = 6;
    if (!on && focused)
        settings_draw_pill(x - 1, y - 1, TOGGLE_W + 2, h + 2,
                           t->accent_dim);
    settings_draw_pill(x, y, TOGGLE_W, h, fill);
    for (dy = -radius; dy < radius; dy++) {
        int dx = circle_dx(radius, dy);
        port_rect(cx - dx, cy + dy, dx * 2, 1, knob);
    }
}

static void settings_draw_slider(const Theme *t, int y, int row_h, int steps,
                                 int index, int focused)
{
    int i, tx;
    int x = SLIDER_X;
    int w = SLIDER_W;
    int cy = y + row_h / 2;
    if (steps < 2) steps = 2;
    if (index < 0) index = 0;
    if (index >= steps) index = steps - 1;
    tx = x + (w - 1) * index / (steps - 1);

    port_rect(x, cy, w, 2, t->bar_bg);
    port_rect(x, cy, tx - x + 1, 2, focused ? t->accent_dim : t->panel_hi);
    if (steps <= 8) {
        for (i = 0; i < steps; i++) {
            int px = x + (w - 1) * i / (steps - 1);
            port_rect(px, cy + 3, 1, 2, t->text_faint);
        }
    }
    port_rect(tx - 2, cy - 3, 5, 7, focused ? t->accent : t->text_faint);
}

static void settings_draw_vpn_stats(App *a, const Theme *t, int top)
{
    NwStats st;
    int x = UI_MARGIN;
    int w = PORT_SCREEN_W - UI_MARGIN * 2;
    int bottom = PORT_SCREEN_H - UI_FOOTER_H - 2;
    int title_h = text_line_height(1);
    int line_h = title_h > 12 ? title_h - 4 : 8;
    int h = title_h + line_h * 2 + 2;
    char line[220], rx[32], tx[32];
    uint32_t now = port_now_ms();
    if (top + h > bottom) return;
    memset(&st, 0, sizeof(st));
    if (a->worker) nw_get_stats(a->worker, &st);
    ui_panel(t, x, top, w, h, t->panel, t->accent_dim);
    if (!st.vpn_enabled) {
        pf_strlcpy(line, "VPN is off", sizeof(line));
    } else if (st.vpn.endpoint_host[0]) {
        snprintf(line, sizeof(line), "Endpoint %s:%d", st.vpn.endpoint_host,
                 st.vpn.endpoint_port);
    } else {
        pf_strlcpy(line, "No endpoint configured", sizeof(line));
    }
    text_draw_max(x + 8, top + 3, line, 1, t->text_dim, w - 16);
    pf_format_size(rx, sizeof(rx), st.vpn.rx_bytes);
    pf_format_size(tx, sizeof(tx), st.vpn.tx_bytes);
    if (st.vpn_up) {
        uint32_t hs = st.vpn.handshake_ms
                    ? (now - st.vpn.handshake_ms) / 1000u : 0;
        snprintf(line, sizeof(line), "RX %s · TX %s · handshake %lus", rx, tx,
                 (unsigned long)hs);
        text_draw_max(x + 8, top + 3 + line_h, line, 1, t->good, w - 16);
    } else if (st.vpn_error[0]) {
        text_draw_max(x + 8, top + 3 + line_h, st.vpn_error, 1, t->bad, w - 16);
    } else {
        snprintf(line, sizeof(line), "RX %s · TX %s · %s", rx, tx,
                 st.vpn_state[0] ? st.vpn_state : "idle");
        text_draw_max(x + 8, top + 3 + line_h, line, 1, t->text_dim, w - 16);
    }
}

static void settings_draw_tabs(App *a, int tab)
{
    const Theme *t = app_theme(a);
    int xs[TAB_COUNT], ws[TAB_COUNT];
    int i, x = UI_MARGIN;
    int tab_h = ui_metrics()->tab_h;
    /* The pill has to fit the scaled line box, not a fixed inset: at the
     * small scales tab_h - 4 is shorter than the text and the label hangs
     * out of the bottom. */
    int by = UI_HEADER_H + 1;
    int bh = tab_h - 2;
    int ty;
    int from = a->settings_tab_from;
    int pct = ui_ease(ui_anim_pct(a->settings_tab_at, 140));
    int px, pw;

    if (from < 0 || from >= TAB_COUNT) from = tab;
    for (i = 0; i < TAB_COUNT; i++) {
        ws[i] = text_width(settings_tabs[i].name, 1) + 22;
        xs[i] = x;
        x += ws[i];
    }
    px = xs[from] + (xs[tab] - xs[from]) * pct / 100;
    pw = ws[from] + (ws[tab] - ws[from]) * pct / 100;
    ty = by + (bh - text_line_height(1)) / 2;
    ui_gradient_v(0, UI_HEADER_H, PORT_SCREEN_W, tab_h, t->bg_alt,
                  ui_mix(t->bg_alt, t->bg, 1, 2));
    ui_round_rect(px, by, pw, bh, 3, t->accent_dim);
    ui_gradient_round(px + 1, by + 1, pw - 2, bh - 2, 2,
                      ui_mix(t->panel_hi, 0xFFFF, 1, 8), t->panel);
    port_rect(px + 5, by + bh - 3, pw - 10, 2, t->accent);
    for (i = 0; i < TAB_COUNT; i++) {
        text_draw(xs[i] + 11, ty, settings_tabs[i].name, 1,
                  i == tab ? t->text : t->text_dim);
    }
    port_rect(0, UI_HEADER_H + tab_h - 1, PORT_SCREEN_W, 1, t->panel);
}

void page_settings_draw(App *a)
{
    const Theme *t = app_theme(a);
    Page *p = app_page(a);
    int i, first, tab, rows, row_h, visible, rows_y;
    char right[128];
    if (!p) return;

    snprintf(right, sizeof(right), "%s%s%s",
             a->cfg.conn.user[0] ? a->cfg.conn.user : "no account",
             a->cfg.conn.server_name[0] ? " @ " : "",
             a->cfg.conn.server_name);
    ui_header(t, "Settings", right);
    tab = active_tab(a);
    rows = active_rows(a);
    settings_draw_tabs(a, tab);
    row_h = ui_metrics()->row_h;
    visible = settings_visible_rows();
    rows_y = settings_rows_y();

    if (p->detail_focus >= rows) p->detail_focus = rows - 1;
    if (p->detail_focus < 0) p->detail_focus = 0;
    first = p->detail_focus - 3;
    if (first > rows - visible) first = rows - visible;
    if (first < 0) first = 0;
    a->settings_scroll = first;

    {
        int from = a->settings_focus_from;
        int pct = ui_ease(ui_anim_pct(a->settings_focus_at, 90));
        int fy;
        int hy;
        if (from < first || from >= first + visible || a->settings_focus_at == 0)
            fy = p->detail_focus;
        else
            fy = from + (p->detail_focus - from) * pct / 100;
        hy = rows_y + (fy - first) * row_h;
        ui_gradient_round(4, hy + 1, PORT_SCREEN_W - 8, row_h - 2, 3,
                          ui_mix(t->panel_hi, t->accent, 1, 10), t->panel_hi);
        ui_round_rect(4, hy + 2, 3, row_h - 4, 2, t->accent);
    }
    for (i = 0; i < visible && first + i < rows; i++) {
        int row = active_row(a, first + i);
        int y = rows_y + i * row_h;
        char label[96], value[160];
        int focused = first + i == p->detail_focus;
        settings_info(a, row, label, sizeof(label), value, sizeof(value));
        text_draw(12, y + 4, label, 1, focused ? t->text : t->text_dim);
        {
            int steps = 0, index = 0;
            int slider = settings_slider(a, row, &steps, &index);
            char v[160];
            uint16_t vcol = focused ? t->accent : t->text_dim;
            text_ellipsize(v, sizeof(v), value, 200, 1);
            if (slider && steps == 2) {
                int w = text_width(v, 1);
                text_draw(TOGGLE_X - 8 - w, y + 4, v, 1, vcol);
                settings_draw_toggle(t, TOGGLE_X,
                                     y + (row_h - ui_metrics()->toggle_h) / 2,
                                     index, focused);
            } else {
                int w = text_width(v, 1);
                text_draw(468 - w, y + 4, v, 1, vcol);
                if (slider)
                    settings_draw_slider(t, y, row_h, steps, index, focused);
            }
        }
    }
    ui_scrollbar(t, PORT_SCREEN_W - 4, rows_y, visible * row_h, first,
                 rows, visible);
    if (a->auth_state == LOADING) {
        text_draw(PORT_SCREEN_W - 96, UI_HEADER_H + 4, "Signing in...", 1, t->accent);
    }
    if (tab == TAB_NETWORK)
        settings_draw_vpn_stats(a, t, rows_y + rows * row_h + 4);
    if (active_row(a, p->detail_focus) == SR_BANDWIDTH)
        ui_footer2(t, UI_BTN_CROSS " Run/Apply  " UI_BTN_SQUARE " Retest  "
                      UI_BTN_L UI_BTN_R,
                   UI_BTN_SELECT " Back");
    else
        ui_footer2(t, UI_BTN_CROSS " Change  " UI_BTN_L UI_BTN_R " Tabs",
                   UI_BTN_SELECT " Back");
}

void page_settings_input(App *a, PfKey key)
{
    Page *p = app_page(a);
    int rows;
    if (!p) return;
    rows = active_rows(a);
    if (key == PFK_L || key == PFK_R) {
        int tab = active_tab(a);
        a->settings_tab_from = tab;
        a->settings_tab_at = port_now_ms();
        tab = key == PFK_R ? (tab + 1) % TAB_COUNT
                           : (tab + TAB_COUNT - 1) % TAB_COUNT;
        a->settings_tab = tab;
        p->detail_focus = 0;
        a->settings_focus_from = 0;
        a->settings_focus_at = 0;
        a->settings_scroll = 0;
        return;
    }
    if (p->detail_focus >= rows) p->detail_focus = rows - 1;
    if (p->detail_focus < 0) p->detail_focus = 0;
    if (rows <= 0) return;
    if (key == PFK_UP) {
        a->settings_focus_from = p->detail_focus;
        a->settings_focus_at = port_now_ms();
        p->detail_focus = (p->detail_focus + rows - 1) % rows;
        return;
    }
    if (key == PFK_DOWN) {
        a->settings_focus_from = p->detail_focus;
        a->settings_focus_at = port_now_ms();
        p->detail_focus = (p->detail_focus + 1) % rows;
        return;
    }
    if (key == PFK_LEFT || key == PFK_RIGHT) {
        int row = active_row(a, p->detail_focus);
        if (settings_is_cycle(row))
            settings_cycle(a, row, key == PFK_RIGHT ? 1 : -1);
        return;
    }
    if (key == PFK_SQUARE && active_row(a, p->detail_focus) == SR_BANDWIDTH) {
        app_start_bandwidth(a);
        return;
    }
    if (key == PFK_CROSS) {
        settings_activate(a, active_row(a, p->detail_focus));
        return;
    }
}
