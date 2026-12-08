/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app_internal.h"
#include "base/config.h"
#include "base/log.h"
#include "port/port.h"

void app_suspend_resume(App *a)
{
    pf_logf("lifecycle: resumed");
    a->resumed_at = port_now_ms();
    app_toast(a, "Resumed — reconnecting VPN", 0);
    app_report_progress(a);
    /* Sockets and NAT mappings do not survive suspend.  Reset the tunnel and
     * let the worker rebuild it without blocking the UI. */
    if (a->worker && a->cfg.vpn_enabled) nw_request_vpn_retry(a->worker);
    /* The worker reconnects Wi-Fi before the next request; never block the UI.
     * A failed first request while APCTL is still coming up lands in the
     * reconnect screen instead of an error (app_handle_error). */
    app_retry_current(a);
}

void app_sign_in(App *a)
{
    if (a->startup_wifi_pending || a->startup_wifi_waiting || a->net_waiting)
        return;
    if (!a->cfg.conn.host[0]) {
        app_toast(a, "Enter a server address first", 1);
        return;
    }
    if (!a->worker) return;
    a->cfg.token[0] = 0;
    a->cfg.user_id[0] = 0;
    a->cfg.dirty = 1;
    a->auth_state = LOADING;
    a->auth_err[0] = 0;
    a->auth_req = app_next_req(a);
    nw_set_config(a->worker, &a->cfg, 1);
    nw_request_auth(a->worker, a->auth_req);
    pf_logf("auth: signing in to %s:%d as '%s'", a->cfg.conn.host, a->cfg.conn.port,
            a->cfg.conn.user);
}

static void app_handle_session(App *a, const NwSessionEvent *ev)
{
    Page *p = app_page(a);
    if (!ev->ok) {
        a->auth_state = ERROR;
        pf_strlcpy(a->auth_err, ev->err, sizeof(a->auth_err));
        if (p && p->id == PAGE_CONNECT) p->load = ERROR;
        else if (p && p->id == PAGE_SETTINGS) app_toast(a, ev->err[0] ? ev->err : "Sign-in failed", 1);
        else app_go_connect(a, ev->err[0] ? ev->err : "Sign-in failed");
        return;
    }
    pf_strlcpy(a->cfg.token, ev->session.token, sizeof(a->cfg.token));
    pf_strlcpy(a->cfg.user_id, ev->session.user_id, sizeof(a->cfg.user_id));
    pf_strlcpy(a->cfg.conn.server_name, ev->session.server_name,
               sizeof(a->cfg.conn.server_name));
    pf_strlcpy(a->cfg.server_version, ev->session.server_version,
               sizeof(a->cfg.server_version));
    if (ev->user[0]) pf_strlcpy(a->cfg.conn.user, ev->user, sizeof(a->cfg.conn.user));
    a->cfg.setup_done = 1;
    a->cfg.dirty = 1;
    app_save_settings(a);
    a->auth_state = LOADED;
    a->auth_err[0] = 0;
    app_signal_network_ok(a);
    pf_logf("auth: session established as %s (%s)", ev->user,
            ev->session.server_name);
    if (p && p->id == PAGE_CONNECT) {
        app_replace_bottom(a, PAGE_HOME);
        app_toast(a, "Signed in", 0);
        app_load_home(a);
    } else if (p && p->id == PAGE_SETTINGS) {
        app_toast(a, ev->user[0] ? "Signed in" : "Session refreshed", 0);
    } else if (p && p->id == PAGE_HOME) {
        app_load_home(a);
    }
}

void app_go_connect(App *a, const char *msg)
{
    Page *p;
    a->cfg.token[0] = 0;
    a->cfg.user_id[0] = 0;
    a->cfg.dirty = 1;
    a->auth_state = msg ? ERROR : LOAD_IDLE;
    pf_strlcpy(a->auth_err, msg ? msg : "", sizeof(a->auth_err));
    if (a->worker) nw_set_config(a->worker, &a->cfg, 1);
    a->depth = 0;
    p = app_push(a, PAGE_CONNECT, "Connect");
    p->load = msg ? ERROR : LOAD_IDLE;
    a->connect_focus = 5;
    if (msg && (pf_strcasestr(msg, "wi-fi") || pf_strcasestr(msg, "wifi") ||
                pf_strcasestr(msg, "network")))
        page_connect_prompt_network(a);
    app_enter_page(a, p);
    app_save_settings(a);
    pf_logf("nav: connect (%s)", msg ? msg : "manual");
}

void app_save_connected_profile(App *a)
{
    char name[64];
    int slot;

    if (!a) return;
    slot = port_net_current_profile(name, sizeof(name));
    if (slot <= 0) {
        pf_logf("net: connected, but no Wi-Fi profile slot matched");
        return;
    }
    if (slot == a->cfg.network_profile) return;
    a->cfg.network_profile = slot;
    a->cfg.dirty = 1;
    app_save_settings(a);
    if (name[0])
        pf_logf("net: saved Wi-Fi profile %d (%s)", slot, name);
    else
        pf_logf("net: saved Wi-Fi profile %d", slot);
}

void app_startup_wifi_tick(App *a)
{
    if (!a->startup_wifi_waiting || !a->startup_wifi_selected ||
        a->netconf_active || port_net_state() != PORT_NET_CONNECTED)
        return;
    a->startup_wifi_waiting = 0;
    a->startup_wifi_selected = 0;
    if (a->netconf_save_profile) {
        a->netconf_save_profile = 0;
        app_save_connected_profile(a);
    }
    app_toast(a, "Wi-Fi connected", 0);
    if (a->cfg.conn.host[0]) {
        if (a->cfg.token[0]) app_load_home(a);
        else app_sign_in(a);
    }
}

void app_take_session(App *a)
{
    NwSessionEvent se;
    while (nw_take_session(a->worker, &se)) app_handle_session(a, &se);
}

void app_take_vpn_test(App *a)
{
    NwVpnTestEvent te;
    while (nw_take_vpn_test(a->worker, &te)) {
        if (te.req != a->vpn_test_req) continue;
        a->vpn_test_state = te.ok ? 2 : 3;
        a->vpn_test_status = te.status;
        pf_strlcpy(a->vpn_test_msg, te.msg, sizeof(a->vpn_test_msg));
        app_toast(a, te.ok ? "Jellyfin test passed" : te.msg,
                  te.ok ? 0 : 1);
    }
}
