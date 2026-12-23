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
    int cache_entries = 0, cache_hits = 0, cache_misses = 0;
    uint32_t cache_bytes = 0, cache_max = 0;
    uint32_t now = port_now_ms();
    if (!w || !out) return;
    /* vpn_get_stats copies a lock-protected snapshot; it never touches the
     * engine, so the UI can read it while a request is blocked in the worker. */
    vpn_get_stats(&live);
    /* Read the cache counters before nw_lock(): nw_cache_stats() takes the
     * cache lock and may block on a Memory Stick write. */
    if (w->cache)
        nw_cache_stats(w, &cache_entries, &cache_bytes,
                       &cache_max, &cache_hits, &cache_misses);
    nw_lock(w);
    if (live.peer_count || live.up || live.address[0])
        w->vpn_stats = live;
    out->running = w->running;
    out->jobs_done = w->jobs_done;
    out->pending = 0;
    out->stream_fail_age_ms = w->stream_fail_at
        ? pf_elapsed_ms(w->stream_fail_at, now ? now : 1) : 0;
    out->stream_fail_count = w->stream_fail_count;
    {
        int li;
        for (li = 0; li < NW_LANE_COUNT; li++)
            out->pending += w->lanes[li].count;
    }
    out->bw_running = w->bw_running;
    out->bw_progress = w->bw_progress;
    out->preload_active = w->preload_active;
    out->preload_done = w->preload_done;
    out->preload_total = w->preload_total;
    out->cache_entries = cache_entries;
    out->cache_hits = cache_hits;
    out->cache_misses = cache_misses;
    out->cache_bytes = cache_bytes;
    out->cache_max = cache_max;
    out->vpn_enabled = w->vpn_enabled;
    pf_strlcpy(out->vpn_state, w->vpn_enabled ? w->vpn_state : "off",
               sizeof(out->vpn_state));
    pf_strlcpy(out->vpn_error, w->vpn_error, sizeof(out->vpn_error));
    out->vpn = w->vpn_stats;
    out->vpn_up = w->vpn_enabled && (vpn_up() || w->vpn_stats.up);
    out->vpn_rate_head = w->vpn_rate_head;
    out->vpn_rate_count = w->vpn_rate_count;
    memcpy(out->vpn_rx_rate_kbps, w->vpn_rx_rate, sizeof(w->vpn_rx_rate));
    memcpy(out->vpn_tx_rate_kbps, w->vpn_tx_rate, sizeof(w->vpn_tx_rate));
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
            pf_logf("subtitles: no memory for the %u byte event copy",
                    (unsigned)len);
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

void nw_post_bandwidth(NetWorker *w, const NwBandwidthEvent *ev)
{
    nw_lock(w);
    w->bw = *ev;
    w->bw_ready = 1;
    w->bw_running = 0;
    w->bw_progress = ev->ok ? 100 : 0;
    nw_unlock(w);
}

int nw_take_bandwidth(NetWorker *w, NwBandwidthEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->bw_ready) {
        *out = w->bw;
        w->bw_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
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

int nw_take_search(NetWorker *w, int *req, SearchData *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->search_ready) {
        *out = w->search;
        if (req) *req = w->search_req;
        w->search_ready = 0;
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

int nw_take_music(NetWorker *w, int *req, ListData *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->music_ready) {
        *out = w->music;
        if (req) *req = w->music_req;
        w->music_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

int nw_take_audio(NetWorker *w, NwAudioEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->audio_ready) {
        *out = w->audio;
        w->audio_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

int nw_take_lyrics(NetWorker *w, NwLyricsEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->lyrics_ready) {
        *out = w->lyrics;
        w->lyrics_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

int nw_take_playlist(NetWorker *w, NwPlaylistEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->playlist_ready) {
        *out = w->playlist;
        w->playlist_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

int nw_take_theme(NetWorker *w, NwMusicEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->theme_ready) {
        *out = w->theme;
        w->theme_ready = 0;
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
{    int got = 0;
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

int nw_take_extras(NetWorker *w, NwExtrasEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->extras_ready) {
        *out = w->extras;
        w->extras_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

void nw_post_trick(NetWorker *w, int req, int ok, int thumb_index,
                   const uint16_t *pixels, int width, int height,
                   const char *err)
{
    NwTrickEvent *e;
    nw_lock(w);
    e = &w->trick;
    memset(e, 0, sizeof(*e));
    e->req = req;
    e->ok = ok;
    e->thumb_index = thumb_index;
    e->width = width;
    e->height = height;
    if (ok && pixels && width == PF_TRICK_PREVIEW_W &&
        height == PF_TRICK_PREVIEW_H)
        memcpy(e->pixels, pixels, sizeof(e->pixels));
    else {
        e->ok = 0;
        pf_strlcpy(e->err, err && err[0] ? err : "No preview",
                   sizeof(e->err));
    }
    w->trick_ready = 1;
    nw_unlock(w);
}

int nw_take_trickplay(NetWorker *w, NwTrickEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->trick_ready) {
        *out = w->trick;
        w->trick_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

int nw_take_update_list(NetWorker *w, NwUpdateListEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->update_list_ready) {
        *out = w->update_list;
        w->update_list_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

int nw_take_update(NetWorker *w, NwUpdateDownloadEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->update_ready) {
        *out = w->update;
        w->update_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

int nw_take_issue(NetWorker *w, NwIssueEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    nw_lock(w);
    if (w->issue_ready) {
        *out = w->issue;
        w->issue_ready = 0;
        got = 1;
    }
    nw_unlock(w);
    return got;
}

void nw_update_progress(NetWorker *w, int *phase, unsigned long *bytes,
                        unsigned long *total)
{
    if (!w) return;
    nw_lock(w);
    if (phase) *phase = w->update_phase;
    if (bytes) *bytes = w->update_bytes;
    if (total) *total = w->update_total;
    nw_unlock(w);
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
    uint8_t *psmf = NULL, *abuf = NULL;
    if (!w) return;
    nw_lock(w);
    pf_atomic_store(&w->stream_abort, 1);
    if (w->psmf) pf_vstream_abort((PfVideoStream *)w->psmf);
    if (w->abuf) pf_astream_abort((PfAudioStream *)w->abuf);
    w->video_held = 0;
    if (!w->stream_busy) {
        /* The stream lane is idle, so nobody else is writing these rings. */
        psmf = w->psmf;
        abuf = w->abuf;
        w->psmf = NULL;
        w->psmf_cap = 0;
        w->psmf_len = 0;
        w->abuf = NULL;
        w->abuf_cap = 0;
    }
    memset(&w->video, 0, sizeof(w->video));
    w->video_ready = 0;
    nw_unlock(w);
    port_mem_free_large(psmf);
    pf_mem_free(abuf);
    port_video_release_reserved();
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
