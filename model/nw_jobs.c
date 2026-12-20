/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "model/nw_internal.h"
#include "model/bandwidth.h"
#include "io/net.h"
#include "io/http.h"
#include "vpn/vpn.h"
#include "jelly/image.h"
#include "jelly/trickplay.h"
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
    /* 124 KB does not fit the worker stack next to the HTTP/VPN frames.
     * Only the API lane runs list jobs, so one static scratch copy is safe. */
    static ListData tmp;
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
    PfResult r = j->item_type == PF_ITEM_EPISODE
        ? api_next_episode(&w->api, j->id, j->parent, j->series, &tmp, err,
                           sizeof(err))
        : api_play_next(&w->api, j->id, j->item_type, &tmp, err, sizeof(err));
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
    char session[64];
    PfResult r = PF_E_NET;
    int attempt;

    memset(&item, 0, sizeof(item));
    pf_strlcpy(item.id, j->id, sizeof(item.id));
    /* Keep one PlaySessionId across retries: a new id would orphan the
     * transcode session the server already started for the first attempt. */
    snprintf(session, sizeof(session), "aglantha-%08x",
             (unsigned)port_random());
    for (attempt = 0; attempt < 2; attempt++) {
        r = api_playback_info(&w->api, &item, j->bitrate, j->ticks,
                              j->audio_index, j->sub_index, session, &src, err,
                              sizeof(err));
        if (r == PF_OK || !pf_result_is_transient(r)) break;
        pf_logf("playback: %s; retrying",
                err[0] ? err : pf_result_str(r));
        err[0] = 0;
        port_sleep_ms(400);
    }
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
    char *buf;
    size_t len = 0;
    nw_sync_lane_api(w, NW_LANE_CONTROL);
    PfResult r;

    /* One shot from the user partition: the 6 MB C heap is fragmented by the
     * time a film renders subtitles, and the playlist buffer must not be used
     * here because the running stream job still reads its HLS window from it.
     * The event carries a copy, so the buffer is released before returning. */
    buf = (char *)port_mem_alloc_large(PORT_MEM_SUBTITLE, NW_SUBTEXT_CAP);
    if (!buf) {
        uint32_t freemem = 0, maxblock = 0;
        port_memory_info(&freemem, &maxblock);
        pf_logf("subtitles: no memory for the %u KB buffer "
                "(free %u KB, largest %u KB); track %d not fetched",
                (unsigned)(NW_SUBTEXT_CAP / 1024u), (unsigned)(freemem / 1024u),
                (unsigned)(maxblock / 1024u), j->sub_index);
        nw_post_subtitle(w, j->req, 0, NULL, 0, "No memory for subtitles");
        return;
    }
    media = j->parent[0] ? j->parent : j->id;
    snprintf(api_path, sizeof(api_path),
             "/Videos/%s/%s/Subtitles/%d/Stream.srt", j->id, media,
             j->sub_index);
    pf_conn_path(&w->ctl_api.conn, api_path, path, sizeof(path));
    pf_logf("subtitles: GET %s", api_path);
    r = api_fetch_path(&w->ctl_api, path, (uint8_t *)buf, NW_SUBTEXT_CAP - 1,
                       &len, err, sizeof(err));
    if (r != PF_OK || len == 0) {
        pf_logf("subtitles: track %d fetch failed: %s (HTTP %d, %u bytes)",
                j->sub_index, err[0] ? err : pf_result_str(r),
                w->ctl_api.last_http, (unsigned)len);
        port_mem_free_large(buf);
        nw_post_subtitle(w, j->req, 0, NULL, 0,
                      err[0] ? err : "Subtitle track is not available");
        return;
    }
    buf[len] = 0;
    pf_logf("subtitles: track %d fetched %u bytes (HTTP %d)", j->sub_index,
            (unsigned)len, w->ctl_api.last_http);
    nw_post_subtitle(w, j->req, 1, buf, len, NULL);
    port_mem_free_large(buf);
}

/* Chapters and intro/credits segments are nice-to-have: a failure is logged
 * and leaves the player's arrays empty instead of interrupting playback. */
void nw_job_extras(NetWorker *w, NetJob *j)
{    NwExtrasEvent ev;
    char err[API_ERR_MAX] = "";
    PfResult r;
    int chapters = 0, segments = 0;

    memset(&ev, 0, sizeof(ev));
    ev.req = j->req;
    r = api_chapters(&w->api, j->id, ev.chapters, PF_CHAPTER_MAX, &chapters,
                     err, sizeof(err));
    if (r != PF_OK) {
        pf_logf("extras: chapters unavailable: %s",
                err[0] ? err : pf_result_str(r));
        err[0] = 0;
    }
    ev.chapter_count = chapters;
    r = api_media_segments(&w->api, j->id, ev.segments, PF_SEGMENT_MAX,
                           &segments, err, sizeof(err));
    if (r != PF_OK) {
        pf_logf("extras: media segments unavailable: %s",
                err[0] ? err : pf_result_str(r));
    }
    ev.segment_count = segments;
    ev.ok = 1;
    pf_logf("extras: %d chapters, %d segments", chapters, segments);
    nw_lock(w);
    w->extras = ev;
    w->extras_ready = 1;
    nw_unlock(w);
}

/* One tile from Jellyfin trickplay: fetch (or take the cached preview),
 * decode the JPEG, crop the still and scale it to 160x90 RGB565.  Decode is
 * best effort: a tile larger than the platform decoder can handle simply
 * leaves the seek preview off. */
void nw_job_trickplay(NetWorker *w, NetJob *j)
{
    char api_path[600], path[900], err[API_ERR_MAX] = "";
    char key[PF_CACHE_KEY_MAX];
    int ok = 0;
    PfResult r;

    if (!j->id[0] || j->tp_width <= 0 || j->tp_thumb_w <= 0 ||
        j->tp_thumb_h <= 0) {
        nw_post_trick(w, j->req, 0, j->tp_index, NULL, 0, 0, "No trickplay");
        return;
    }
    if (!w->trick_px) {
        w->trick_px = (uint16_t *)pf_mem_alloc(sizeof(uint16_t) *
                                               PF_TRICK_PREVIEW_W *
                                               PF_TRICK_PREVIEW_H);
        if (!w->trick_px) {
            nw_post_trick(w, j->req, 0, j->tp_index, NULL, 0, 0, "No memory");
            return;
        }
    }
    snprintf(key, sizeof(key), "tp:%s:%d:%d:%dx%d", j->id, j->tp_width,
             j->tp_index, j->tp_tile_w, j->tp_tile_h);
    if (nw_cache_get(w, key, w->trick_px, PF_TRICK_PREVIEW_W,
                     PF_TRICK_PREVIEW_H)) {
        ok = 1;
    } else {
        size_t len = 0;
        if (!w->trick_buf) {
            w->trick_buf_cap = 512 * 1024;
            w->trick_buf = (uint8_t *)pf_mem_alloc(w->trick_buf_cap);
        }
        if (!w->trick_buf) {
            pf_mem_free(w->trick_px);
            w->trick_px = NULL;
            nw_post_trick(w, j->req, 0, j->tp_index, NULL, 0, 0, "No memory");
            return;
        }
        snprintf(api_path, sizeof(api_path), "/Videos/%s/Trickplay/%d/%d.jpg",
                 j->id, j->tp_width, j->tp_index);
        pf_conn_path(&w->api.conn, api_path, path, sizeof(path));
        if (j->parent[0])
            pf_url_add(path, sizeof(path), "MediaSourceId", j->parent);
        r = api_fetch_path(&w->api, path, w->trick_buf, w->trick_buf_cap, &len,
                           err, sizeof(err));
        if (r == PF_OK && len > 0) {
            const uint8_t *rgba = NULL;
            int iw = 0, ih = 0;
            int decoded = 0;
            port_mutex_lock(w->jpeg_lock);
            if (port_jpeg_decode(w->trick_buf, len, &rgba, &iw, &ih) == PF_OK &&
                rgba && j->tp_sx + j->tp_thumb_w <= iw &&
                j->tp_sy + j->tp_thumb_h <= ih) {
                pf_image_scale_rect_565(rgba, iw, ih, j->tp_sx, j->tp_sy,
                                        j->tp_thumb_w, j->tp_thumb_h,
                                        w->trick_px, PF_TRICK_PREVIEW_W,
                                        PF_TRICK_PREVIEW_H, 0x0000);
                decoded = 1;
            }
            port_mutex_unlock(w->jpeg_lock);
            if (decoded) {
                ok = 1;
                if (w->cache) {
                    nw_cache_put(w, key, w->trick_px,
                                     PF_TRICK_PREVIEW_W, PF_TRICK_PREVIEW_H);
                    w->last_put_ms = port_now_ms();
                    nw_cache_flush(w);
                    w->last_flush_ms = w->last_put_ms;
                }
            } else {
                pf_strlcpy(err, "Trickplay tile is too large for the decoder",
                           sizeof(err));
            }
        }
        if (!ok)
            pf_logf("trickplay: tile %d unavailable: %s", j->tp_index,
                    err[0] ? err : pf_result_str(r));
    }
    nw_post_trick(w, j->req, ok, j->tp_index, ok ? w->trick_px : NULL,
                  ok ? PF_TRICK_PREVIEW_W : 0,
                  ok ? PF_TRICK_PREVIEW_H : 0, ok ? NULL : err);
    pf_mem_free(w->trick_px);
    pf_mem_free(w->trick_buf);
    w->trick_px = NULL;
    w->trick_buf = NULL;
    w->trick_buf_cap = 0;
}

void nw_job_mark(NetWorker *w, NetJob *j)
{    MarkResult mr;
    char err[API_ERR_MAX] = "";
    int favorite = j->kind == NJ_MARK_FAV;
    PfResult r = favorite
        ? api_set_favorite(&w->api, j->id, j->value, &mr, err, sizeof(err))
        : api_set_played(&w->api, j->id, j->value, &mr, err, sizeof(err));
    if (r != PF_OK && pf_result_is_transient(r)) {
        /* Played/favourite marks are idempotent, so one quiet retry is safe. */
        pf_logf("mark: %s; retrying", err[0] ? err : pf_result_str(r));
        err[0] = 0;
        port_sleep_ms(300);
        r = favorite
            ? api_set_favorite(&w->api, j->id, j->value, &mr, err, sizeof(err))
            : api_set_played(&w->api, j->id, j->value, &mr, err, sizeof(err));
    }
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

    /* A dead or very slow sample must not sit on the worker for the normal
     * 45 s HTTP budget; the test reports a timeout and leaves the link alone. */
    w->api.io_timeout_ms = NW_BW_TIMEOUT_MS;
    for (i = 0; i < NW_BW_SAMPLES; i++) {
        uint32_t started = port_now_us();
        uint32_t elapsed;
        size_t len = 0;
        int fallback = 0;

        r = api_bandwidth_test(&w->api, j->id, NW_BW_SAMPLE_BYTES, &len,
                               &fallback, err, sizeof(err));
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
    w->api.io_timeout_ms = 0;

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

void nw_job_music(NetWorker *w, NetJob *j)
{
    static ListData tmp;   /* worker-thread only; see nw_job_list() */
    char err[API_ERR_MAX] = "";
    PfResult r;
    if (j->op == 1)
        r = api_artist_albums(&w->api, j->parent, j->start, j->limit, &tmp,
                              err, sizeof(err));
    else if (j->op == 2)
        r = api_artist_tracks(&w->api, j->parent, j->limit, &tmp, err,
                              sizeof(err));
    else if (j->op == 3)
        r = api_instant_mix(&w->api, j->parent, j->limit, &tmp, err,
                            sizeof(err));
    else
        r = api_list(&w->api, j->parent, j->recursive, j->include, NULL,
                     j->start, j->limit, j->sort, PF_FILTER_ALL, &tmp,
                     err, sizeof(err));
    if (r != PF_OK) {
        pf_logf("music list failed: %s", err);
        nw_post_error(w, j->req, NJ_MUSIC, err);
        return;
    }
    nw_lock(w);
    w->music = tmp;
    w->music_req = j->req;
    w->music_ready = 1;
    nw_unlock(w);
    pf_logf("music: %d items (%d total)", tmp.count, tmp.total);
}

void nw_job_audio(NetWorker *w, NetJob *j)
{
    Item item;
    ItemDetail detail;
    PfPlaybackSource src;
    char err[API_ERR_MAX] = "";
    size_t len = 0;
    PfResult r;
    int chapters = 0;
    const char *fail = NULL;
    uint8_t *free_buf = NULL;

    nw_lock(w);
    w->audio_busy = 1;
    w->audio_release_pending = 0;
    nw_unlock(w);

    memset(&item, 0, sizeof(item));
    pf_strlcpy(item.id, j->id, sizeof(item.id));
    r = api_audio_playback_info(&w->api, &item, j->ticks, &src, err,
                                sizeof(err));
    if (r != PF_OK) {
        pf_logf("audio: playback info failed: %s", err);
        fail = err[0] ? err : "Could not load audio";
        goto done;
    }
    memset(&detail, 0, sizeof(detail));
    if (api_detail(&w->api, j->id, &detail, err, sizeof(err)) == PF_OK)
        chapters = detail.chapter_count;
    if (!w->audio_file) {
        w->audio_file = (uint8_t *)port_mem_alloc_large(PORT_MEM_MUSIC,
                                                         NW_AUDIO_FILE_CAP);
        if (!w->audio_file) {
            fail = "No memory for the audio buffer";
            goto done;
        }
        w->audio_file_cap = NW_AUDIO_FILE_CAP;
    }
    pf_logf("audio: fetch %s", src.direct ? "direct mp3" : "mp3 transcode");
    r = api_fetch_path(&w->api, src.url, w->audio_file, w->audio_file_cap - 1,
                       &len, err, sizeof(err));
    if (r == PF_E_MEM) {
        fail = "Track is too large for the PSP audio buffer";
        goto done;
    }
    if (r != PF_OK || len == 0) {
        pf_logf("audio: fetch failed: %s", err);
        fail = err[0] ? err : "Could not fetch the track";
        goto done;
    }

    nw_lock(w);
    if (w->audio_release_pending) {
        w->audio_release_pending = 0;
        free_buf = w->audio_file;
        w->audio_file = NULL;
        w->audio_file_cap = 0;
        w->audio_busy = 0;
        nw_unlock(w);
        port_mem_free_large(free_buf);
        return;
    }
    memset(&w->audio, 0, sizeof(w->audio));
    w->audio.req = j->req;
    w->audio.ok = 1;
    w->audio.data = w->audio_file;
    w->audio.len = len;
    pf_strlcpy(w->audio.item_id, j->id, sizeof(w->audio.item_id));
    w->audio.src = src;
    w->audio.chapter_count = chapters;
    if (chapters > 0)
        memcpy(w->audio.chapters, detail.chapters,
               (size_t)chapters * sizeof(Chapter));
    w->audio_ready = 1;
    w->audio_busy = 0;
    nw_unlock(w);
    pf_logf("audio: %u KB ready", (unsigned)(len / 1024));
    return;

done:
    nw_lock(w);
    w->audio_release_pending = 0;
    free_buf = w->audio_file;
    w->audio_file = NULL;
    w->audio_file_cap = 0;
    memset(&w->audio, 0, sizeof(w->audio));
    w->audio_ready = 0;
    w->audio_busy = 0;
    nw_unlock(w);
    port_mem_free_large(free_buf);
    nw_post_error(w, j->req, NJ_AUDIO, fail ? fail : "Could not play this track");
}

void nw_job_lyrics(NetWorker *w, NetJob *j)
{
    PfLyrics lyrics;
    char err[API_ERR_MAX] = "";
    PfResult r = api_lyrics(&w->api, j->id, &lyrics, err, sizeof(err));
    nw_lock(w);
    memset(&w->lyrics, 0, sizeof(w->lyrics));
    w->lyrics.req = j->req;
    w->lyrics.ok = r == PF_OK;
    if (r == PF_OK) w->lyrics.lyrics = lyrics;
    else pf_strlcpy(w->lyrics.err, err, sizeof(w->lyrics.err));
    w->lyrics_ready = 1;
    nw_unlock(w);
}

void nw_job_theme(NetWorker *w, NetJob *j)
{
    Item item;
    char err[API_ERR_MAX] = "";
    PfResult r = api_theme_song(&w->api, j->id, &item, err, sizeof(err));
    nw_lock(w);
    memset(&w->theme, 0, sizeof(w->theme));
    w->theme.req = j->req;
    w->theme.ok = r == PF_OK;
    if (r == PF_OK) w->theme.item = item;
    else pf_strlcpy(w->theme.err, err, sizeof(w->theme.err));
    w->theme_ready = 1;
    nw_unlock(w);
}

void nw_job_playlist(NetWorker *w, NetJob *j)
{
    static ListData list;   /* API-lane only; see nw_job_list() */
    char err[API_ERR_MAX] = "";
    char new_id[PF_ID_MAX] = "";
    PfResult r = PF_OK;

    memset(&list, 0, sizeof(list));
    switch (j->op) {
    case NW_PLAYLIST_LIST:
        r = api_playlist_list(&w->api, &list, err, sizeof(err));
        break;
    case NW_PLAYLIST_ITEMS:
        r = api_playlist_items(&w->api, j->id, &list, err, sizeof(err));
        break;
    case NW_PLAYLIST_CREATE:
        r = api_playlist_create(&w->api, j->name, j->parent, new_id,
                                sizeof(new_id), err, sizeof(err));
        break;
    case NW_PLAYLIST_RENAME:
        r = api_playlist_rename(&w->api, j->id, j->name, err, sizeof(err));
        break;
    case NW_PLAYLIST_DELETE:
        r = api_playlist_delete(&w->api, j->id, err, sizeof(err));
        break;
    case NW_PLAYLIST_ADD:
        r = api_playlist_add(&w->api, j->id, j->parent, err, sizeof(err));
        break;
    case NW_PLAYLIST_REMOVE:
        r = api_playlist_remove(&w->api, j->id, j->entry, err, sizeof(err));
        break;
    default:
        snprintf(err, sizeof(err), "Unknown playlist action");
        r = PF_E_ARG;
        break;
    }
    nw_lock(w);
    memset(&w->playlist, 0, sizeof(w->playlist));
    w->playlist.req = j->req;
    w->playlist.op = j->op;
    w->playlist.ok = r == PF_OK;
    if (r == PF_OK) {
        w->playlist.list = list;
        pf_strlcpy(w->playlist.id, new_id, sizeof(w->playlist.id));
    } else {
        pf_strlcpy(w->playlist.err, err[0] ? err : "Playlist request failed",
                   sizeof(w->playlist.err));
    }
    w->playlist_ready = 1;
    nw_unlock(w);
    if (r != PF_OK) pf_logf("playlist: op %d failed: %s", j->op, err);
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
