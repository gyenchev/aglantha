/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "page/page.h"
#include "view/widget.h"
#include "view/buttons.h"
#include "view/font.h"
#include "port/port.h"

enum {
    CF_HOST = 0,
    CF_PORT,
    CF_USER,
    CF_PASSWORD,
    CF_DEVICE,
    CB_SIGNIN,
    CB_NETWORK,
    CB_FILE,
    CB_QUIT,
    CF_COUNT
};

static void connect_field_value(App *a, int row, char *buf, size_t cap)
{
    switch (row) {
    case CF_HOST: pf_strlcpy(buf, a->cfg.conn.host, cap); break;
    case CF_PORT: snprintf(buf, cap, "%d", a->cfg.conn.port); break;
    case CF_USER: pf_strlcpy(buf, a->cfg.conn.user, cap); break;
    case CF_PASSWORD:
        pf_strlcpy(buf, a->cfg.conn.password[0] ? "********" : "(none)", cap);
        break;
    case CF_DEVICE: pf_strlcpy(buf, a->cfg.conn.device_name, cap); break;
    default: buf[0] = 0; break;
    }
}

static const char *connect_field_label(int row)
{
    switch (row) {
    case CF_HOST: return "Server";
    case CF_PORT: return "Port";
    case CF_USER: return "Username";
    case CF_PASSWORD: return "Password";
    case CF_DEVICE: return "Device name";
    default: return "";
    }
}

static void connect_try_file(App *a)
{
    char f1[320];
    const char *files[4];
    const char *source = NULL;
    PfConnConfig c;
    int n = 0;
    snprintf(f1, sizeof(f1), "%s/jellyfin.txt", a->data_dir);
    files[n++] = f1;
    files[n++] = "run/jellyfin.txt";
    files[n++] = ".jellyfin";
    files[n++] = "jellyfin.txt";
    if (pf_conn_load_auto(&c, files, n, &source) == PF_OK) {
        char nick[64];
        a->cfg.conn = c;
        port_nickname(nick, sizeof(nick));
        if (!a->cfg.conn.device_name[0] && nick[0])
            pf_strlcpy(a->cfg.conn.device_name, nick, sizeof(a->cfg.conn.device_name));
        a->cfg.dirty = 1;
        a->auth_state = LOAD_IDLE;
        a->auth_err[0] = 0;
        app_save_settings(a);
        app_toast(a, "Loaded connection settings", 0);
        app_sign_in(a);
    } else {
        app_toast(a, "No connection file found", 1);
    }
    (void)source;
}

void page_connect_enter(App *a)
{
    if (a->connect_focus < 0) a->connect_focus = 0;
    if (a->connect_focus >= CF_COUNT) a->connect_focus = CB_SIGNIN;
}

void page_connect_draw(App *a)
{
    const Theme *t = app_theme(a);
    char buf[200];
    int i;

    ui_header(t, "Connect to Jellyfin", PF_VERSION);

    ui_panel(t, UI_MARGIN, 36, PORT_SCREEN_W - 20, 46, t->bg_alt, t->panel);
    if (a->auth_state == LOADING) {
        ui_spinner(t, PORT_SCREEN_W - 30, 52, (int)a->frame_no);
        snprintf(buf, sizeof(buf), "Signing in to %s:%d...", a->cfg.conn.host,
                 a->cfg.conn.port);
        text_draw(18, 44, buf, 1, t->accent);
        text_draw(18, 60, "One moment. The PSP stays responsive.", 1, t->text_dim);
    } else if (a->auth_state == ERROR) {
        text_draw(18, 44, "Could not sign in", 1, t->bad);
        text_draw_max(18, 60, a->auth_err, 1, t->text, PORT_SCREEN_W - 40);
    } else if (a->cfg.token[0]) {
        text_draw(18, 44, "Signed in", 1, t->good);
        snprintf(buf, sizeof(buf), "%s @ %s:%d", a->cfg.conn.user,
                 a->cfg.conn.host, a->cfg.conn.port);
        text_draw_max(18, 60, buf, 1, t->text_dim, PORT_SCREEN_W - 40);
    } else {
        text_draw(18, 44, "Enter your server details", 1, t->text);
        text_draw(18, 60,
                  "HTTP or HTTPS; HTTPS needs a trusted certificate.",
                  1, t->text_dim);
    }

    for (i = 0; i < 5; i++) {
        int y = 88 + i * 24;
        int focused = a->connect_focus == i;
        connect_field_value(a, i, buf, sizeof(buf));
        if (focused) {
            int pulse = ui_focus_pulse(36, 34);
            port_rect_alpha(UI_MARGIN - 2, y - 2, PORT_SCREEN_W - 16, 25,
                            t->accent, pulse);
        }
        ui_round_rect(UI_MARGIN, y, PORT_SCREEN_W - 20, 21, 3,
                      focused ? t->accent_dim : t->panel);
        ui_gradient_round(UI_MARGIN + 1, y + 1, PORT_SCREEN_W - 22, 19, 2,
                          focused ? ui_mix(t->panel_hi, t->accent, 1, 4)
                                  : ui_mix(t->bg_alt, 0xFFFF, 1, 10),
                          focused ? t->panel : t->bg_alt);
        text_draw(18, y + 3, connect_field_label(i), 1,
                  focused ? t->accent : t->text_dim);
        text_draw_max(116, y + 3, buf[0] ? buf : "(empty)", 1, t->text,
                      PORT_SCREEN_W - 134);
    }

    {
        int y = 228;
        int focus = a->connect_focus;
        ui_button(t, 14, y, 104, 20, "Sign in", focus == CB_SIGNIN, 1);
        ui_button(t, 126, y, 104, 20, "Network", focus == CB_NETWORK, 1);
        ui_button(t, 238, y, 124, 20, "From file", focus == CB_FILE, 1);
        ui_button(t, 370, y, 96, 20, "Quit", focus == CB_QUIT, 1);
    }
    if (a->auth_state == ERROR &&
        (pf_strcasestr(a->auth_err, "wi-fi") || pf_strcasestr(a->auth_err, "wifi") ||
         pf_strcasestr(a->auth_err, "network"))) {
        text_draw(14, 210, "No network. Select Network and pick a Wi-Fi connection.",
                  1, t->warn);
    } else {
        text_draw(14, 210, "Tip: configure Wi-Fi in the PSP network settings dialog.",
                  1, t->text_faint);
    }
    ui_footer2(t, UI_BTN_CROSS " Edit  " UI_BTN_SQUARE " Sign in", UI_BTN_SELECT " Settings");
}

void page_connect_prompt_network(App *a)
{
    if (!a) return;
    a->connect_focus = CB_NETWORK;
    a->netconf_prompt = 1;
}

void page_connect_input(App *a, PfKey key)
{
    switch (key) {
    case PFK_UP:
        a->connect_focus = (a->connect_focus + CF_COUNT - 1) % CF_COUNT;
        break;
    case PFK_DOWN:
        a->connect_focus = (a->connect_focus + 1) % CF_COUNT;
        break;
    case PFK_SQUARE:
        app_sign_in(a);
        break;
    case PFK_CROSS:
        switch (a->connect_focus) {
        case CF_HOST: app_begin_edit(a, APP_EDIT_HOST); break;
        case CF_PORT: app_begin_edit(a, APP_EDIT_PORT); break;
        case CF_USER: app_begin_edit(a, APP_EDIT_USER); break;
        case CF_PASSWORD: app_begin_edit(a, APP_EDIT_PASSWORD); break;
        case CF_DEVICE: app_begin_edit(a, APP_EDIT_DEVICE); break;
        case CB_SIGNIN: app_sign_in(a); break;
        case CB_NETWORK:
            app_open_netconf(a);
            break;
        case CB_FILE: connect_try_file(a); break;
        case CB_QUIT: a->quit_after_save = 1; break;
        default: break;
        }
        break;
    default:
        break;
    }
}
