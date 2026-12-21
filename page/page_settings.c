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

static int active_tab(const App *a)
{
    int tab = a->settings_tab;
    return tab >= 0 && tab < TAB_COUNT ? tab : 0;
}

static int settings_visible_libraries(const App *a)
{
    int i, n = 0;
    for (i = 0; i < a->home.library_count && i < PF_HOME_ITEMS; i++)
        if (settings_library_visible(&a->cfg, a->home.libraries[i].id)) n++;
    return n;
}

static int settings_recent_libraries(const App *a)
{
    int i, n = 0;
    for (i = 0; i < a->home.library_count && i < PF_HOME_ITEMS; i++)
        if (settings_library_recent_shown(&a->cfg, a->home.libraries[i].id))
            n++;
    return n;
}

static int settings_lib_menu_rows(const App *a, int menu, int *rows, int cap)
{
    int i, n = 0;
    for (i = 0; i < a->home.library_count && i < PF_HOME_ITEMS; i++) {
        const Item *lib = &a->home.libraries[i];
        if (menu == 2 && !settings_library_visible(&a->cfg, lib->id))
            continue;
        if (n < cap) rows[n] = i;
        n++;
    }
    return n;
}

static int settings_vpn_stats_h(void)
{
    int title_h = text_line_height(1);
    int line_h = title_h > 12 ? title_h - 4 : 8;
    return title_h + line_h * 2 + 2;
}

static int settings_visible_rows(const App *a)
{
    const UiMetrics *m = ui_metrics();
    int avail = PORT_SCREEN_H - m->footer_h - settings_rows_y();
    if (active_tab(a) == TAB_NETWORK)
        avail -= settings_vpn_stats_h() + 4;
    {
        int rows = avail / m->row_h;
        return rows > 0 ? rows : 1;
    }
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
    if (pf_streq_ci(name, font_default_name())) return;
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
    if (!a->cfg.ui_font[0] ||
        pf_streq_ci(a->cfg.ui_font, font_default_name()))
        return 0;
    for (i = 0; i < g_font_files_count; i++)
        if (!strcmp(g_font_files[i], a->cfg.ui_font)) return i + 1;
    return 0;
}

int page_settings_font_choice_count(void)
{
    settings_scan_fonts();
    return g_font_files_count + 1;
}

const char *page_settings_font_choice(int index)
{
    if (index <= 0) return "";
    settings_scan_fonts();
    if (index > g_font_files_count) return "";
    return g_font_files[index - 1];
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
    case SR_HOME_LATEST:
        return 0;
    case SR_HOME_RESUME:
        *steps = 2; *index = a->cfg.home_resume ? 1 : 0; return 1;
    case SR_HOME_NEXTUP:
        *steps = 2; *index = a->cfg.home_nextup ? 1 : 0; return 1;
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
        if (settings_font_index(a) > 0)
            font_label(a->cfg.ui_font, value, vcap);
        else
            pf_strlcpy(value, "DejaVu Sans", vcap);
        break;
    case SR_HOME_LIBS:
        pf_strlcpy(label, "Visible libraries", lcap);
        snprintf(value, vcap, "%d/%d >", settings_visible_libraries(a),
                 a->home.library_count);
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
        snprintf(value, vcap, "%d/%d >", settings_recent_libraries(a),
                 a->home.library_count);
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
    case SR_HOME_RESUME: a->cfg.home_resume = !a->cfg.home_resume; break;
    case SR_HOME_NEXTUP: a->cfg.home_nextup = !a->cfg.home_nextup; break;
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
    case SR_HOME_LIBS:
        a->settings_lib_menu = 1;
        a->settings_lib_focus = 0;
        a->settings_lib_scroll = 0;
        return;
    case SR_HOME_LATEST:
        a->settings_lib_menu = 2;
        a->settings_lib_focus = 0;
        a->settings_lib_scroll = 0;
        return;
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
    a->settings_tab_focus = 0;
    a->settings_focus_from = p ? p->detail_focus : 0;
    a->settings_focus_at = 0;
    a->settings_lib_menu = 0;
    a->settings_lib_focus = 0;
    a->settings_lib_scroll = 0;
}

static void settings_draw_toggle(const Theme *t, int x, int y, int on,
                                 int focused)
{
    int h = ui_metrics()->toggle_h;
    ui_toggle(t, x, y, TOGGLE_W, h, on, focused);
}

static void settings_draw_slider(const Theme *t, int y, int row_h, int steps,
                                 int index, int focused)
{
    ui_slider(t, SLIDER_X, y + row_h / 2, SLIDER_W, steps, index, focused);
}

static void settings_draw_vpn_stats(App *a, const Theme *t)
{
    NwStats st;
    int x = UI_MARGIN;
    int w = PORT_SCREEN_W - UI_MARGIN * 2;
    int bottom = PORT_SCREEN_H - UI_FOOTER_H - 2;
    int title_h = text_line_height(1);
    int line_h = title_h > 12 ? title_h - 4 : 8;
    int h = settings_vpn_stats_h();
    int top = bottom - h;
    char line[220], rx[32], tx[32];
    uint32_t now = port_now_ms();
    if (top < 0) return;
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
    const char *names[TAB_COUNT];
    int tab_h = ui_metrics()->tab_h;
    int i;
    for (i = 0; i < TAB_COUNT; i++) names[i] = settings_tabs[i].name;
    ui_tabs_ex(t, UI_MARGIN, UI_HEADER_H + 1, PORT_SCREEN_W - UI_MARGIN * 2,
               tab_h + 2, names, TAB_COUNT, tab,
               a->settings_tab_focus ? 1 : 0);
    port_rect(0, UI_HEADER_H + tab_h + 3, PORT_SCREEN_W, 1, t->panel);
}

static void settings_draw_lib_menu(App *a, const Theme *t)
{
    int idx[PF_HOME_ITEMS];
    int menu = a->settings_lib_menu;
    int rows = settings_lib_menu_rows(a, menu, idx, PF_HOME_ITEMS);
    int row_h = ui_metrics()->row_h;
    int y0 = ui_metrics()->body_y + 12;
    int hint_h = text_wrap_line_height(1) * 2 + 8;
    int avail = PORT_SCREEN_H - ui_metrics()->footer_h - y0 - hint_h;
    int visible = avail / row_h;
    int first, i, list_rows;
    const char *hint, *title;
    char right[32];

    if (visible < 1) visible = 1;
    if (rows <= 0) {
        a->settings_lib_focus = 0;
        a->settings_lib_scroll = 0;
    } else {
        if (a->settings_lib_focus >= rows) a->settings_lib_focus = rows - 1;
        if (a->settings_lib_focus < 0) a->settings_lib_focus = 0;
    }
    first = a->settings_lib_scroll;
    if (a->settings_lib_focus < first) first = a->settings_lib_focus;
    if (rows > 0 && a->settings_lib_focus >= first + visible)
        first = a->settings_lib_focus - visible + 1;
    if (first > rows - visible) first = rows - visible;
    if (first < 0) first = 0;
    a->settings_lib_scroll = first;

    snprintf(right, sizeof(right), "%d/%d",
             menu == 1 ? settings_visible_libraries(a)
                       : settings_recent_libraries(a),
             a->home.library_count);
    title = menu == 1 ? "Visible libraries" : "Home: recently added";
    hint = menu == 1
        ? "Hidden libraries are removed from Home, including their Recently added lane."
        : "Choose which libraries get a Recently added lane on Home.";
    ui_header(t, title, right);

    if (rows <= 0)
        text_draw_center(UI_MARGIN, y0 + row_h,
                         PORT_SCREEN_W - UI_MARGIN * 2,
                         menu == 1 ? "No libraries found"
                                   : "No visible libraries", 1, t->text_dim);
    for (i = 0; i < visible && first + i < rows; i++) {
        const Item *lib = &a->home.libraries[idx[first + i]];
        int y = y0 + i * row_h;
        int ty = y + (row_h - text_line_height(1)) / 2;
        int focused = first + i == a->settings_lib_focus;
        int on = menu == 1 ? settings_library_visible(&a->cfg, lib->id)
                           : settings_library_recent_shown(&a->cfg, lib->id);
        const char *val = on ? "Shown" : "Hidden";
        int vw = text_width(val, 1);
        int maxw = TOGGLE_X - 18 - 12 - text_width("Hidden", 1);
        char name[PF_NAME_MAX];
        if (maxw < 8) maxw = 8;
        text_ellipsize(name, sizeof(name), lib->name, maxw, 1);
        if (focused)
            ui_row_focus(t, 6, y, PORT_SCREEN_W - 12, row_h - 2, 1);
        text_draw(18, ty, name, 1, focused ? t->text : t->text_dim);
        text_draw(TOGGLE_X - 8 - vw, ty, val, 1,
                  focused ? t->accent : t->text_dim);
        settings_draw_toggle(t, TOGGLE_X,
                             y + (row_h - ui_metrics()->toggle_h) / 2,
                             on, focused);
        port_rect_alpha(16, y + row_h - 1, PORT_SCREEN_W - 32, 1, t->text, 22);
    }
    if (rows > visible)
        ui_scrollbar(t, PORT_SCREEN_W - 4, y0, visible * row_h, first,
                     rows, visible);
    if (rows > 0) {
        list_rows = rows < visible ? rows : visible;
        text_draw_wrapped(18, y0 + list_rows * row_h + 6,
                          PORT_SCREEN_W - 36, 1, t->text_dim, hint, 2);
        ui_footer2(t, UI_BTN_CROSS " Toggle  " UI_BTN_UP UI_BTN_DOWN " Move",
                   UI_BTN_CIRCLE " Back");
    } else {
        ui_footer2(t, UI_BTN_CIRCLE " Back", NULL);
    }
}

void page_settings_draw(App *a)
{
    const Theme *t = app_theme(a);
    Page *p = app_page(a);
    int i, first, tab, rows, row_h, visible, rows_y;
    char right[128];
    if (!p) return;
    if (a->settings_lib_menu) {
        settings_draw_lib_menu(a, t);
        return;
    }

    snprintf(right, sizeof(right), "%s%s%s",
             a->cfg.conn.user[0] ? a->cfg.conn.user : "no account",
             a->cfg.conn.server_name[0] ? " @ " : "",
             a->cfg.conn.server_name);
    ui_header(t, "Settings", right);
    tab = active_tab(a);
    rows = active_rows(a);
    settings_draw_tabs(a, tab);
    row_h = ui_metrics()->row_h;
    visible = settings_visible_rows(a);
    rows_y = settings_rows_y();

    if (p->detail_focus >= rows) p->detail_focus = rows - 1;
    if (p->detail_focus < 0) p->detail_focus = 0;
    first = p->detail_focus - 3;
    if (first > rows - visible) first = rows - visible;
    if (first < 0) first = 0;
    a->settings_scroll = first;

    if (!a->settings_tab_focus) {
        int from = a->settings_focus_from;
        int pct = ui_ease(ui_anim_pct(a->settings_focus_at, 90));
        int fy;
        int hy;
        if (from < first || from >= first + visible || a->settings_focus_at == 0)
            fy = p->detail_focus;
        else
            fy = from + (p->detail_focus - from) * pct / 100;
        hy = rows_y + (fy - first) * row_h;
        ui_row_focus(t, 6, hy, PORT_SCREEN_W - 12, row_h - 2, 1);
    }
    for (i = 0; i < visible && first + i < rows; i++) {
        int row = active_row(a, first + i);
        int y = rows_y + i * row_h;
        int ty = y + (row_h - text_line_height(1)) / 2;
        char label[96], value[160];
        int focused = !a->settings_tab_focus &&
                      first + i == p->detail_focus;
        settings_info(a, row, label, sizeof(label), value, sizeof(value));
        text_draw(18, ty, label, 1, focused ? t->text : t->text_dim);
        {
            int steps = 0, index = 0;
            int slider = settings_slider(a, row, &steps, &index);
            char v[160];
            uint16_t vcol = focused ? t->accent : t->text_dim;
            text_ellipsize(v, sizeof(v), value, 200, 1);
            if (slider && steps == 2) {
                int w = text_width(v, 1);
                text_draw(TOGGLE_X - 8 - w, ty, v, 1, vcol);
                settings_draw_toggle(t, TOGGLE_X,
                                     y + (row_h - ui_metrics()->toggle_h) / 2,
                                     index, focused);
            } else {
                int w = text_width(v, 1);
                text_draw(468 - w, ty, v, 1, vcol);
                if (slider)
                    settings_draw_slider(t, y, row_h, steps, index, focused);
            }
        }
        port_rect_alpha(16, y + row_h - 1, PORT_SCREEN_W - 32, 1, t->text, 22);
    }
    ui_scrollbar(t, PORT_SCREEN_W - 4, rows_y, visible * row_h, first,
                 rows, visible);
    if (a->auth_state == LOADING) {
        text_draw(PORT_SCREEN_W - 96, UI_HEADER_H + 4, "Signing in...", 1, t->accent);
    }
    if (tab == TAB_NETWORK)
        settings_draw_vpn_stats(a, t);
    if (a->settings_tab_focus) {
        ui_footer2(t, UI_BTN_LEFT UI_BTN_RIGHT " Switch  " UI_BTN_DOWN
                      " Rows  " UI_BTN_CROSS " Open",
                   UI_BTN_CIRCLE " Back");
    } else if (active_row(a, p->detail_focus) == SR_BANDWIDTH)
        ui_footer2(t, UI_BTN_CROSS " Run/Apply  " UI_BTN_SQUARE " Retest  "
                      UI_BTN_UP " Tabs  " UI_BTN_L UI_BTN_R,
                   UI_BTN_SELECT " Back");
    else
        ui_footer2(t, UI_BTN_CROSS " Change  " UI_BTN_UP " Tabs  "
                      UI_BTN_L UI_BTN_R " Tabs",
                   UI_BTN_SELECT " Back");
}

static void settings_switch_tab(App *a, Page *p, int dir)
{
    int tab = active_tab(a);
    tab = (tab + dir + TAB_COUNT) % TAB_COUNT;
    a->settings_tab = tab;
    p->detail_focus = 0;
    a->settings_focus_from = 0;
    a->settings_focus_at = 0;
    a->settings_scroll = 0;
}

void page_settings_input(App *a, PfKey key)
{
    Page *p = app_page(a);
    int rows;
    if (!p) return;
    if (a->settings_lib_menu) {
        int idx[PF_HOME_ITEMS];
        int menu = a->settings_lib_menu;
        int count = settings_lib_menu_rows(a, menu, idx, PF_HOME_ITEMS);
        if (key == PFK_CIRCLE) {
            a->settings_lib_menu = 0;
            return;
        }
        if (count <= 0) return;
        if (a->settings_lib_focus >= count) a->settings_lib_focus = count - 1;
        if (a->settings_lib_focus < 0) a->settings_lib_focus = 0;
        if (key == PFK_UP) {
            a->settings_lib_focus =
                (a->settings_lib_focus + count - 1) % count;
            return;
        }
        if (key == PFK_DOWN) {
            a->settings_lib_focus = (a->settings_lib_focus + 1) % count;
            return;
        }
        if (key == PFK_CROSS) {
            const char *id =
                a->home.libraries[idx[a->settings_lib_focus]].id;
            if (menu == 1)
                settings_library_set_visible(&a->cfg, id,
                    !settings_library_visible(&a->cfg, id));
            else
                settings_library_set_recent(&a->cfg, id,
                    !settings_library_recent_shown(&a->cfg, id));
            return;
        }
        return;
    }
    rows = active_rows(a);
    if (a->settings_tab_focus) {
        if (key == PFK_LEFT || key == PFK_L) {
            settings_switch_tab(a, p, -1);
            return;
        }
        if (key == PFK_RIGHT || key == PFK_R) {
            settings_switch_tab(a, p, 1);
            return;
        }
        if (key == PFK_DOWN || key == PFK_CROSS) {
            a->settings_tab_focus = 0;
            if (rows > 0 && p->detail_focus >= rows) p->detail_focus = 0;
            return;
        }
        if (key == PFK_CIRCLE) return;
        return;
    }
    if (key == PFK_L || key == PFK_R) {
        settings_switch_tab(a, p, key == PFK_R ? 1 : -1);
        return;
    }
    if (key == PFK_UP && p->detail_focus == 0) {
        a->settings_tab_focus = 1;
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
