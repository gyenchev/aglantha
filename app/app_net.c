/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app_internal.h"
#include "base/config.h"
#include "base/log.h"
#include "port/port.h"

#define NET_POLL_MS 2000
#define KEEPALIVE_MS 10000
/* Nothing is on screen while the app waits for the link, so sample it often
 * enough that the reconnect screen turns into content within a frame or two. */
#define NET_WAIT_POLL_MS 250
/* A single APCTL sample can be a scan or a DHCP blip.  Reconnecting on one
 * restarts the association, and with it the VPN session, so wait for a real
 * outage before touching the link. */
#define NET_LOSS_GRACE_MS 3000
/* Keep a stuck connection state from lasting forever without a reconnect. */
#define NET_CONNECT_STUCK_MS 15000
/* A stream that keeps failing while APCTL still claims GOT_IP means the
 * firmware missed the link-loss event; reset APCTL so it can connect again. */
#define NET_STREAM_STALL_MS 10000
#define NET_STREAM_FAIL_COUNT 3
#define NET_LINK_RESET_MS 5000

static void app_net_reset_link(App *a, const char *why, uint32_t now)
{
    uint32_t t = now ? now : 1;
    if (a->net_link_reset_at &&
        !pf_elapsed_ms_at_least(a->net_link_reset_at, t, NET_LINK_RESET_MS))
        return;
    a->net_link_reset_at = t;
    pf_logf("net: resetting the link (%s)", why);
    port_net_disconnect();
}

static void app_net_observe_state(App *a, PortNetState ns, uint32_t now)
{
    uint32_t t = now ? now : 1;
    if (!a->net_state_seen || a->net_state != ns) {
        a->net_state = ns;
        a->net_state_at = t;
        a->net_state_seen = 1;
        return;
    }
    if (ns == PORT_NET_CONNECTING &&
        pf_elapsed_ms_at_least(a->net_state_at, t, NET_CONNECT_STUCK_MS)) {
        a->net_state_at = t;
        app_net_reset_link(a, "APCTL stuck connecting", t);
    }
}

/* The dialog was opened only after dropping the old link, so put the user
 * back on the profile that was active before unless the dialog connected
 * something new (or is still connecting).  Returns 1 when a reconnect was
 * started, so the caller can leave the retry to app_net_poll. */
int app_netconf_restore(App *a)
{
    int prev = a->netconf_prev_profile;
    a->netconf_prev_profile = 0;
    if (prev <= 0) return 0;
    if (port_net_state() != PORT_NET_DOWN) return 0;
    if (port_net_connect_profile(prev) != PF_OK) return 0;
    pf_logf("net: restoring profile %d after the Wi-Fi dialog", prev);
    app_toast(a, "Restoring the previous Wi-Fi connection", 0);
    return 1;
}

/* Playback owns the picture, so connection notices are skipped while it runs;
 * the player already shows a link-lost mark when the network drops. */
static int app_playback_active(const App *a)
{
    return a->video_state == 1 || a->video_state == 2;
}

void app_signal_network_ok(App *a)
{
    a->had_network = 1;
    if (a->net_down) {
        a->net_down = 0;
        pf_logf("net: connection restored");
        if (!app_playback_active(a))
            app_toast(a, "Network reconnected", 0);
    }
}

void app_suspend_check(App *a)
{
    if (port_suspend_resumed()) app_suspend_resume(a);
}

/* Enter the reconnect screen: the next request is a link problem, not a
 * server one, and app_net_poll retries it when APCTL comes up. */
void app_net_wait_start(App *a)
{
    uint32_t now;

    if (!a || a->net_waiting) return;
    now = port_now_ms();
    a->net_waiting = 1;
    a->net_wait_since = now;
    a->net_wait_at = now - NET_WAIT_POLL_MS;  /* sample on the next frame */
    a->last_net_retry = now - 2000u;          /* kick APCTL at once */
    pf_logf("net: waiting for the Wi-Fi link");
}

void app_net_wait_retry(App *a)
{
    if (!a || !a->net_waiting) return;
    pf_logf("net: retry requested while waiting");
    a->net_wait_since = port_now_ms();   /* give the 15 s help another chance */
    a->net_wait_at = a->net_wait_since - NET_WAIT_POLL_MS;
    a->last_net_retry = a->net_wait_since - 2000u;
}

void app_net_poll(App *a)
{
    uint32_t now = port_now_ms();
    PortNetState ns;
    uint32_t stream_fail_age = 0;
    int stream_fail_count = 0;
    int was_vpn_up = a->vpn_up;
    if (a->startup_wifi_pending || a->startup_wifi_waiting) return;
    /* The system Wi-Fi dialog owns APCTL while it is open.  Do not reconnect
     * or ping underneath it: an external sceNetApctlConnect can make the
     * dialog close itself before the user picks a network. */
    if (a->netconf_active || a->netconf_disconnect_pending) return;
    if (a->netconf_save_profile && !a->netconf_active &&
        port_net_state() == PORT_NET_CONNECTED) {
        a->netconf_save_profile = 0;
        app_save_connected_profile(a);
    }
    if (a->net_waiting) {
        /* Sample fast and start APCTL without the outage grace: at boot the
         * first frame is what brings the saved profile up. */
        if (!pf_deadline_reached(a->net_wait_at, now, NET_WAIT_POLL_MS)) return;
        a->net_wait_at = now;
        ns = port_net_state();
        app_net_observe_state(a, ns, now);
        if (ns == PORT_NET_DOWN && port_wlan_switch_on() &&
            pf_deadline_reached(a->last_net_retry, now, 2000)) {
            a->last_net_retry = now;
            port_net_ensure(0);
        }
        if (ns == PORT_NET_CONNECTED) {
            a->net_waiting = 0;
            a->net_down = 0;
            a->net_loss_at = 0;
            a->last_net_poll = now;
            pf_logf("net: link is up; reloading");
            if (!app_playback_active(a)) app_toast(a, "Wi-Fi connected", 0);
            app_retry_current(a);
        }
        return;
    }
    if (!pf_deadline_reached(a->last_net_poll, now, NET_POLL_MS)) return;
    a->last_net_poll = now;
    if (a->worker) {
        NwStats st;
        nw_get_stats(a->worker, &st);
        a->vpn_enabled = st.vpn_enabled;
        a->vpn_up = st.vpn_up;
        a->vpn_error = st.vpn_error[0] && !st.vpn_up;
        stream_fail_age = st.stream_fail_age_ms;
        stream_fail_count = st.stream_fail_count;
    }
    if (!a->vpn_enabled || !a->vpn_up) {
        a->vpn_home_retry_pending = 0;
    } else if (a->vpn_up && !was_vpn_up) {
        Page *p = app_page(a);
        if (p && p->id == PAGE_HOME && a->home_state != LOADED) {
            if (a->home_state == LOADING) {
                a->vpn_home_retry_pending = 1;
            } else {
                a->vpn_home_retry_pending = 0;
                a->home_state = LOAD_IDLE;
                p->load = LOAD_IDLE;
                pf_logf("home: retry after VPN connected");
                app_load_home(a);
            }
        }
    }
    ns = port_net_state();
    app_net_observe_state(a, ns, now);
    if (ns == PORT_NET_CONNECTED &&
        stream_fail_count >= NET_STREAM_FAIL_COUNT &&
        stream_fail_age >= NET_STREAM_STALL_MS)
        app_net_reset_link(a, "stream stalled while connected", now);
    if (ns == PORT_NET_CONNECTED) {
        a->net_loss_at = 0;
    } else {
        /* Also on a cold start: the worker no longer runs port_net_ensure()
         * before its jobs, so this poll is what loads the network modules and
         * starts the saved profile. */
        if (!a->net_loss_at) a->net_loss_at = now ? now : 1;
        if (a->net_down ||
            pf_elapsed_ms_at_least(a->net_loss_at, now, NET_LOSS_GRACE_MS)) {
            if (!a->net_down) {
                a->net_down = 1;
                pf_logf("net: disconnected");
            }
            /* Sleep and Wi-Fi drops leave APCTL idle; kick the connection
             * again.  The worker is often the only other thread and cannot
             * do it while it is serving playback. */
            if (pf_deadline_reached(a->last_net_retry, now, 2000)) {
                a->last_net_retry = now;
                if (port_wlan_switch_on()) port_net_ensure(0);
            }
        }
    }
    if (a->net_down && ns == PORT_NET_CONNECTED) {
        a->net_down = 0;
        if (!app_playback_active(a))
            app_toast(a, "Network reconnected", 0);
        app_retry_current(a);
    }
    /* Idle PSP links drop after tens of seconds without traffic.  Streaming
     * and playback progress already carry traffic; this covers browsing. */
    if (a->worker && a->cfg.conn.host[0] && !a->net_down &&
        a->video_state != 1 && a->video_state != 2 &&
        pf_deadline_reached(a->last_ping_ms, now, KEEPALIVE_MS)) {
        a->last_ping_ms = now;
        nw_request_ping(a->worker);
    }
}
