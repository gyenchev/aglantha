/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Support bundle: gathers a curated snapshot on the UI thread and lets the
 * worker write it to the Memory Stick, so the frame loop never blocks on I/O. */
#include "app/app_internal.h"
#include "base/log.h"
#include "base/mem.h"
#include "port/port.h"

#define DIAG_LOG_TAIL 2048

static const char *wifi_text(void)
{
    switch (port_net_state()) {
    case PORT_NET_CONNECTED: return "connected";
    case PORT_NET_CONNECTING: return "connecting";
    case PORT_NET_FAILED: return "failed";
    default: return "down";
    }
}

void app_diag_export(App *a)
{
    static char log_tail[DIAG_LOG_TAIL];
    DiagInfo d;
    NwStats st;
    PfMemStats ms;
    uint32_t free_bytes = 0, largest = 0;
    uint32_t playback_used = 0, playback_cap = 0;
    size_t len;

    if (!a) return;
    if (a->diag_exporting) {
        app_toast(a, "A support bundle is already being saved", 0);
        return;
    }
    if (!a->worker) {
        app_toast(a, "The network worker is not running", 1);
        return;
    }

    memset(&d, 0, sizeof(d));
    memset(&st, 0, sizeof(st));
    nw_get_stats(a->worker, &st);
    port_memory_info(&free_bytes, &largest);
    ms = pf_mem_stats();
    nw_cache_usage(a->worker, &playback_used, &playback_cap);

    d.generated_unix = port_wall_seconds();
    d.app_version = PF_VERSION;
    d.build_info = PF_BUILD_INFO;
    d.platform = port_platform_name();
    d.device_id = a->cfg.device_id;
    d.mem_free = free_bytes;
    d.mem_largest = largest;
    d.heap_now = ms.current_bytes;
    d.heap_peak = ms.peak_bytes;
    d.threads = (int)port_thread_count();
    d.uptime_s = pf_elapsed_ms(a->started_ms, port_now_ms()) / 1000u;
    d.frame_ms = a->frame_ms;
    d.frame_ms_max = a->frame_ms_max;
    d.fps = a->fps;
    d.server_name = a->cfg.conn.server_name;
    d.server_version = a->cfg.server_version;

    pf_diag_settings(&d.cfg, &a->cfg);

    d.net.wifi = wifi_text();
    d.net.vpn_state = st.vpn_state;
    d.net.vpn_enabled = st.vpn_enabled;
    d.net.vpn_up = st.vpn_up;
    d.net.peers = st.vpn.peer_count;
    d.net.rx_bytes = st.vpn.rx_bytes;
    d.net.tx_bytes = st.vpn.tx_bytes;
    d.net.vpn_handshake_age_s = st.vpn.handshake_ms
        ? (port_now_ms() - st.vpn.handshake_ms) / 1000u : 0;

    d.cache.poster_entries = st.cache_entries;
    d.cache.poster_bytes = st.cache_bytes;
    d.cache.poster_max = st.cache_max;
    d.cache.poster_hits = st.cache_hits;
    d.cache.poster_misses = st.cache_misses;
    d.cache.playback_bytes = playback_used;
    d.cache.playback_max = playback_cap;

    /* The log can name hosts and item ids; only attach it when the user asked
     * for logging, which is already off by default. */
    if (a->cfg.logging) {
        pf_log_ring(log_tail, sizeof(log_tail) - 1);
        d.log_tail = log_tail;
    }

    len = pf_diag_build(a->diag_bundle, sizeof(a->diag_bundle), &d);
    if (len == 0) {
        app_toast(a, "Could not build the support bundle", 1);
        return;
    }

    a->diag_req = app_next_req(a);
    a->diag_exporting = 1;
    nw_request_diag_export(a->worker, a->diag_req, a->diag_bundle);
    pf_logf("diag: export requested (%u bytes)", (unsigned)len);
    app_toast(a, "Saving the support bundle...", 0);
}

void app_take_diag(App *a)
{
    NwDiagEvent ev;
    if (!a || !a->worker) return;
    while (nw_take_diag(a->worker, &ev)) {
        if (ev.req != a->diag_req) continue;
        a->diag_exporting = 0;
        if (ev.ok) {
            app_toast(a, "Support bundle saved to aglantha-support.txt", 0);
            pf_logf("diag: %s", ev.path);
        } else {
            app_toast(a, ev.err[0] ? ev.err : "Could not save the support bundle",
                      1);
            pf_logf("diag: export failed: %s", ev.err);
        }
    }
}
