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

static int stream_error_is_transient(NetWorker *w, PfResult r)
{
    if (pf_result_is_transient(r)) return 1;
    /* A 5xx or 429 on one segment is usually a busy server; retry it the
     * same way as a dropped connection instead of failing playback. */
    if (r == PF_E_HTTP) {
        int status = w ? w->stream_api.last_http : 0;
        return status == 408 || status == 429 || status >= 500;
    }
    return 0;
}

static void stream_link_fail(NetWorker *w, PfResult r)
{
    uint32_t now;
    if (!w || r == PF_E_HTTP) return;
    now = port_now_ms();
    nw_lock(w);
    if (!w->stream_fail_at) w->stream_fail_at = now ? now : 1;
    if (w->stream_fail_count < 100) w->stream_fail_count++;
    nw_unlock(w);
}

static void stream_link_ok(NetWorker *w)
{
    if (!w) return;
    nw_lock(w);
    w->stream_fail_at = 0;
    w->stream_fail_count = 0;
    nw_unlock(w);
}

/* Fetches one segment while riding out Wi-Fi and VPN outages.  The ring keeps
 * playing what is already buffered; if it drains the decoder simply waits
 * here.  Returns PF_E_CANCEL when the user left, PF_E_NOTFOUND so the caller
 * can refresh the playlist, or a real error when recovery is impossible. */
/* Fetches a bounded window, riding out Wi-Fi/VPN outages.  A playlist refill
 * can take a few seconds for a long film, so it needs the same protection as
 * a segment fetch. */
PfResult nw_stream_fetch_window(NetWorker *w, const char *url,
                                PfHlsWindow *win, char *arena, size_t cap,
                                int skip_index, int skip_ms,
                                uint32_t deadline_ms,
                                char *err, size_t errcap)
{
    int announced = 0;
    uint32_t began = port_now_ms();
    for (;;) {
        PfResult r;
        PortNetState ns;

        if (nw_job_cancelled(w)) {
            stream_link_ok(w);
            return PF_E_CANCEL;
        }
        if (deadline_ms && pf_deadline_reached(began, port_now_ms(), deadline_ms))
            return PF_E_TIMEOUT;
        ns = port_net_state();
        if (ns != PORT_NET_CONNECTED) {
            if (!announced) {
                pf_logf("stream: playlist paused, Wi-Fi %s",
                        ns == PORT_NET_CONNECTING ? "reconnecting" : "is down");
                announced = 1;
            }
            nw_stream_stage(w, 0, 0, "Waiting for Wi-Fi");
        } else {
            /* A retry must not append to a partially read window. */
            pf_hls_window_init(win, arena, cap, skip_index, skip_ms);
            r = api_fetch_playlist_window(&w->stream_api, url, win, err, errcap);
            if (r == PF_OK || r == PF_E_NOTFOUND) {
                stream_link_ok(w);
                if (r == PF_OK && announced)
                    pf_logf("stream: playlist fetch resumed");
                return r;
            }
            if (!stream_error_is_transient(w, r)) {
                stream_link_ok(w);
                return r;
            }
            stream_link_fail(w, r);
            if (!announced) {
                pf_logf("stream: playlist paused: %s",
                        err[0] ? err : pf_result_str(r));
                announced = 1;
            }
            nw_stream_stage(w, 0, 0,
                            w->vpn_enabled && !vpn_up() ? "Reconnecting VPN"
                                                        : "Waiting for network");
        }
        port_wait_hook();
        port_sleep_ms(NW_SEGMENT_RETRY_MS);
    }
}

PfResult nw_stream_fetch_segment(NetWorker *w, PfVideoStream *stream,
                                 const char *url, size_t *len,
                                 uint32_t deadline_ms,
                                 char *err, size_t errcap)
{
    int announced = 0;
    uint32_t began = port_now_ms();
    for (;;) {
        PfResult r;
        PortNetState ns;
        int buffered = stream ? (int)pf_vstream_buffered_ms(stream) : 0;

        if (nw_job_cancelled(w)) {
            stream_link_ok(w);
            return PF_E_CANCEL;
        }
        if (deadline_ms && pf_deadline_reached(began, port_now_ms(), deadline_ms))
            return PF_E_TIMEOUT;
        ns = port_net_state();
        if (ns != PORT_NET_CONNECTED) {
            if (!announced) {
                pf_logf("stream: paused, Wi-Fi %s",
                        ns == PORT_NET_CONNECTING ? "reconnecting" : "is down");
                announced = 1;
            }
            nw_stream_stage(w, 0, buffered, "Waiting for Wi-Fi");
        } else {
            r = api_fetch_path(&w->stream_api, url, w->seg, NW_SEG_CAP, len, err,
                               errcap);
            if (r == PF_OK) {
                stream_link_ok(w);
                if (announced) {
                    pf_logf("stream: segment fetch resumed");
                    pf_log_flush();
                }
                return r;
            }
            if (!stream_error_is_transient(w, r)) {
                stream_link_ok(w);
                return r;
            }
            stream_link_fail(w, r);
            if (!announced) {
                pf_logf("stream: paused: %s", err[0] ? err : pf_result_str(r));
                announced = 1;
            }
            /* A VPN drop keeps Wi-Fi connected; retrying the fetch performs a
             * fresh WireGuard handshake inside vpn_tcp_connect(). */
            nw_stream_stage(w, 0, buffered,
                            w->vpn_enabled && !vpn_up() ? "Reconnecting VPN"
                                                        : "Waiting for network");
        }
        port_wait_hook();
        port_sleep_ms(NW_SEGMENT_RETRY_MS);
    }
}
