/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "model/nw_internal.h"
#include "io/net.h"
#include "io/http.h"
#include "vpn/vpn.h"
#include "jelly/image.h"
#include "jelly/hls.h"
#include "jelly/mp4.h"
#include "jelly/videostream.h"
#include "jelly/audiostream.h"
#include "jelly/playback_cache.h"
#include "base/mem.h"
#include "base/log.h"
#include "port/port.h"

void nw_vpn_refresh_stats(NetWorker *w)
{
    WgStats vs;
    uint32_t now = port_now_ms();
    vpn_get_stats(&vs);
    if (w->vpn_sample_ms == 0) {
        w->vpn_sample_ms = now;
        w->vpn_sample_rx = vs.rx_bytes;
        w->vpn_sample_tx = vs.tx_bytes;
    } else if (pf_elapsed_ms_at_least(w->vpn_sample_ms, now, 1000u)) {
        uint32_t dt = (uint32_t)(now - w->vpn_sample_ms);
        uint64_t drx = vs.rx_bytes >= w->vpn_sample_rx
                     ? vs.rx_bytes - w->vpn_sample_rx : 0;
        uint64_t dtx = vs.tx_bytes >= w->vpn_sample_tx
                     ? vs.tx_bytes - w->vpn_sample_tx : 0;
        uint64_t rx_kbps = drx * 8ULL / (dt ? dt : 1);
        uint64_t tx_kbps = dtx * 8ULL / (dt ? dt : 1);
        w->vpn_rx_rate[w->vpn_rate_head] = (uint32_t)PF_MINV(rx_kbps, 0xFFFFFFFFULL);
        w->vpn_tx_rate[w->vpn_rate_head] = (uint32_t)PF_MINV(tx_kbps, 0xFFFFFFFFULL);
        w->vpn_rate_head = (w->vpn_rate_head + 1) % NW_VPN_RATE_SAMPLES;
        if (w->vpn_rate_count < NW_VPN_RATE_SAMPLES) w->vpn_rate_count++;
        w->vpn_sample_ms = now;
        w->vpn_sample_rx = vs.rx_bytes;
        w->vpn_sample_tx = vs.tx_bytes;
    }
    {
        char vstate[24] = "", verr[160] = "";
        if (w->vpn_enabled) {
            pf_net_vpn_lock();
            pf_strlcpy(vstate, vpn_state(), sizeof(vstate));
            pf_strlcpy(verr, vpn_error(), sizeof(verr));
            pf_net_vpn_unlock();
        }
        nw_lock(w);
        w->vpn_stats = vs;
        /* The page reads these without waiting for a job, so a tunnel that is
         * handshaking or errored shows the truth immediately. */
        if (w->vpn_enabled) {
            pf_strlcpy(w->vpn_state, vstate, sizeof(w->vpn_state));
            pf_strlcpy(w->vpn_error, verr, sizeof(w->vpn_error));
        }
        nw_unlock(w);
    }
}

static void post_vpn_test(NetWorker *w, const NwVpnTestEvent *ev)
{
    nw_lock(w);
    w->vpn_test = *ev;
    w->vpn_test_ready = 1;
    nw_unlock(w);
    port_sema_post(w->wake);
}

void nw_job_vpn_test(NetWorker *w, NetJob *j)
{
    NwVpnTestEvent ev;
    PfHttpResult hr;
    PfResult r;
    char err[160];
    static uint8_t body[4096];
    memset(&ev, 0, sizeof(ev));
    memset(&hr, 0, sizeof(hr));
    ev.req = j->req;
    if (!w->vpn_enabled) {
        snprintf(ev.msg, sizeof(ev.msg), "VPN is off");
        post_vpn_test(w, &ev);
        return;
    }
    if (port_net_state() != PORT_NET_CONNECTED) {
        snprintf(ev.msg, sizeof(ev.msg), "Wi-Fi is not connected");
        post_vpn_test(w, &ev);
        return;
    }
    err[0] = 0;
    memset(body, 0, sizeof(body));
    r = pf_http_request(&w->api.conn, "GET", "/System/Info/Public",
                        NULL, NULL, 0, body, sizeof(body) - 1, &hr, err,
                        sizeof(err));
    ev.ok = r == PF_OK && hr.status == 200;
    ev.status = hr.status;
    if (ev.ok) {
        pf_strlcpy(ev.msg, "Jellyfin answered through the tunnel",
                   sizeof(ev.msg));
    } else {
        if (hr.status)
            snprintf(ev.msg, sizeof(ev.msg), "%s (HTTP %d)",
                     err[0] ? err : "Request failed", hr.status);
        else
            snprintf(ev.msg, sizeof(ev.msg), "%s",
                     err[0] ? err : "Request failed");
    }
    pf_logf("vpn test: ok=%d status=%d %s", ev.ok, ev.status, ev.msg);
    post_vpn_test(w, &ev);
}

static int nw_vpn_sync_unlocked(NetWorker *w, char *err, size_t errcap)
{
    int retry;
    if (!w->vpn_enabled) {
        if (vpn_started()) vpn_stop();
        nw_lock(w);
        w->vpn_active = 0;
        w->vpn_retry = 0;
        w->vpn_last_path[0] = 0;
        w->vpn_state[0] = 0;
        w->vpn_error[0] = 0;
        w->vpn_sample_ms = 0;
        w->vpn_rate_head = w->vpn_rate_count = 0;
        memset(w->vpn_rx_rate, 0, sizeof(w->vpn_rx_rate));
        memset(w->vpn_tx_rate, 0, sizeof(w->vpn_tx_rate));
        nw_unlock(w);
        pf_net_use_vpn(0);
        return 0;
    }
    nw_lock(w);
    retry = w->vpn_retry;
    w->vpn_retry = 0;
    nw_unlock(w);
    if (retry) {
        if (vpn_started()) vpn_stop();
        nw_lock(w);
        w->vpn_active = 0;
        w->vpn_last_path[0] = 0;
        nw_unlock(w);
    }
    if (vpn_started() && w->vpn_active &&
        !strcmp(w->vpn_last_path, w->vpn_config_path)) {
        pf_net_use_vpn(1);
        return 0;
    }
    if (vpn_started()) vpn_stop();
    nw_lock(w);
    w->vpn_active = 0;
    nw_unlock(w);
    if (vpn_start(w->vpn_config_path, err, errcap) != PF_OK) {
        nw_lock(w);
        pf_strlcpy(w->vpn_error, err[0] ? err : "VPN failed to start",
                   sizeof(w->vpn_error));
        pf_strlcpy(w->vpn_state, "error", sizeof(w->vpn_state));
        nw_unlock(w);
        /* Fail closed: never silently fall back to LAN when VPN is enabled. */
        pf_net_use_vpn(1);
        return -1;
    }
    nw_lock(w);
    w->vpn_active = 1;
    w->vpn_error[0] = 0;
    pf_strlcpy(w->vpn_last_path, w->vpn_config_path, sizeof(w->vpn_last_path));
    pf_strlcpy(w->vpn_state, vpn_state(), sizeof(w->vpn_state));
    nw_unlock(w);
    pf_net_use_vpn(1);
    return 0;
}

int nw_vpn_sync(NetWorker *w, char *err, size_t errcap)
{
    int r, fast;
    /* The common case is an unchanged, already-running tunnel.  Do not queue
     * behind the stream lane's VPN lock just to rediscover that. */
    nw_lock(w);
    fast = w->vpn_enabled && w->vpn_active && !w->vpn_retry &&
           !strcmp(w->vpn_last_path, w->vpn_config_path);
    nw_unlock(w);
    if (fast && vpn_started()) {
        pf_net_use_vpn(1);
        return 0;
    }
    pf_net_vpn_lock();
    r = nw_vpn_sync_unlocked(w, err, errcap);
    pf_net_vpn_unlock();
    return r;
}

void nw_vpn_maintain(void)
{
    pf_net_vpn_lock();
    if (vpn_started() && port_net_state() == PORT_NET_CONNECTED)
        vpn_maintenance();
    pf_net_vpn_unlock();
}
