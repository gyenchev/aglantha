/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "model/nw_internal.h"
#include "model/bandwidth.h"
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

void nw_job_auth(NetWorker *w, NetJob *j)
{
    char err[API_ERR_MAX] = "";
    PfResult r;
    nw_lock(w);
    w->api.on_auth = nw_auth_cb;
    w->api.on_auth_ud = w;
    nw_unlock(w);
    r = api_authenticate(&w->api, err, sizeof(err));
    if (r != PF_OK) {
        pf_logf("auth failed: %s", err);
        nw_post_error(w, j->req, NJ_AUTH, err[0] ? err : pf_result_str(r));
    } else {
        nw_lock(w);
        w->conn = w->api.conn;
        nw_unlock(w);
        pf_logf("auth ok");
    }
}

void nw_job_home(NetWorker *w, NetJob *j)
{
    HomeData tmp;
    char err[API_ERR_MAX] = "";
    PfResult r = api_home(&w->api, &tmp, (unsigned)j->flags, err, sizeof(err));
    if (r != PF_OK) {
        pf_logf("home failed: %s", err);
        nw_post_error(w, j->req, NJ_HOME, err);
        return;
    }
    nw_lock(w);
    w->home = tmp;
    w->home_req = j->req;
    w->home_ready = 1;
    nw_unlock(w);
    pf_logf("home: %d libraries, %d resume, %d nextup, %d latest",
            tmp.library_count, tmp.resume_count, tmp.nextup_count, tmp.latest_count);
}

void nw_job_list(NetWorker *w, NetJob *j)
{
    ListData tmp;
    char err[API_ERR_MAX] = "";
    PfResult r = api_list(&w->api, j->parent, j->recursive, j->include,
                          j->search, j->start, j->limit, j->sort, j->filter,
                          &tmp, err, sizeof(err));
    if (r != PF_OK) {
        pf_logf("list failed: %s", err);
        nw_post_error(w, j->req, NJ_LIST, err);
        return;
    }
    nw_lock(w);
    w->list = tmp;
    w->list_req = j->req;
    w->list_ready = 1;
    nw_unlock(w);
    pf_logf("list: %d items (%d total)", tmp.count, tmp.total);
}

void nw_job_search(NetWorker *w, NetJob *j)
{
    SearchData tmp;
    char err[API_ERR_MAX] = "";
    PfResult r = api_search(&w->api, j->search, j->parent, j->start, j->limit,
                            &tmp, err, sizeof(err));
    if (r != PF_OK) {
        pf_logf("search failed: %s", err);
        nw_post_error(w, j->req, NJ_SEARCH, err);
        return;
    }
    nw_lock(w);
    w->search = tmp;
    w->search_req = j->req;
    w->search_ready = 1;
    nw_unlock(w);
    pf_logf("search: '%s' %d items at %d (%d total)", j->search, tmp.count,
            tmp.start, tmp.total);
}

void nw_job_detail(NetWorker *w, NetJob *j){
    ItemDetail tmp;
    char err[API_ERR_MAX] = "";
    PfResult r;
    pf_logf("detail: fetch %s", j->id);
    pf_log_flush();
    r = api_detail(&w->api, j->id, &tmp, err, sizeof(err));
    if (r != PF_OK) {
        pf_logf("detail failed: %s", err);
        nw_post_error(w, j->req, NJ_DETAIL, err);
        return;
    }
    nw_lock(w);
    w->detail = tmp;
    w->detail_req = j->req;
    w->detail_ready = 1;
    nw_unlock(w);
}

void nw_job_play_next(NetWorker *w, NetJob *j)
{
    Item tmp;
    char err[API_ERR_MAX] = "";
    PfResult r = api_play_next(&w->api, j->id, j->item_type, &tmp, err, sizeof(err));
    if (r != PF_OK && r != PF_E_NOTFOUND) {
        pf_logf("play next failed: %s", err);
        nw_post_error(w, j->req, NJ_PLAY_NEXT, err);
        return;
    }
    nw_lock(w);
    memset(&w->play_next, 0, sizeof(w->play_next));
    w->play_next.req = j->req;
    w->play_next.ok = r == PF_OK;
    if (r == PF_OK) w->play_next.item = tmp;
    w->play_next_ready = 1;
    nw_unlock(w);
    if (r == PF_OK) pf_logf("play next: %s", tmp.name);
    else pf_logf("play next: nothing to play");
}

void nw_job_playback(NetWorker *w, NetJob *j)
{
    Item item;
    PfPlaybackSource src;
    char err[API_ERR_MAX] = "";
    PfResult r;

    memset(&item, 0, sizeof(item));
    pf_strlcpy(item.id, j->id, sizeof(item.id));
    r = api_playback_info(&w->api, &item, j->bitrate, j->ticks,
                          j->audio_index, j->sub_index, &src, err,
                          sizeof(err));
    nw_lock(w);
    memset(&w->playback, 0, sizeof(w->playback));
    w->playback.req = j->req;
    w->playback.ok = r == PF_OK;
    if (r == PF_OK) w->playback.src = src;
    else pf_strlcpy(w->playback.err, err, sizeof(w->playback.err));
    w->playback_ready = 1;
    nw_unlock(w);
    if (r == PF_OK)
        pf_logf("playback: ready %s", src.direct ? "direct" : "transcode");
    else
        pf_logf("playback: failed: %s", err);
}

void nw_job_subtitle(NetWorker *w, NetJob *j)
{
    char api_path[800], path[1000], err[API_ERR_MAX] = "";
    const char *media;
    size_t len = 0;
    PfResult r;

    if (!w->subtext) {
        w->subtext = (char *)pf_mem_alloc(NW_SUBTEXT_CAP);
        if (!w->subtext) {
            nw_post_subtitle(w, j->req, 0, NULL, 0, "No memory for subtitles");
            return;
        }
        w->subtext_cap = NW_SUBTEXT_CAP;
    }
    media = j->parent[0] ? j->parent : j->id;
    snprintf(api_path, sizeof(api_path),
             "/Videos/%s/%s/Subtitles/%d/Stream.srt", j->id, media,
             j->sub_index);
    pf_conn_path(&w->api.conn, api_path, path, sizeof(path));
    r = api_fetch_path(&w->api, path, (uint8_t *)w->subtext,
                       w->subtext_cap - 1, &len, err, sizeof(err));
    if (r != PF_OK || len == 0) {
        pf_logf("subtitles: track %d fetch failed: %s", j->sub_index,
                err[0] ? err : pf_result_str(r));
        nw_post_subtitle(w, j->req, 0, NULL, 0,
                      err[0] ? err : "Subtitle track is not available");
        return;
    }
    w->subtext[len] = 0;
    pf_logf("subtitles: track %d fetched %u bytes", j->sub_index,
            (unsigned)len);
    nw_post_subtitle(w, j->req, 1, w->subtext, len, NULL);
}

void nw_job_mark(NetWorker *w, NetJob *j)
{
    MarkResult mr;
    char err[API_ERR_MAX] = "";
    int favorite = j->kind == NJ_MARK_FAV;
    PfResult r = favorite
        ? api_set_favorite(&w->api, j->id, j->value, &mr, err, sizeof(err))
        : api_set_played(&w->api, j->id, j->value, &mr, err, sizeof(err));
    if (r != PF_OK) {
        pf_logf("mark failed: %s", err);
        nw_post_mark(w, j->req, j->id, favorite, j->value, 0, err);
        return;
    }
    nw_post_mark(w, j->req, j->id, favorite, j->value, 1, NULL);
}

void nw_job_bandwidth(NetWorker *w, NetJob *j)
{
    NwBandwidthEvent ev;
    uint8_t *buf;
    uint32_t total_bytes = 0, total_ms = 0;
    char err[API_ERR_MAX] = "";
    int i, r = PF_OK;

    memset(&ev, 0, sizeof(ev));
    ev.req = j->req;
    nw_lock(w);
    /* When the VPN is enabled the worker fails closed and sends every request
     * through the tunnel, so the measurement describes that path. */
    ev.via_vpn = w->vpn_enabled;
    w->bw_running = 1;
    w->bw_progress = 0;
    nw_unlock(w);

    buf = (uint8_t *)pf_mem_alloc(NW_BW_SAMPLE_BYTES);
    if (!buf) {
        snprintf(ev.err, sizeof(ev.err), "No memory for the bandwidth test");
        nw_post_bandwidth(w, &ev);
        return;
    }

    /* A dead or very slow sample must not sit on the worker for the normal
     * 45 s HTTP budget; the test reports a timeout and leaves the link alone. */
    pf_http_set_timeout(NW_BW_TIMEOUT_MS);
    for (i = 0; i < NW_BW_SAMPLES; i++) {
        uint32_t started = port_now_us();
        uint32_t elapsed;
        size_t len = 0;
        int fallback = 0;

        r = api_bandwidth_test(&w->api, j->id, NW_BW_SAMPLE_BYTES, buf,
                               NW_BW_SAMPLE_BYTES, &len, &fallback, err,
                               sizeof(err));
        elapsed = pf_elapsed_us(started, port_now_us()) / 1000u;
        if (elapsed == 0) elapsed = 1;
        if (r != PF_OK) break;
        if (len < 16 * 1024) {
            snprintf(err, sizeof(err),
                     "The server returned too little data for a bandwidth test");
            r = PF_E_PARSE;
            break;
        }
        if (fallback) ev.fallback = 1;
        total_bytes += (uint32_t)len;
        total_ms += elapsed;
        nw_lock(w);
        w->bw_progress = (i + 1) * 99 / NW_BW_SAMPLES;
        nw_unlock(w);
    }
    pf_http_set_timeout(0);
    pf_mem_free(buf);

    if (r == PF_OK) {
        ev.ok = 1;
        ev.bytes = total_bytes;
        ev.elapsed_ms = total_ms;
        ev.kbps = pf_bandwidth_kbps(total_bytes, total_ms);
        ev.quality = pf_bandwidth_quality(ev.kbps);
        ev.suggested_kbps = pf_bandwidth_suggest_kbps(ev.kbps);
        pf_logf("bandwidth: %u bytes in %u ms = %d kbps (%s)%s, suggest %d kbps%s",
                (unsigned)total_bytes, (unsigned)total_ms, ev.kbps,
                pf_bandwidth_quality_name(ev.quality),
                ev.via_vpn ? " via VPN" : "", ev.suggested_kbps,
                ev.fallback ? " (download fallback)" : "");
    } else {
        ev.ok = 0;
        pf_strlcpy(ev.err, err[0] ? err : pf_result_str(r), sizeof(ev.err));
        pf_logf("bandwidth: failed: %s", ev.err);
    }
    nw_post_bandwidth(w, &ev);
}

void nw_job_ping(NetWorker *w)
{
    char err[API_ERR_MAX] = "";
    PfResult r;
    if (port_net_state() != PORT_NET_CONNECTED) return;
    r = api_public_info(&w->api, err, sizeof(err));
    if (r != PF_OK) {
        uint32_t now = port_now_ms();
        if (!w->ping_log_ms ||
            pf_elapsed_ms_at_least(w->ping_log_ms, now, 60000u)) {
            w->ping_log_ms = now;
            pf_logf("keepalive: %s", err[0] ? err : "request failed");
        }
    }
}
