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

void nw_post_error(NetWorker *w, int req, int kind, const char *msg)
{
    NwError *e;
    nw_lock(w);
    e = &w->errs[w->err_tail];
    memset(e, 0, sizeof(*e));
    e->req = req;
    e->kind = kind;
    pf_strlcpy(e->msg, msg ? msg : "error", sizeof(e->msg));
    w->err_tail = (w->err_tail + 1) % NW_ERROR_EVENTS;
    if (w->err_count == NW_ERROR_EVENTS) {
        w->err_head = (w->err_head + 1) % NW_ERROR_EVENTS;
    } else {
        w->err_count++;
    }
    nw_unlock(w);
}

void nw_get_stats(NetWorker *w, NwStats *out)
{
    WgStats live;
    if (!w || !out) return;
    /* vpn_get_stats copies a lock-protected snapshot; it never touches the
     * engine, so the UI can read it while a request is blocked in the worker. */
    vpn_get_stats(&live);
    nw_lock(w);
    if (live.peer_count || live.up || live.address[0])
        w->vpn_stats = live;
    out->running = w->running;
    out->jobs_done = w->jobs_done;
    out->pending = w->job_count;
    out->cache_entries = 0;
    out->cache_hits = out->cache_misses = 0;
    out->cache_bytes = out->cache_max = 0;
    if (w->cache)
        poster_cache_stats(w->cache, &out->cache_entries, &out->cache_bytes,
                           &out->cache_max, &out->cache_hits, &out->cache_misses);
    out->vpn_enabled = w->vpn_enabled;
    pf_strlcpy(out->vpn_state, w->vpn_enabled ? w->vpn_state : "off",
               sizeof(out->vpn_state));
    pf_strlcpy(out->vpn_error, w->vpn_error, sizeof(out->vpn_error));
    out->vpn_up = w->vpn_enabled && (vpn_up() || w->vpn_stats.up);
    out->vpn_rx_bytes = w->vpn_stats.rx_bytes;
    out->vpn_tx_bytes = w->vpn_stats.tx_bytes;
    out->vpn_rx_packets = w->vpn_stats.rx_packets;
    out->vpn_tx_packets = w->vpn_stats.tx_packets;
    out->vpn_handshake_ms = w->vpn_stats.handshake_ms;
    out->vpn_last_recv_ms = w->vpn_stats.last_recv_ms;
    out->vpn_tx_counter = w->vpn_stats.tx_counter;
    out->vpn_rx_counter = w->vpn_stats.rx_counter;
    out->vpn_endpoint_port = w->vpn_stats.endpoint_port;
    pf_strlcpy(out->vpn_endpoint, w->vpn_stats.endpoint_host,
               sizeof(out->vpn_endpoint));
    out->vpn_peer_count = w->vpn_stats.peer_count;
    if (out->vpn_peer_count > NW_VPN_PEERS) out->vpn_peer_count = NW_VPN_PEERS;
    {
        int i;
        for (i = 0; i < out->vpn_peer_count; i++) {
            WgPeerStats *s = &w->vpn_stats.peers[i];
            NwVpnPeer *d = &out->vpn_peers[i];
            pf_strlcpy(d->public_key, s->public_key, sizeof(d->public_key));
            pf_strlcpy(d->endpoint, s->endpoint_host, sizeof(d->endpoint));
            d->endpoint_port = s->endpoint_port;
            d->up = s->up;
            d->handshaking = s->handshaking;
            d->handshake_ms = s->handshake_ms;
            d->last_recv_ms = s->last_recv_ms;
            d->rx_bytes = s->rx_bytes;
            d->tx_bytes = s->tx_bytes;
            d->rx_packets = s->rx_packets;
            d->tx_packets = s->tx_packets;
            d->rekeys = s->rekeys;
            d->cookies = s->cookies;
            d->retries = s->retries;
            d->drops = s->drops;
            pf_strlcpy(d->allowed, s->allowed, sizeof(d->allowed));
        }
    }
    out->vpn_rekeys = w->vpn_stats.rekeys;
    out->vpn_cookies = w->vpn_stats.cookies;
    out->vpn_attempts = w->vpn_stats.attempts;
    out->vpn_drops_queue = w->vpn_stats.drops_queue;
    out->vpn_drops_replay = w->vpn_stats.drops_replay;
    out->vpn_drops_decrypt = w->vpn_stats.drops_decrypt;
    out->vpn_drops_allowed = w->vpn_stats.drops_allowed;
    out->vpn_drops_malformed = w->vpn_stats.drops_malformed;
    out->vpn_socket_reopens = w->vpn_stats.socket_reopens;
    out->vpn_rate_head = w->vpn_rate_head;
    out->vpn_rate_count = w->vpn_rate_count;
    memcpy(out->vpn_rx_rate_kbps, w->vpn_rx_rate, sizeof(w->vpn_rx_rate));
    memcpy(out->vpn_tx_rate_kbps, w->vpn_tx_rate, sizeof(w->vpn_tx_rate));
    pf_strlcpy(out->vpn_address, w->vpn_stats.address, sizeof(out->vpn_address));
    pf_strlcpy(out->vpn_dns, w->vpn_stats.dns, sizeof(out->vpn_dns));
    out->vpn_mtu = w->vpn_stats.mtu;
    {
        const char *p = w->vpn_config_path;
        const char *slash = strrchr(p, '/');
        const char *bslash = strrchr(p, '\\');
        if (bslash > slash) slash = bslash;
        pf_strlcpy(out->vpn_profile, slash ? slash + 1 : p,
                   sizeof(out->vpn_profile));
    }
    nw_unlock(w);
}

int nw_take_vpn_test(NetWorker *w, NwVpnTestEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->vpn_test_ready) {
        *out = w->vpn_test;
        w->vpn_test_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

void nw_post_image(NetWorker *w, int req, int slot, int ok, const char *id, int backdrop)
{
    NwImageEvent *e;
    (void)backdrop;
    nw_lock(w);
    e = &w->images[w->image_tail];
    memset(e, 0, sizeof(*e));
    e->req = req;
    e->slot = slot;
    e->ok = ok;
    pf_strlcpy(e->id, id ? id : "", sizeof(e->id));
    w->image_tail = (w->image_tail + 1) % NW_IMAGE_EVENTS;
    if (w->image_count == NW_IMAGE_EVENTS) {
        w->image_head = (w->image_head + 1) % NW_IMAGE_EVENTS;
    } else {
        w->image_count++;
    }
    nw_unlock(w);
}

void nw_post_mark(NetWorker *w, int req, const char *id, int favorite, int value,
                  int ok, const char *err)
{
    NwMarkEvent *e;
    nw_lock(w);
    e = &w->marks[w->mark_tail];
    memset(e, 0, sizeof(*e));
    e->req = req;
    e->ok = ok;
    e->favorite = favorite;
    e->value = value;
    pf_strlcpy(e->id, id ? id : "", sizeof(e->id));
    pf_strlcpy(e->err, err ? err : "", sizeof(e->err));
    w->mark_tail = (w->mark_tail + 1) % NW_MARK_EVENTS;
    if (w->mark_count == NW_MARK_EVENTS) {
        w->mark_head = (w->mark_head + 1) % NW_MARK_EVENTS;
    } else {
        w->mark_count++;
    }
    nw_unlock(w);
}

void nw_post_subtitle(NetWorker *w, int req, int ok, const char *data,
                      size_t len, const char *err)
{
    char *copy = NULL;

    /* Copy before taking the lock so a large subtitle does not stall the UI.
     * The receiver owns the copy and frees it with pf_mem_free(). */
    if (ok && data && len != (size_t)-1) {
        copy = (char *)pf_mem_alloc(len + 1);
        if (copy) {
            memcpy(copy, data, len);
            copy[len] = 0;
        } else {
            ok = 0;
            err = "No memory for subtitles";
        }
    } else if (ok) {
        ok = 0;
        err = "Subtitle fetch failed";
    }

    nw_lock(w);
    if (w->subtitle_ready) {
        pf_mem_free((void *)w->subtitle.data);
        w->subtitle.data = NULL;
        w->subtitle_ready = 0;
    }
    memset(&w->subtitle, 0, sizeof(w->subtitle));
    w->subtitle.req = req;
    w->subtitle.ok = ok;
    if (ok) {
        w->subtitle.data = copy;
        w->subtitle.len = len;
    } else {
        pf_strlcpy(w->subtitle.err, err && err[0] ? err : "Subtitle fetch failed",
                   sizeof(w->subtitle.err));
    }
    w->subtitle_ready = 1;
    nw_unlock(w);
}

int nw_take_home(NetWorker *w, int *req, HomeData *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->home_ready) {
        *out = w->home;
        if (req) *req = w->home_req;
        w->home_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

int nw_take_list(NetWorker *w, int *req, ListData *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->list_ready) {
        *out = w->list;
        if (req) *req = w->list_req;
        w->list_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

int nw_take_detail(NetWorker *w, int *req, ItemDetail *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->detail_ready) {
        *out = w->detail;
        if (req) *req = w->detail_req;
        w->detail_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

int nw_take_play_next(NetWorker *w, NwItemEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->play_next_ready) {
        *out = w->play_next;
        w->play_next_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

int nw_take_playback(NetWorker *w, NwPlaybackEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->playback_ready) {
        *out = w->playback;
        w->playback_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

int nw_take_subtitle(NetWorker *w, NwSubtitleEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->subtitle_ready) {
        *out = w->subtitle;
        w->subtitle_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

int nw_take_video(NetWorker *w, NwVideoEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->video_ready) {
        *out = w->video;
        w->video_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

void nw_video_progress(NetWorker *w, int *ms, int *target, int *stage,
                       char *err, size_t errcap)
{
    if (!w) return;
    nw_lock(w);
    if (ms) *ms = w->stream_ms;
    if (target) *target = w->stream_target ? w->stream_target : NW_STREAM_TARGET_MS;
    if (stage) *stage = w->stream_stage;
    if (err && errcap) pf_strlcpy(err, w->stream_err, errcap);
    nw_unlock(w);
}

void nw_video_release(NetWorker *w)
{
    if (!w) return;
    nw_lock(w);
    pf_atomic_store(&w->stream_abort, 1);
    if (w->psmf) pf_vstream_abort((PfVideoStream *)w->psmf);
    if (w->abuf) pf_astream_abort((PfAudioStream *)w->abuf);
    /* Keep the allocation for the next stream: a download may still be
     * writing into it, and the worker is the only writer. */
    w->psmf_len = 0;
    memset(&w->video, 0, sizeof(w->video));
    w->video_ready = 0;
    nw_unlock(w);
}

int nw_take_image(NetWorker *w, NwImageEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->image_count > 0) {
        *out = w->images[w->image_head];
        /* ring is FIFO: reuse the oldest slot */
        w->image_head = (w->image_head + 1) % NW_IMAGE_EVENTS;
        w->image_count--;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

int nw_take_mark(NetWorker *w, NwMarkEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->mark_count > 0) {
        *out = w->marks[w->mark_head];
        w->mark_head = (w->mark_head + 1) % NW_MARK_EVENTS;
        w->mark_count--;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

int nw_take_session(NetWorker *w, NwSessionEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->session_ready) {
        *out = w->session;
        w->session_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

int nw_take_error(NetWorker *w, NwError *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->err_count > 0) {
        *out = w->errs[w->err_head];
        w->err_head = (w->err_head + 1) % NW_ERROR_EVENTS;
        w->err_count--;
        got = 1;
    }
    nw_unlock(w);
    return got;
}
