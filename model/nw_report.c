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

void nw_request_report(NetWorker *w, const PfPlaybackReport *report)
{
    if (!w || !report) return;
    nw_lock(w);
    if (report->kind == 2 &&
        (int32_t)(report->seq - w->report_last_seq) > 0) {
        /* Stop is a barrier: progress queued before it must not arrive after
         * it and re-create the server's Now Playing session. */
        w->report_last_seq = report->seq;
    }
    if (w->report_count >= NW_REPORT_EVENTS) {
        if (report->kind != 2) {
            nw_unlock(w);
            pf_logf("report: queue full, dropping report %u",
                    (unsigned)report->seq);
            return;
        }
        /* Never lose the stop report; discard the oldest pending entry. */
        w->report_head = (w->report_head + 1) % NW_REPORT_EVENTS;
        w->report_count--;
    }
    w->reports[w->report_tail] = *report;
    w->report_tail = (w->report_tail + 1) % NW_REPORT_EVENTS;
    w->report_count++;
    nw_unlock(w);
    port_sema_post(w->lanes[NW_LANE_CONTROL].wake);
}

void nw_wait_reports(NetWorker *w, int timeout_ms)
{
    uint32_t start;
    if (!w) return;
    start = port_now_ms();
    for (;;) {
        int pending;
        nw_lock(w);
        pending = w->report_count;
        nw_unlock(w);
        if (pending <= 0) return;
        if (pf_elapsed_ms_at_least(start, port_now_ms(), (uint32_t)timeout_ms))
            return;
        port_sleep_ms(10);
    }
}

void nw_drain_reports(NetWorker *w)
{
    for (;;) {
        PfPlaybackReport r;
        char err[API_ERR_MAX] = "";
        PfResult res;
        int have = 0;
        nw_lock(w);
        if (w->report_count > 0) {
            r = w->reports[w->report_head];
            have = 1;
        }
        nw_unlock(w);
        if (!have) return;
        nw_sync_lane_api(w, NW_LANE_CONTROL);

        if ((int32_t)(r.seq - w->report_last_seq) < 0) {
            pf_logf("report: dropping stale report %u", (unsigned)r.seq);
        } else {
            if (r.kind == 2)
                pf_logf("report: stop seq %u at %lld ticks",
                        (unsigned)r.seq, r.position_ticks);
            if (port_net_state() != PORT_NET_CONNECTED ||
                (w->vpn_enabled && !vpn_up())) {
                pf_logf("report: skipped, network is down");
            } else {
                res = api_report_playback(&w->ctl_api, &r, err, sizeof(err));
                if (res != PF_OK)
                    pf_logf("report: failed: %s",
                            err[0] ? err : "request failed");
            }
        }

        nw_lock(w);
        if (w->report_count > 0 &&
            w->reports[w->report_head].seq == r.seq) {
            w->report_head = (w->report_head + 1) % NW_REPORT_EVENTS;
            w->report_count--;
        }
        if ((int32_t)(r.seq - w->report_last_seq) > 0)
            w->report_last_seq = r.seq;
        nw_unlock(w);
    }
}
