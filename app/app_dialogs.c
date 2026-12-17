/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app_internal.h"
#include "base/config.h"
#include "base/log.h"
#include "port/port.h"
#include "view/buttons.h"
#include "view/icons.h"
#include "view/text.h"
#include "view/widget.h"

static void app_osk_start(App *a, int target);

enum {
    OSK_NONE = 0,
    OSK_HOST,
    OSK_PORT,
    OSK_USER,
    OSK_PASSWORD,
    OSK_DEVICE,
    OSK_SEARCH,
    OSK_PLAYLIST,
    OSK_PLAYLIST_RENAME,
    OSK_REPORT
};

void app_toast(App *a, const char *msg, int bad)
{
    if (!a) return;
    pf_strlcpy(a->toast, msg ? msg : "", sizeof(a->toast));
    a->toast_bad = bad ? 1 : 0;
    a->toast_until = port_now_ms() + APP_TOAST_MS;
    if (msg && bad) pf_logf("ui: %s", msg);
}

#define NETCONF_DISCONNECT_MS 5000

/* ------------------------------------------------------ confirm overlay */
void app_confirm_open(App *a, int action, const char *title, const char *msg)
{
    a->confirm_active = 1;
    a->confirm_action = action;
    pf_strlcpy(a->confirm_title, title ? title : "", sizeof(a->confirm_title));
    pf_strlcpy(a->confirm_msg, msg ? msg : "", sizeof(a->confirm_msg));
}

void app_confirm_bandwidth(App *a)
{
    char msg[160];
    if (!a) return;
    if (a->bw_state != APP_BW_DONE || a->bw_suggested_kbps <= 0) {
        app_toast(a, "Run the bandwidth test first", 1);
        return;
    }
    snprintf(msg, sizeof(msg), "Set Playback bitrate to %d kbps? Current is %d kbps.",
             a->bw_suggested_kbps, a->cfg.bitrate_kbps);
    app_confirm_open(a, APP_CONFIRM_BANDWIDTH, "Suggested bitrate", msg);
}

void app_confirm_playlist_delete(App *a, const Item *playlist)
{
    if (!a || !playlist) return;
    pf_strlcpy(a->playlist_id, playlist->id, sizeof(a->playlist_id));
    pf_strlcpy(a->playlist_name, playlist->name, sizeof(a->playlist_name));
    app_confirm_open(a, APP_CONFIRM_PLAYLIST_DELETE, "Delete playlist?",
                     playlist->name);
}

void app_confirm_clear_logs(App *a)
{
    if (!a) return;
    app_confirm_open(a, APP_CONFIRM_CLEAR_LOGS, "Clear logs?",
                     "Delete aglantha.log and the in-memory log? Later "
                     "reports will only contain new lines.");
}

void app_confirm_draw(App *a, const Theme *t)
{
    int w = 300;
    int h = 132;
    int x = (PORT_SCREEN_W - w) / 2;
    int y = (PORT_SCREEN_H - h) / 2;
    int lh = text_line_height(1);
    ui_dim(t);
    ui_panel(t, x, y, w, h, t->bg_alt, t->accent);
    text_draw_center(x, y + 10, w, a->confirm_title, 1, t->accent);
    text_draw_wrapped_center(x + 16, y + 12 + lh, w - 32, 1, t->text,
                             a->confirm_msg, 3);
    text_draw_center(x, y + h - 20, w,
                     UI_BTN_CROSS " Yes   " UI_BTN_CIRCLE " No", 1,
                     t->text_dim);
}

void app_confirm_action(App *a)
{
    int action = a->confirm_action;
    a->confirm_active = 0;
    a->confirm_action = APP_CONFIRM_NONE;
    switch (action) {
    case APP_CONFIRM_BANDWIDTH:
        app_apply_bandwidth(a);
        break;
    case APP_CONFIRM_NETCONF:
        if (!port_wlan_switch_on()) {
            app_toast(a, "WLAN switch is off. Turn it on, then select Network.", 1);
            break;
        }
        a->netconf_prev_profile = port_net_current_profile(NULL, 0);
        if (port_net_disconnect() != PF_OK) {
            a->netconf_prev_profile = 0;
            app_toast(a, "Could not disconnect Wi-Fi", 1);
            break;
        }
        a->netconf_disconnect_pending = 1;
        a->netconf_disconnect_at = port_now_ms() + NETCONF_DISCONNECT_MS;
        break;
    case APP_CONFIRM_PLAYLIST_DELETE:
        app_music_playlist_action(a, NW_PLAYLIST_DELETE, a->playlist_id, NULL,
                                  NULL, NULL);
        break;
    case APP_CONFIRM_UPDATE:
        app_update_install(a);
        break;
    case APP_CONFIRM_CLEAR_LOGS:
        pf_log_clear();
        app_toast(a, "Logs cleared", 0);
        pf_logf("logs: cleared by the user");
        break;
    default:
        break;
    }
}

void app_open_netconf(App *a)
{
    if (!a) return;
    if (!port_on_psp()) {
        app_toast(a, "Network dialog is only available on the PSP", 1);
        return;
    }
    if (port_net_state() != PORT_NET_DOWN) {
        app_confirm_open(a, APP_CONFIRM_NETCONF, "Wi-Fi settings",
                         "Disconnect Wi-Fi and open settings?");
        return;
    }
    if (port_netconf_open() == PF_OK) a->netconf_active = 1;
    else app_toast(a, "Could not open the Wi-Fi dialog", 1);
}

void app_begin_edit(App *a, int field)
{
    app_osk_start(a, field);
}

void app_startup_wifi_draw(App *a, const Theme *t)
{
    const char *title, *message, *hint;
    char title_buf[128], raw[160], wifi[64];
    if (a->startup_wifi_pending) {
        title = "Preparing Wi-Fi";
        message = "Opening network selection...";
        hint = "";
    } else if (a->startup_wifi_off) {
        title = "Wi-Fi is off";
        message = "Turn on the PSP WLAN switch.";
        hint = "Network selection opens automatically.";
    } else if (a->startup_wifi_selected) {
        if (port_net_connection_name(wifi, sizeof(wifi))) {
            snprintf(raw, sizeof(raw), "Connecting to %s", wifi);
            text_ellipsize(title_buf, sizeof(title_buf), raw,
                           PORT_SCREEN_W - 68 - 16, 2);
            title = title_buf;
        } else {
            title = "Connecting to Wi-Fi";
        }
        message = "Waiting for the PSP network connection...";
        hint = "";
    } else {
        title = "Choose a Wi-Fi network";
        message = "Press X to open network selection.";
        hint = "";
    }
    port_rect(0, 0, PORT_SCREEN_W, PORT_SCREEN_H, t->bg);
    ui_panel(t, 34, 84, PORT_SCREEN_W - 68, 104, t->panel, t->accent);
    text_draw_center(34, 96, PORT_SCREEN_W - 68, title, 2, t->text);
    text_draw_center(34, 130, PORT_SCREEN_W - 68, message, 1, t->text);
    if (hint[0])
        text_draw_center(34, 152, PORT_SCREEN_W - 68, hint, 1, t->text_dim);
}

static void app_osk_start(App *a, int target)
{
    PortOskDesc desc;
    char initial[256] = "";
    const char *title = "";
    int numeric = 0;
    a->osk_out[0] = 0;
    switch (target) {
    case OSK_HOST:
        pf_strlcpy(initial, a->cfg.conn.host, sizeof(initial));
        title = "Jellyfin server address";
        break;
    case OSK_PORT:
        snprintf(initial, sizeof(initial), "%d", a->cfg.conn.port);
        title = "Server port";
        numeric = 1;
        break;
    case OSK_USER:
        pf_strlcpy(initial, a->cfg.conn.user, sizeof(initial));
        title = "Username (empty for open servers)";
        break;
    case OSK_PASSWORD:
        title = "Password (leave blank to keep)";
        break;
    case OSK_DEVICE:
        pf_strlcpy(initial, a->cfg.conn.device_name, sizeof(initial));
        title = "Device name";
        break;
    case OSK_SEARCH: {
        Page *p = app_page(a);
        if (p && p->id == PAGE_SEARCH) {
            pf_strlcpy(initial, p->query, sizeof(initial));
            title = p->search_scope && p->scope_name[0]
                        ? "Search this library" : "Search all libraries";
        } else {
            pf_strlcpy(initial, p ? p->query : "", sizeof(initial));
            title = "Search this library";
        }
        break;
    }
    case OSK_PLAYLIST:
        pf_strlcpy(initial, a->playlist_name, sizeof(initial));
        title = "New playlist name";
        break;
    case OSK_PLAYLIST_RENAME:
        pf_strlcpy(initial, a->playlist_name, sizeof(initial));
        title = "Rename playlist";
        break;
    case OSK_REPORT:
        title = "Report title (public on GitHub)";
        break;
    default:
        return;
    }
    memset(&desc, 0, sizeof(desc));
    desc.title = title;
    desc.initial = initial;
    desc.numeric = numeric;
    desc.password = target == OSK_PASSWORD;
    if (target == OSK_SEARCH) desc.max_chars = PF_SEARCH_TEXT_MAX - 1;
    else if (target == OSK_REPORT) desc.max_chars = 60;
    else desc.max_chars = 120;
    if (port_osk_open(&desc) == PF_OK) {
        a->osk_active = 1;
        a->osk_target = target;
        pf_logf("osk: opened for target %d", target);
    } else {
        app_toast(a, "The system keyboard is only available on the PSP", 1);
    }
}

static void app_osk_apply(App *a, const char *text)
{
    int port;
    switch (a->osk_target) {
    case OSK_HOST:
        if (strstr(text, "://")) {
            PfConnConfig tmp = a->cfg.conn;
            if (pf_conn_set_url(&tmp, text) == PF_OK) {
                a->cfg.conn = tmp;
                app_toast(a, "Server address updated", 0);
            } else {
                app_toast(a, "That address is not valid", 1);
                break;
            }
        } else {
            pf_strlcpy(a->cfg.conn.host, text, sizeof(a->cfg.conn.host));
        }
        a->cfg.dirty = 1;
        break;
    case OSK_PORT:
        port = pf_parse_int(text, 0);
        if (port > 0 && port <= 65535) {
            a->cfg.conn.port = port;
            a->cfg.dirty = 1;
        } else {
            app_toast(a, "Port must be 1..65535", 1);
        }
        break;
    case OSK_USER:
        pf_strlcpy(a->cfg.conn.user, text, sizeof(a->cfg.conn.user));
        a->cfg.dirty = 1;
        break;
    case OSK_PASSWORD:
        if (text[0]) {
            pf_strlcpy(a->cfg.conn.password, text, sizeof(a->cfg.conn.password));
            a->cfg.remember_password = 1;
            a->cfg.dirty = 1;
            app_toast(a, "Password saved", 0);
        }
        break;
    case OSK_DEVICE:
        if (text[0]) {
            pf_strlcpy(a->cfg.conn.device_name, text, sizeof(a->cfg.conn.device_name));
            a->cfg.dirty = 1;
        }
        break;
    case OSK_SEARCH: {
        Page *p = app_page(a);
        if (p && p->id == PAGE_SEARCH) {
            page_search_set_query(a, text);
        } else if (p && p->id == PAGE_LIBRARY) {
            pf_strlcpy(p->query, text, sizeof(p->query));
            p->start = 0;
            p->scroll = 0;
            p->focus = 0;
            p->fetch_keep = 0;
            p->view = a->cfg.library_view;
            p->load = LOAD_IDLE;
            if (text[0] && settings_recent_search_add(&a->cfg, text))
                a->cfg.dirty = 1;
            app_load_list(a);
        }
        break;
    }
    case OSK_PLAYLIST:
        if (text[0]) {
            const Item *cur = app_music_current(a);
            pf_strlcpy(a->playlist_name, text, sizeof(a->playlist_name));
            app_music_playlist_action(a, NW_PLAYLIST_CREATE, NULL, text,
                                      cur ? cur->id : NULL, NULL);
        }
        break;
    case OSK_PLAYLIST_RENAME:
        if (text[0]) {
            pf_strlcpy(a->playlist_name, text, sizeof(a->playlist_name));
            app_music_playlist_action(a, NW_PLAYLIST_RENAME, a->playlist_id,
                                      text, NULL, NULL);
        }
        break;
    case OSK_REPORT:
        if (text[0]) app_issue_send(a, text);
        break;
    default:
        break;
    }
    memset(a->osk_out, 0, sizeof(a->osk_out));
}

void app_poll_osk(App *a)
{
    int r;
    if (!a->osk_active) return;
    r = port_osk_poll(a->osk_out, sizeof(a->osk_out));
    if (r == 1) {
        app_osk_apply(a, a->osk_out);
        a->osk_active = 0;
        a->osk_target = OSK_NONE;
    } else if (r == PF_E_CANCEL || r == PF_E_UNSUPPORTED || r < 0) {
        a->osk_active = 0;
        a->osk_target = OSK_NONE;
        if (r != PF_E_CANCEL) app_toast(a, "Keyboard closed", 0);
    }
}
