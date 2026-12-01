/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "page/page.h"
#include "base/log.h"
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
    SR_SEEK_REPEAT,
    SR_CPU,
    SR_LOGGING,
    SR_CACHE,
    SR_CLEAR_CACHE,
    SR_DIAG,
    SR_QUIT,
    SR_BACK,
    SR_COUNT
};

#define SLIDER_X 204
#define SLIDER_W 140
#define TOGGLE_X 434
#define TOGGLE_W 34
#define TOGGLE_H 16

enum { TAB_ACCOUNT = 0, TAB_NETWORK, TAB_LIBRARY, TAB_PLAYBACK, TAB_SYSTEM, TAB_COUNT };

static const int tab_account_rows[] = {
    SR_USER, SR_PASSWORD, SR_SIGNIN, SR_DEVICE
};
static const int tab_network_rows[] = {
    SR_HOST, SR_PORT, SR_NETWORK, SR_VPN, SR_VPN_PROFILE, SR_VPN_DETAILS
};
static const int tab_library_rows[] = {
    SR_HOME_LIBS, SR_HOME_RESUME, SR_HOME_NEXTUP, SR_HOME_LATEST,
    SR_SORT, SR_FILTER, SR_LIB_TITLES, SR_LIB_VIEW
};
static const int tab_playback_rows[] = {
    SR_BITRATE, SR_VIDEO_BUFFER, SR_VIDEO_CACHE, SR_SEEK_REPEAT,
    SR_AUDIO, SR_BOOST, SR_SUBS, SR_SUB_RENDER, SR_SUB_SIZE, SR_SUB_POS,
    SR_SUB_OUTLINE, SR_SUB_BG, SR_SUB_DELAY
};
static const int tab_system_rows[] = {
    SR_THEME, SR_UI_SIZE, SR_FONT, SR_CPU, SR_LOGGING, SR_CACHE,
    SR_CLEAR_CACHE, SR_DIAG, SR_QUIT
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

static const char *audio_langs[] = {
    "", "eng", "jpn", "spa", "fre", "ger",
    "rus", "ukr", "bel", "bul", "srp", "mkd", "kaz"
};
static const char *sub_langs[] = {
    "off", "eng", "jpn", "spa", "fre", "ger",
    "rus", "ukr", "bel", "bul", "srp", "mkd", "kaz"
};
static const int bitrates[] = { 300, 500, 700, 1000, 1500, 2000, 2800, 3500 };
static const int cache_sizes[] = { 4, 8, 16, 24, 32, 64, 128 };
static const int video_cache_sizes[] = { 128, 256, 512, 1024, 2048 };
static const int seek_repeat_values[] = { 0, 100, 150, 200, 300, 500 };
static const int sub_delay_values[] = { -2000, -1500, -1000, -500, 0, 500,
                                        1000, 1500, 2000 };
static const int cpu_speeds[] = { 222, 266, 333 };

static int settings_row_h(const App *a)
{
    if (a->cfg.ui_size >= 2) return 17;
    return a->cfg.ui_size == 1 ? 19 : 24;
}

static int settings_tab_h(const App *a)
{
    if (a->cfg.ui_size >= 2) return 15;
    return a->cfg.ui_size == 1 ? 17 : 20;
}

static int settings_rows_y(const App *a)
{
    return UI_HEADER_H + settings_tab_h(a) + 4;
}

static int settings_visible_rows(const App *a)
{
    int avail = PORT_SCREEN_H - UI_FOOTER_H - settings_rows_y(a);
    int rows = avail / settings_row_h(a);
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

static const char *code_label(const char *code)
{
    if (!code || !code[0]) return "Default";
    if (!strcmp(code, "off")) return "Off";
    if (!strcmp(code, "eng")) return "English";
    if (!strcmp(code, "jpn")) return "Japanese";
    if (!strcmp(code, "spa")) return "Spanish";
    if (!strcmp(code, "fre")) return "French";
    if (!strcmp(code, "ger")) return "German";
    if (!strcmp(code, "rus")) return "Russian";
    if (!strcmp(code, "ukr")) return "Ukrainian";
    if (!strcmp(code, "bel")) return "Belarusian";
    if (!strcmp(code, "bul")) return "Bulgarian";
    if (!strcmp(code, "srp")) return "Serbian";
    if (!strcmp(code, "mkd")) return "Macedonian";
    if (!strcmp(code, "kaz")) return "Kazakh";
    return code;
}

static void cycle_index(int *value, int count, int dir)
{
    *value = (*value + dir + count) % count;
}

static int find_str_index(const char * const *values, int count, const char *value)
{
    int i;
    for (i = 0; i < count; i++)
        if (!strcmp(values[i], value ? value : "")) return i;
    return 0;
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
        *steps = 3; *index = a->cfg.ui_size; return 1;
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
        *steps = (int)PF_ARRAY_LEN(audio_langs);
        *index = find_str_index(audio_langs, *steps, a->cfg.audio_lang);
        return 1;
    case SR_BOOST:
        *steps = PF_AUDIO_BOOST_COUNT;
        *index = find_int_index(pf_audio_boost_steps, *steps,
                                a->cfg.audio_boost_db);
        return 1;
    case SR_SUBS:
        *steps = (int)PF_ARRAY_LEN(sub_langs);
        *index = find_str_index(sub_langs, *steps, a->cfg.sub_lang);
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
        *steps = (int)PF_ARRAY_LEN(sub_delay_values);
        *index = find_int_index(sub_delay_values, *steps,
                                a->cfg.sub_delay_ms);
        return 1;
    case SR_BITRATE:
        *steps = (int)PF_ARRAY_LEN(bitrates);
        *index = find_int_index(bitrates, *steps, a->cfg.bitrate_kbps);
        return 1;
    case SR_VIDEO_BUFFER:
        *steps = PF_BUFFER_COUNT;
        *index = a->cfg.video_buffer == PF_BUFFER_SD ? 1 : 0;
        return 1;
    case SR_VIDEO_CACHE:
        *steps = (int)PF_ARRAY_LEN(video_cache_sizes);
        *index = find_int_index(video_cache_sizes, *steps,
                                a->cfg.video_cache_mb);
        return 1;
    case SR_SEEK_REPEAT:
        *steps = (int)PF_ARRAY_LEN(seek_repeat_values);
        *index = find_int_index(seek_repeat_values, *steps,
                                a->cfg.seek_repeat_ms);
        return 1;
    case SR_CPU:
        *steps = (int)PF_ARRAY_LEN(cpu_speeds);
        *index = find_int_index(cpu_speeds, *steps, a->cfg.cpu_mhz);
        return 1;
    case SR_LOGGING:
        *steps = 2; *index = a->cfg.logging ? 1 : 0; return 1;
    case SR_CACHE:
        *steps = (int)PF_ARRAY_LEN(cache_sizes);
        *index = find_int_index(cache_sizes, *steps, a->cfg.cache_mb);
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
            uint32_t age = st.vpn_handshake_ms
                         ? (port_now_ms() - st.vpn_handshake_ms) / 1000u : 0;
            snprintf(value, vcap, "Connected · %lus · open", (unsigned long)age);
        } else if (st.vpn_error[0]) pf_strlcpy(value, "Error · open", vcap);
        else pf_strlcpy(value, "Connecting · open", vcap);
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
        pf_strlcpy(value, a->cfg.ui_size >= 2 ? "Extra small" :
                          (a->cfg.ui_size == 1 ? "Small" : "Default"), vcap);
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
        pf_strlcpy(value, code_label(a->cfg.audio_lang), vcap);
        break;
    case SR_BOOST:
        pf_strlcpy(label, "Volume boost", lcap);
        pf_strlcpy(value, settings_boost_name(a->cfg.audio_boost_db), vcap);
        break;
    case SR_SUBS:
        pf_strlcpy(label, "Preferred subtitles", lcap);
        pf_strlcpy(value, code_label(a->cfg.sub_lang), vcap);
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
        snprintf(value, vcap, "%+d ms", a->cfg.sub_delay_ms);
        break;
    case SR_BITRATE:
        pf_strlcpy(label, "Video bitrate", lcap);
        snprintf(value, vcap, "%d kbps", a->cfg.bitrate_kbps);
        break;
    case SR_VIDEO_BUFFER:
        pf_strlcpy(label, "Playback buffer", lcap);
        pf_strlcpy(value, settings_buffer_name(a->cfg.video_buffer), vcap);
        break;
    case SR_VIDEO_CACHE:
        pf_strlcpy(label, "Buffer size", lcap);
        snprintf(value, vcap, "%d MB (SD)", a->cfg.video_cache_mb);
        break;
    case SR_SEEK_REPEAT:
        pf_strlcpy(label, "Seek repeat", lcap);
        if (a->cfg.seek_repeat_ms <= 0)
            pf_strlcpy(value, "Off", vcap);
        else
            snprintf(value, vcap, "%d ms", a->cfg.seek_repeat_ms);
        break;
    case SR_CPU:
        pf_strlcpy(label, "CPU clock", lcap);
        snprintf(value, vcap, "%d MHz", port_cpu_mhz());
        break;
    case SR_LOGGING:
        pf_strlcpy(label, "Logging", lcap);
        pf_strlcpy(value, a->cfg.logging ? "On" : "Off", vcap);
        break;
    case SR_CACHE:
        pf_strlcpy(label, "Poster cache", lcap);
        snprintf(value, vcap, "%d MB (restart)", a->cfg.cache_mb);
        break;
    case SR_CLEAR_CACHE:
        pf_strlcpy(label, "Clear poster cache", lcap);
        pf_strlcpy(value, UI_BTN_CROSS, vcap);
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
    return (row >= SR_THEME && row <= SR_LOGGING) || row == SR_CACHE ||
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
        cycle_index(&a->cfg.ui_size, 3, dir);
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
    case SR_AUDIO:
        for (i = 0; i < (int)PF_ARRAY_LEN(audio_langs); i++)
            if (!strcmp(audio_langs[i], a->cfg.audio_lang)) break;
        if (i == (int)PF_ARRAY_LEN(audio_langs)) i = 0;
        i = (i + dir + (int)PF_ARRAY_LEN(audio_langs)) % (int)PF_ARRAY_LEN(audio_langs);
        pf_strlcpy(a->cfg.audio_lang, audio_langs[i], sizeof(a->cfg.audio_lang));
        break;
    case SR_BOOST:
        for (i = 0; i < PF_AUDIO_BOOST_COUNT; i++)
            if (pf_audio_boost_steps[i] == a->cfg.audio_boost_db) break;
        if (i == PF_AUDIO_BOOST_COUNT) i = 0;
        i = (i + dir + PF_AUDIO_BOOST_COUNT) % PF_AUDIO_BOOST_COUNT;
        a->cfg.audio_boost_db = pf_audio_boost_steps[i];
        port_audio_set_boost_db(a->cfg.audio_boost_db);
        break;
    case SR_SUBS:
        for (i = 0; i < (int)PF_ARRAY_LEN(sub_langs); i++)
            if (!strcmp(sub_langs[i], a->cfg.sub_lang)) break;
        if (i == (int)PF_ARRAY_LEN(sub_langs)) i = 0;
        i = (i + dir + (int)PF_ARRAY_LEN(sub_langs)) % (int)PF_ARRAY_LEN(sub_langs);
        pf_strlcpy(a->cfg.sub_lang, sub_langs[i], sizeof(a->cfg.sub_lang));
        break;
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
        for (i = 0; i < (int)PF_ARRAY_LEN(sub_delay_values); i++)
            if (sub_delay_values[i] == a->cfg.sub_delay_ms) break;
        if (i == (int)PF_ARRAY_LEN(sub_delay_values)) i = 4;
        i = (i + dir + (int)PF_ARRAY_LEN(sub_delay_values)) %
            (int)PF_ARRAY_LEN(sub_delay_values);
        a->cfg.sub_delay_ms = sub_delay_values[i];
        break;
    case SR_BITRATE:
        for (i = 0; i < (int)PF_ARRAY_LEN(bitrates); i++)
            if (bitrates[i] == a->cfg.bitrate_kbps) break;
        if (i == (int)PF_ARRAY_LEN(bitrates)) i = 6;
        i = (i + dir + (int)PF_ARRAY_LEN(bitrates)) % (int)PF_ARRAY_LEN(bitrates);
        a->cfg.bitrate_kbps = bitrates[i];
        break;
    case SR_VIDEO_BUFFER:
        a->cfg.video_buffer = a->cfg.video_buffer == PF_BUFFER_SD
            ? PF_BUFFER_RAM : PF_BUFFER_SD;
        break;
    case SR_VIDEO_CACHE:
        for (i = 0; i < (int)PF_ARRAY_LEN(video_cache_sizes); i++)
            if (video_cache_sizes[i] == a->cfg.video_cache_mb) break;
        if (i == (int)PF_ARRAY_LEN(video_cache_sizes)) i = 2;
        i = (i + dir + (int)PF_ARRAY_LEN(video_cache_sizes)) %
            (int)PF_ARRAY_LEN(video_cache_sizes);
        a->cfg.video_cache_mb = video_cache_sizes[i];
        break;
    case SR_SEEK_REPEAT:
        for (i = 0; i < (int)PF_ARRAY_LEN(seek_repeat_values); i++)
            if (seek_repeat_values[i] == a->cfg.seek_repeat_ms) break;
        if (i == (int)PF_ARRAY_LEN(seek_repeat_values)) i = 3;
        i = (i + dir + (int)PF_ARRAY_LEN(seek_repeat_values)) %
            (int)PF_ARRAY_LEN(seek_repeat_values);
        a->cfg.seek_repeat_ms = seek_repeat_values[i];
        break;
    case SR_CPU:
        for (i = 0; i < (int)PF_ARRAY_LEN(cpu_speeds); i++)
            if (cpu_speeds[i] == a->cfg.cpu_mhz) break;
        if (i == (int)PF_ARRAY_LEN(cpu_speeds)) i = 0;
        i = (i + dir + (int)PF_ARRAY_LEN(cpu_speeds)) % (int)PF_ARRAY_LEN(cpu_speeds);
        a->cfg.cpu_mhz = cpu_speeds[i];
        port_cpu_set(a->cfg.cpu_mhz);
        break;
    case SR_LOGGING:
        a->cfg.logging = !a->cfg.logging;
        pf_log_set_enabled(a->cfg.logging);
        break;
    case SR_CACHE:
        for (i = 0; i < (int)PF_ARRAY_LEN(cache_sizes); i++)
            if (cache_sizes[i] == a->cfg.cache_mb) break;
        if (i == (int)PF_ARRAY_LEN(cache_sizes)) i = 1;
        i = (i + dir + (int)PF_ARRAY_LEN(cache_sizes)) % (int)PF_ARRAY_LEN(cache_sizes);
        a->cfg.cache_mb = cache_sizes[i];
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
    case SR_CLEAR_CACHE:
        if (a->worker) nw_request_clear_cache(a->worker);
        app_toast(a, "Clearing poster cache", 0);
        break;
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
    int cx = on ? x + TOGGLE_W - 8 : x + 8;
    int cy = y + TOGGLE_H / 2;
    int dy, radius = 6;
    if (!on && focused)
        settings_draw_pill(x - 1, y - 1, TOGGLE_W + 2, TOGGLE_H + 2,
                           t->accent_dim);
    settings_draw_pill(x, y, TOGGLE_W, TOGGLE_H, fill);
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
    } else if (st.vpn_endpoint[0]) {
        snprintf(line, sizeof(line), "Endpoint %s:%d", st.vpn_endpoint,
                 st.vpn_endpoint_port);
    } else {
        pf_strlcpy(line, "No endpoint configured", sizeof(line));
    }
    text_draw_max(x + 8, top + 3, line, 1, t->text_dim, w - 16);
    pf_format_size(rx, sizeof(rx), st.vpn_rx_bytes);
    pf_format_size(tx, sizeof(tx), st.vpn_tx_bytes);
    if (st.vpn_up) {
        uint32_t hs = st.vpn_handshake_ms
                    ? (now - st.vpn_handshake_ms) / 1000u : 0;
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
    int tab_h = settings_tab_h(a);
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
    ui_gradient_v(0, UI_HEADER_H, PORT_SCREEN_W, tab_h, t->bg_alt,
                  ui_mix(t->bg_alt, t->bg, 1, 2));
    ui_round_rect(px, UI_HEADER_H + 2, pw, tab_h - 4, 3, t->accent_dim);
    ui_gradient_round(px + 1, UI_HEADER_H + 3, pw - 2, tab_h - 6, 2,
                      ui_mix(t->panel_hi, 0xFFFF, 1, 8), t->panel);
    port_rect(px + 5, UI_HEADER_H + tab_h - 3, pw - 10, 2, t->accent);
    for (i = 0; i < TAB_COUNT; i++) {
        text_draw(xs[i] + 11, UI_HEADER_H + 3, settings_tabs[i].name, 1,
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
    row_h = settings_row_h(a);
    visible = settings_visible_rows(a);
    rows_y = settings_rows_y(a);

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
                                     y + (row_h - TOGGLE_H) / 2, index,
                                     focused);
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
    if (key == PFK_CROSS) {
        settings_activate(a, active_row(a, p->detail_focus));
        return;
    }
}
