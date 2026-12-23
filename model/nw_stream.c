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

/* Lock-free cancellation checks.  The flags are written by the UI thread and
 * polled here while the worker is blocked in a fetch, so every access goes
 * through the atomics (SEQ_CST, which is at least acquire on load). */
int nw_job_cancelled(NetWorker *w)
{
    return pf_atomic_load(&w->stop) || pf_atomic_load(&w->stream_abort);
}

static int stream_paused(NetWorker *w)
{
    return nw_job_cancelled(w) || pf_atomic_load(&w->cache_seek_req);
}

/* The SD feeder needs a full segment buffer next to the network scratch one.
 * Both are 1 MB, but the 6 MB C heap cannot hold them together with the
 * playlist/audio buffers once fonts and browsing have taken their share.
 * Keep the feeder in the user partition instead, where the video window also
 * lives, and reserve it as soon as SD buffering is configured. */
int nw_stream_reserve_feed(NetWorker *w)
{
    int ok = 0;
    if (!w) return 0;
    while (__sync_lock_test_and_set(&w->fseg_lock, 1))
        port_sleep_ms(1);
    if (w->fseg) {
        ok = 1;
        goto done;
    }
    w->fseg = (uint8_t *)port_mem_alloc_large(PORT_MEM_SD_FEED,
                                               NW_SEG_CAP);
    if (!w->fseg) {
        uint32_t freemem = 0, maxblock = 0;
        port_memory_info(&freemem, &maxblock);
        pf_logf("stream: no memory for the %u KB feed buffer "
                "(free %u KB, largest %u KB)",
                (unsigned)(NW_SEG_CAP / 1024u), (unsigned)(freemem / 1024u),
                (unsigned)(maxblock / 1024u));
        goto done;
    }
    pf_logf("stream: %u KB feed buffer reserved",
            (unsigned)(NW_SEG_CAP / 1024u));
    ok = 1;
done:
    __sync_lock_release(&w->fseg_lock);
    return ok;
}

void nw_stream_stage(NetWorker *w, int stage, int ms, const char *err)
{
    nw_lock(w);
    w->stream_stage = stage;
    w->stream_ms = ms;
    w->stream_target = NW_STREAM_TARGET_MS;
    if (stage == 2 || stage == -1) {
        w->stream_fail_at = 0;
        w->stream_fail_count = 0;
    }
    if (err) pf_strlcpy(w->stream_err, err, sizeof(w->stream_err));
    else w->stream_err[0] = 0;
    nw_unlock(w);
}

void nw_stream_fail(NetWorker *w, int req, const char *err)
{
    nw_lock(w);
    memset(&w->video, 0, sizeof(w->video));
    w->video.req = req;
    w->video.ok = 0;
    pf_strlcpy(w->video.err, err && err[0] ? err : "Playback failed",
               sizeof(w->video.err));
    w->video_ready = 1;
    nw_unlock(w);
    nw_stream_stage(w, -1, 0, w->video.err);
    pf_logf("stream: %s", err && err[0] ? err : "failed");
}

/* A truncated playlist prefix may end in the middle of a URI; drop that last
 * partial line so the parser never sees a broken segment. */
static size_t trim_partial_line(uint8_t *buf, size_t len)
{
    while (len > 0 && buf[len - 1] != '\n') len--;
    return len;
}

/* Parses one fMP4 media segment and appends its video/audio samples to the
 * live rings.  Used for both network fetches and cached replays. */
static int append_segment(NetWorker *w, PfVideoStream *stream,
                          PfAudioStream *astream, int video_id, int audio_id,
                          const uint8_t *seg, size_t len)
{
    size_t off = 0, adv;
    PfMp4Fragment frag;
    while (off + 8 <= len) {
        int k;
        if (pf_mp4_parse_fragment(seg + off, len - off, video_id, &frag,
                                  &adv) != PF_OK)
            break;
        if (astream) {
            PfMp4Fragment afrag;
            size_t aadv = 0;
            if (pf_mp4_parse_fragment(seg + off, len - off, audio_id, &afrag,
                                      &aadv) == PF_OK) {
                int ak;
                for (ak = 0; ak < afrag.sample_count; ak++) {
                    PfResult ar;
                    do {
                        ar = pf_astream_add(astream, &afrag.samples[ak]);
                        if (ar == PF_E_BUSY && !stream_paused(w))
                            port_sleep_ms(5);
                    } while (ar == PF_E_BUSY && !stream_paused(w));
                    if (ar != PF_OK) break;
                }
            }
        }
        for (k = 0; k < frag.sample_count; k++) {
            PfResult ar;
            do {
                ar = pf_vstream_add(stream, &frag.samples[k]);
                if (ar == PF_E_BUSY && !stream_paused(w))
                    port_sleep_ms(10);
            } while (ar == PF_E_BUSY && !stream_paused(w));
            if (ar != PF_OK) break;
        }
        off += adv;
        if (k < frag.sample_count) break;
    }
    return off > 0;
}

/* Publishes the part of the cache the user can still seek into.  It keeps
 * played-but-not-yet-dropped segments as history, so a short seek back stays
 * on the card instead of starting a new server transcode. */
static void cache_publish(NetWorker *w, PfPlaybackCache *c, long long base)
{
    int active = c && c->count > 0;
    long long start = 0, end = 0;
    if (active) {
        start = base + (long long)pf_cache_start_ms(c) * 10000LL;
        end = base + (long long)pf_cache_end_ms(c) * 10000LL;
    }
    nw_lock(w);
    w->cache_active = active;
    w->cache_used_bytes = active ? c->bytes_ahead : 0;
    if (active) {
        w->cache_start_ticks = start;
        w->cache_end_ticks = end;
    }
    nw_unlock(w);
}

/* Feeds one cached segment into the decoder ring.  Called from the main
 * stream loop and, through the port wait hook, from inside a blocked
 * connect/handshake/receive so the card keeps playing while the network is
 * stalled. */
typedef struct StreamFeedCtx {
    NetWorker *w;
    PfPlaybackCache *cache;
    PfVideoStream *stream;
    PfAudioStream *astream;
    int video_id, audio_id;
    int *read_idx;
    int *started;
    long long *pend_ticks;
    int *pend_seek_ms;
    int *pend_req;
} StreamFeedCtx;

static int stream_feed_one(StreamFeedCtx *c)
{
    size_t len = 0;
    const PfPlaybackCacheSegment *seg;
    NetWorker *w;
    if (!c || !c->cache || !c->stream) return 0;
    w = c->w;
    if (!w->fseg) return 0;
    if (*c->read_idx >= c->cache->count) return 0;
    if (pf_vstream_buffered_ms(c->stream) >= NW_STREAM_TARGET_MS) return 0;
    seg = pf_cache_at(c->cache, *c->read_idx);
    if (!seg) return 0;
    /* Check the rings before touching the card.  The wait hook runs this
     * during every network wait, and while the decoder is ahead the ring has
     * no room: reading a segment only to drop it would hammer the Memory
     * Stick's FAT driver and starve the feed when it is needed. */
    if (pf_vstream_room(c->stream) < (size_t)seg->size + 65536u) return 0;
    if (c->astream &&
        (pf_astream_buffered_ms(c->astream) >= NW_STREAM_TARGET_MS ||
         pf_astream_room(c->astream) < 192u * 1024u))
        return 0;
    if (!pf_cache_read(c->cache, *c->read_idx, w->fseg, NW_SEG_CAP, &len)) {
        static uint32_t last_fail;
        uint32_t now = port_now_ms();
        if (!last_fail || pf_elapsed_ms_at_least(last_fail, now, 2000)) {
            last_fail = now;
            pf_logf("cache: read failed at segment %d", *c->read_idx);
        }
        return 0;
    }
    append_segment(w, c->stream, c->astream, c->video_id, c->audio_id,
                   w->fseg, len);
    if (pf_atomic_load(&w->cache_seek_req)) return 0;
    if (!*c->started && c->stream->write_samples > 0) {
        nw_lock(w);
        memset(&w->video, 0, sizeof(w->video));
        w->video.req = *c->pend_req;
        w->video.ok = 1;
        w->video.data = c->stream;
        w->video.audio = c->astream;
        w->video.len = w->psmf_cap;
        w->video.width = c->stream->width;
        w->video.height = c->stream->height;
        w->video.frames = (int)c->stream->write_samples;
        w->video.start_ticks = *c->pend_ticks;
        w->video.seek_ms = *c->pend_seek_ms;
        w->video.from_cache = 1;
        w->video_ready = 1;
        w->video_held = 1;
        nw_unlock(w);
        *c->started = 1;
        pf_logf("stream: started from card at %lld ticks (+%d ms)",
                *c->pend_ticks, *c->pend_seek_ms);
        pf_log_flush();
    }
    (*c->read_idx)++;
    return 1;
}

static void stream_wait_feed(void *arg)
{
    StreamFeedCtx *c = (StreamFeedCtx *)arg;
    int i;
    /* The wait hook is process-wide, but only the stream lane may touch the
     * playback cache and decoder rings.  Other lanes that stall on a socket
     * also call it; they must not feed. */
    if (!c || !c->w ||
        !port_thread_is_self(c->w->lanes[NW_LANE_STREAM].thread))
        return;
    for (i = 0; i < 4 && stream_feed_one(c); i++)
        ;
}

static void stream_cleanup(NetWorker *w)
{
    uint8_t *text, *plist, *seg, *fseg, *psmf = NULL, *abuf = NULL;
    nw_lock(w);
    w->stream_busy = 0;
    text = w->text;
    plist = w->plist;
    seg = w->seg;
    w->text = NULL;
    w->plist = NULL;
    w->plist_cap = 0;
    w->seg = NULL;
    if (!w->video_held) {
        psmf = w->psmf;
        abuf = w->abuf;
        w->psmf = NULL;
        w->psmf_cap = 0;
        w->psmf_len = 0;
        w->abuf = NULL;
        w->abuf_cap = 0;
    }
    nw_unlock(w);
    pf_mem_free(text);
    pf_mem_free(plist);
    pf_mem_free(seg);
    while (__sync_lock_test_and_set(&w->fseg_lock, 1))
        port_sleep_ms(1);
    fseg = w->fseg;
    w->fseg = NULL;
    __sync_lock_release(&w->fseg_lock);
    port_mem_free_large(fseg);
    port_mem_free_large(psmf);
    pf_mem_free(abuf);
}

void nw_job_stream(NetWorker *w, NetJob *j)
{
    char err[API_ERR_MAX] = "";
    ApiCtx *api;
    char base[1200], uri[PF_HLS_URI_MAX], next[PF_HLS_URI_MAX];
    char cache_path[340];
    PfHlsWindow win;
    PfMp4Track video, audio;
    PfVideoStream *stream;
    PfAudioStream *astream = NULL;
    PfPlaybackCache *cache = NULL;
    size_t len = 0;
    int ret = 0, truncated = 0;
    int interrupted = 0, started = 0, refreshes = 0;
    int win_pos = 0, seg = 0;
    char stream_err[160] = "";
    long long want_ms;
    long long stream_start_ticks = 0;
    int stream_seek_ms = 0;
    int playlist_start = 0;
    uint32_t stream_ms = 0;
    uint32_t fetch_start = 0;
    int deep = 0, read_idx = 0, playlist_done = 0, cache_write_failed = 0;
    StreamFeedCtx feedctx;
    long long pending_ticks = 0;
    int pending_seek_ms = 0, pending_req = 0;

    memset(&video, 0, sizeof(video));
    memset(&audio, 0, sizeof(audio));
    nw_sync_lane_api(w, NW_LANE_STREAM);
    api = &w->stream_api;
    pf_strlcpy(base, j->url, sizeof(base));
    nw_lock(w);
    w->stream_busy = 1;
    pf_atomic_store(&w->stream_abort, 0);
    nw_unlock(w);

    if (!w->text) w->text = (uint8_t *)pf_mem_alloc(NW_TEXT_CAP);
    if (!w->plist) {
        w->plist = (uint8_t *)pf_mem_alloc(NW_PLIST_CAP);
        w->plist_cap = NW_PLIST_CAP;
    }
    if (!w->abuf) {
        w->abuf = (uint8_t *)pf_mem_alloc(NW_AUDIO_CAP);
        w->abuf_cap = NW_AUDIO_CAP;
    }
    if (!w->seg) w->seg = (uint8_t *)pf_mem_alloc(NW_SEG_CAP);
    /* Claim the aligned decoder block before the 2560 KB playback window so
     * partition layout and alignment can never make video open fail later. */
    if (port_video_reserve_decoder() != PF_OK) {
        nw_stream_fail(w, j->req, "out of memory for the decoder block");
        goto cleanup;
    }
    if (!w->psmf) {
        uint32_t freemem = 0, maxblock = 0;
        size_t cap = NW_VIDEO_CAP_MAX;
        port_memory_info(&freemem, &maxblock);
        if (freemem < 13u * 1024u * 1024u)
            cap = NW_VIDEO_CAP_MIN;
        else if (freemem < 20u * 1024u * 1024u)
            cap = NW_VIDEO_CAP_MID;
        w->psmf = (uint8_t *)port_mem_alloc_large(PORT_MEM_VIDEO_WINDOW,
                                                   cap);
        w->psmf_cap = (uint32_t)cap;
        pf_logf("stream: video buffer %u KB (free %u KB)",
                (unsigned)(cap / 1024), (unsigned)(freemem / 1024));
    }
    if (!w->text || !w->plist || !w->abuf || !w->seg || !w->psmf) {
        uint32_t freemem = 0, maxblock = 0;
        port_memory_info(&freemem, &maxblock);
        pf_logf("stream: oom text %p plist %p seg %p video %p "
                "(free %u KB, largest %u KB)",
                (void *)w->text, (void *)w->plist, (void *)w->seg,
                (void *)w->psmf, (unsigned)(freemem / 1024),
                (unsigned)(maxblock / 1024));
        nw_stream_fail(w, j->req, "out of memory for the video buffer");
        goto cleanup;
    }

    nw_stream_stage(w, 0, 0, "");
    ret = api_fetch_path_prefix(api, base, w->text, NW_TEXT_CAP - 1, &len,
                                &truncated, err, sizeof(err));
    if (ret != PF_OK) {
        pf_logf("stream: playlist %s failed: %s", base, err);
        nw_stream_fail(w, j->req, err);
        goto cleanup;
    }
    if (truncated) len = trim_partial_line(w->text, len);
    w->text[len] = 0;

    /* The master playlist is small; a variant playlist is what carries the
     * media segments. */
    if (pf_hls_variant((const char *)w->text, uri, sizeof(uri))) {
        pf_hls_resolve(base, uri, next, sizeof(next));
        pf_strlcpy(base, next, sizeof(base));
    }

    want_ms = j->ticks > 0 ? j->ticks / 10000 : 0;
    ret = nw_stream_fetch_window(w, base, &win, (char *)w->plist,
                                 w->plist_cap, -1,
                                 want_ms > 0 ? (int)want_ms : -1, 0, err,
                                 sizeof(err));
    if (ret == PF_E_CANCEL) goto cleanup;
    if (ret != PF_OK) {
        pf_logf("stream: playlist %s failed: %s", base, err);
        nw_stream_fail(w, j->req, err);
        goto cleanup;
    }
    pf_logf("stream: window %d segments at %d%s", win.count, win.first_index,
            win.end ? " (endlist)" : "");
    if (!win.init_uri[0]) {
        nw_stream_fail(w, j->req, "the playlist has no init segment");
        goto cleanup;
    }
    if (win.count <= 0) {
        nw_stream_fail(w, j->req, "the playlist has no media segments");
        goto cleanup;
    }

    playlist_start = win.first_index;
    stream_start_ticks = (long long)win.start_ms * 10000LL;
    stream_seek_ms = want_ms > win.start_ms ? (int)(want_ms - win.start_ms) : 0;
    nw_lock(w);
    w->stream_start_ticks = stream_start_ticks;
    nw_unlock(w);
    if (want_ms > 0)
        pf_logf("stream: resume at segment %d (%d ms, +%d ms)",
                playlist_start, win.start_ms, stream_seek_ms);

    pf_hls_resolve(base, win.init_uri, next, sizeof(next));
    ret = nw_stream_fetch_segment(w, NULL, next, &len, 0, err, sizeof(err));
    if (ret != PF_OK) { nw_stream_fail(w, j->req, err); goto cleanup; }
    if (pf_mp4_parse_init(w->seg, len, &video, &audio) != PF_OK ||
        video.track_id == 0) {
        nw_stream_fail(w, j->req, "the init segment has no H.264 video track");
        goto cleanup;
    }
    pf_logf("stream: %dx%d, timescale %d, SPS profile %d level %d", video.width,
            video.height, video.timescale,
            video.sps_len > 1 ? video.sps[1] : -1,
            video.sps_len > 3 ? video.sps[3] : -1);

    stream = pf_vstream_init(w->psmf, w->psmf_cap, &video);
    if (!stream || stream->sps_len <= 0 || stream->pps_len <= 0) {
        nw_stream_fail(w, j->req, "the video track has no parameter sets");
        goto cleanup;
    }
    if (audio.track_id && audio.asc_len > 0 && w->abuf)
        astream = pf_astream_init(w->abuf, w->abuf_cap, &audio);

    if (w->buffer_mode == PF_BUFFER_SD && w->cache_mb > 0) {
        uint32_t cap_mb = (uint32_t)PF_CLAMP(w->cache_mb, 64, 2048);
        uint32_t cap = cap_mb * 1024u * 1024u;
        int path_ok = nw_path_join_checked(cache_path, sizeof(cache_path),
                                           port_cache_dir(), "playback.pak");
        if (path_ok && pf_cache_open(&w->cache_store, cache_path, cap, w->seg,
                                     len)) {
            cache = &w->cache_store;
            nw_lock(w);
            w->cache_active = 1;
            w->cache_base_ticks = stream_start_ticks;
            w->cache_start_ticks = stream_start_ticks;
            w->cache_end_ticks = stream_start_ticks;
            pf_atomic_store(&w->cache_seek_req, 0);
            nw_unlock(w);
            pf_logf("cache: %u MB at %s", (unsigned)cap_mb, cache_path);
        } else if (!path_ok) {
            nw_lock(w);
            w->cache_active = 0;
            pf_atomic_store(&w->cache_seek_req, 0);
            nw_unlock(w);
            pf_logf("cache: cache path is too long; using RAM only");
        } else {
            pf_logf("cache: cannot open %s; using RAM only", cache_path);
        }
    } else {
        nw_lock(w);
        w->cache_active = 0;
        pf_atomic_store(&w->cache_seek_req, 0);
        nw_unlock(w);
    }

    deep = cache != NULL;
    pending_ticks = stream_start_ticks;
    pending_seek_ms = stream_seek_ms;
    pending_req = j->req;
    if (deep) {
        if (!nw_stream_reserve_feed(w)) {
            pf_logf("stream: feed buffer unavailable; using RAM");
            pf_cache_close(cache, 1);
            cache = NULL;
            deep = 0;
            nw_lock(w);
            w->cache_active = 0;
            nw_unlock(w);
        } else {
            memset(&feedctx, 0, sizeof(feedctx));
            feedctx.w = w;
            feedctx.cache = cache;
            feedctx.stream = stream;
            feedctx.astream = astream;
            feedctx.video_id = video.track_id;
            feedctx.audio_id = audio.track_id;
            feedctx.read_idx = &read_idx;
            feedctx.started = &started;
            feedctx.pend_ticks = &pending_ticks;
            feedctx.pend_seek_ms = &pending_seek_ms;
            feedctx.pend_req = &pending_req;
            port_set_wait_hook(stream_wait_feed, &feedctx);
        }
    }

    for (;;) {
        int buffered;
        int want_seek = 0;
        long long seek_ticks = 0;
        int seek_req_id = 0;
        if (nw_job_cancelled(w)) break;
        if (pf_atomic_load(&w->cache_seek_req)) {
            nw_lock(w);
            if (pf_atomic_load(&w->cache_seek_req)) {
                seek_ticks = w->cache_seek_ticks;
                seek_req_id = w->cache_seek_req_id;
                pf_atomic_store(&w->cache_seek_req, 0);
                want_seek = 1;
            }
            nw_unlock(w);
        }

        if (deep) {
            {
                static uint32_t cache_log_at;
                uint32_t now = port_now_ms();
                if (!cache_log_at ||
                    pf_elapsed_ms_at_least(cache_log_at, now, 5000)) {
                    cache_log_at = now;
                    pf_logf("cache: %d segs, %u/%u KB, read %d, ring %d ms, "
                            "end %u ms", cache->count,
                            (unsigned)(cache->bytes_ahead / 1024u),
                            (unsigned)(cache->cap_bytes / 1024u), read_idx,
                            (int)pf_vstream_buffered_ms(stream),
                            pf_cache_end_ms(cache));
                }
            }
            /* A cached seek keeps the stream job and the card file; only the
             * decoder and the read position move. */
            if (want_seek) {
                uint32_t target_ms = seek_ticks > w->cache_base_ticks
                    ? (uint32_t)((seek_ticks - w->cache_base_ticks) / 10000) : 0;
                int ci = pf_cache_find(cache, target_ms);
                if (ci >= 0) {
                    const PfPlaybackCacheSegment *cs = pf_cache_at(cache, ci);
                    stream = pf_vstream_init(w->psmf, w->psmf_cap, &video);
                    if (audio.track_id && audio.asc_len > 0 && w->abuf)
                        astream = pf_astream_init(w->abuf, w->abuf_cap, &audio);
                    if (!stream) break;
                    feedctx.stream = stream;
                    feedctx.astream = astream;
                    read_idx = ci;
                    pending_ticks = w->cache_base_ticks +
                        (long long)cs->start_ms * 10000LL;
                    pending_seek_ms = (int)(target_ms - cs->start_ms);
                    pending_req = seek_req_id;
                    started = 0;
                    nw_lock(w);
                    w->stream_start_ticks = pending_ticks;
                    nw_unlock(w);
                    nw_stream_stage(w, 0, 0, "");
                    pf_logf("cache: seek to %u ms (segment %d)", target_ms,
                            cs->seg_no);
                }
            }

            /* Feed the decoder's 30 s ring from the card, then use the rest
             * of the loop for downloading ahead. */
            while (stream_feed_one(&feedctx))
                ;
            buffered = (int)pf_vstream_buffered_ms(stream);
            if (pf_atomic_load(&w->cache_seek_req)) continue;
            if (cache_write_failed && read_idx >= cache->count) {
                /* The card cannot take more (full or I/O error).  Everything
                 * downloaded so far has been fed, so continue from the network
                 * at the next segment. */
                pf_logf("cache: writes failed; continuing from the network");
                port_set_wait_hook(NULL, NULL);
                pf_cache_close(cache, 1);
                cache = NULL;
                deep = 0;
                nw_lock(w);
                w->cache_active = 0;
                pf_atomic_store(&w->cache_seek_req, 0);
                nw_unlock(w);
                continue;
            }
            if (buffered > NW_STREAM_TARGET_MS) buffered = NW_STREAM_TARGET_MS;
            nw_stream_stage(w, 1, buffered, "");

            /* The decoder ran dry while the card still holds segments: the
             * feeder is the suspect, not the network. */
            if (started && buffered == 0 && read_idx < cache->count) {
                static uint32_t underrun_at;
                uint32_t now = port_now_ms();
                if (!underrun_at ||
                    pf_elapsed_ms_at_least(underrun_at, now, 5000)) {
                    underrun_at = now;
                    pf_logf("stream: ring empty with %d segments cached",
                            cache->count - read_idx);
                }
            }

            if (playlist_done && read_idx >= cache->count && buffered == 0)
                break;

            /* Keep downloading ahead.  When the file is full, drop only the
             * segments behind the reader, so the card holds a rolling window. */
            if (!playlist_done && !cache_write_failed) {
                while (read_idx > 0 &&
                       (cache->count >= PF_PBC_SEGMENTS ||
                        pf_cache_room(cache) < NW_SEG_CAP)) {
                    pf_cache_drop(cache, 1);
                    read_idx--;
                    cache_publish(w, cache, w->cache_base_ticks);
                }
                if (cache->count < PF_PBC_SEGMENTS &&
                    pf_cache_room(cache) >= NW_SEG_CAP) {
                    if (win_pos >= win.count) {
                        int skip = win.first_index >= 0
                            ? win.first_index + win.count
                            : playlist_start + seg;
                        if (win.end) {
                            playlist_done = 1;
                        } else {
                            ret = nw_stream_fetch_window(w, base, &win,
                                                         (char *)w->plist,
                                                         w->plist_cap, skip, -1,
                                                         1500, err, sizeof(err));
                            if (ret == PF_E_TIMEOUT) {
                                port_sleep_ms(20);
                                continue;
                            }
                            if (ret == PF_E_CANCEL) break;
                            if (ret != PF_OK) {
                                snprintf(stream_err, sizeof(stream_err),
                                         "playlist refresh failed: %s",
                                         err[0] ? err : "network error");
                                pf_logf("stream: %s", stream_err);
                                interrupted = 1;
                                break;
                            }
                            win_pos = 0;
                            pf_logf("stream: window %d segments at %d%s",
                                    win.count, win.first_index,
                                    win.end ? " (endlist)" : "");
                            if (win.count <= 0) {
                                if (win.end) {
                                    playlist_done = 1;
                                } else {
                                    snprintf(stream_err, sizeof(stream_err),
                                             "the playlist ended without an end marker");
                                    pf_logf("stream: %s", stream_err);
                                    interrupted = 1;
                                    break;
                                }
                            }
                        }
                    }
                    if (!playlist_done) {
                        pf_hls_resolve(base, pf_hls_window_uri(&win, win_pos),
                                       next, sizeof(next));
                        ret = nw_stream_fetch_segment(w, stream, next, &len,
                                                      1500, err, sizeof(err));
                        if (ret == PF_E_TIMEOUT) {
                            port_sleep_ms(20);
                            continue;
                        }
                        if (ret == PF_E_NOTFOUND && refreshes < 3) {
                            int skip = win.first_index + win_pos;
                            refreshes++;
                            ret = nw_stream_fetch_window(w, base, &win,
                                                         (char *)w->plist,
                                                         w->plist_cap, skip, -1,
                                                         1500, err, sizeof(err));
                            if (ret == PF_E_TIMEOUT) continue;
                            if (ret == PF_E_CANCEL) break;
                            if (ret != PF_OK || win.count <= 0) {
                                snprintf(stream_err, sizeof(stream_err), "%s",
                                         err[0] ? err
                                                : "the segment is no longer available");
                                pf_logf("stream: %s", stream_err);
                                interrupted = 1;
                                break;
                            }
                            win_pos = 0;
                            pf_logf("stream: playlist refreshed at segment %d",
                                    skip);
                            continue;
                        }
                        if (ret != PF_OK) {
                            if (ret == PF_E_CANCEL) break;
                            snprintf(stream_err, sizeof(stream_err), "%s",
                                     err[0] ? err : pf_result_str(ret));
                            pf_logf("stream: segment %d failed: %s", seg,
                                    stream_err);
                            interrupted = 1;
                            break;
                        }
                        refreshes = 0;
                        {
                            uint32_t seg_dur = win.ms[win_pos] ? win.ms[win_pos]
                                                               : 3000;
                            /* The retry wait hook may consume the cache while
                             * this fetch is blocked, so make room again now. */
                            while (read_idx > 0 &&
                                   (cache->count >= PF_PBC_SEGMENTS ||
                                    pf_cache_room(cache) < len)) {
                                pf_cache_drop(cache, 1);
                                read_idx--;
                                cache_publish(w, cache, w->cache_base_ticks);
                            }
                            if (!pf_cache_add(cache, w->seg, len, stream_ms,
                                              seg_dur, seg)) {
                                pf_logf("cache: cannot write segment %d; "
                                        "feeding the rest and falling back",
                                        seg);
                                cache_write_failed = 1;
                                port_sleep_ms(20);
                                continue;
                            }
                            stream_ms += seg_dur;
                            seg++;
                            win_pos++;
                            cache_publish(w, cache, w->cache_base_ticks);
                        }
                        continue;
                    }
                }
            }
            port_sleep_ms(20);
            continue;
        }

        /* RAM mode: fill at most NW_STREAM_TARGET_MS ahead of the decoder. */
        buffered = (int)pf_vstream_buffered_ms(stream);
        if (buffered >= NW_STREAM_TARGET_MS) {
            port_sleep_ms(50);
            continue;
        }

        /* Pull the next bounded window of the media playlist.  The playlist
         * is streamed and skipped, never held in full, so film length does
         * not matter. */
        if (win_pos >= win.count) {
            int skip = win.first_index >= 0
                       ? win.first_index + win.count
                       : playlist_start + seg;
            if (win.end) break;
            ret = nw_stream_fetch_window(w, base, &win, (char *)w->plist,
                                         w->plist_cap, skip, -1, 0, err,
                                         sizeof(err));
            if (ret == PF_E_CANCEL) break;
            if (ret != PF_OK) {
                snprintf(stream_err, sizeof(stream_err),
                         "playlist refresh failed: %s",
                         err[0] ? err : "network error");
                pf_logf("stream: %s", stream_err);
                interrupted = 1;
                break;
            }
            win_pos = 0;
            pf_logf("stream: window %d segments at %d%s", win.count,
                    win.first_index, win.end ? " (endlist)" : "");
            if (win.count <= 0) {
                if (win.end) break;
                snprintf(stream_err, sizeof(stream_err),
                         "the playlist ended without an end marker");
                pf_logf("stream: %s", stream_err);
                interrupted = 1;
                break;
            }
        }

        pf_hls_resolve(base, pf_hls_window_uri(&win, win_pos), next,
                       sizeof(next));
        fetch_start = port_now_ms();
        ret = nw_stream_fetch_segment(w, stream, next, &len, 0, err, sizeof(err));
        if (ret == PF_E_NOTFOUND && refreshes < 3) {
            int skip = win.first_index + win_pos;
            refreshes++;
            ret = nw_stream_fetch_window(w, base, &win, (char *)w->plist,
                                         w->plist_cap, skip, -1, 0, err,
                                         sizeof(err));
            if (ret == PF_E_CANCEL) break;
            if (ret != PF_OK || win.count <= 0) {
                snprintf(stream_err, sizeof(stream_err), "%s",
                         err[0] ? err : "the segment is no longer available");
                pf_logf("stream: %s", stream_err);
                interrupted = 1;
                break;
            }
            win_pos = 0;
            pf_logf("stream: playlist refreshed at segment %d", skip);
            continue;
        }
        if (ret != PF_OK) {
            if (ret == PF_E_CANCEL) break;
            snprintf(stream_err, sizeof(stream_err), "%s",
                     err[0] ? err : pf_result_str(ret));
            pf_logf("stream: segment %d failed: %s", seg, stream_err);
            interrupted = 1;
            break;
        }
        refreshes = 0;
        {
            uint32_t fetched_ms = port_now_ms() - fetch_start;
            if (fetched_ms >= 2000u)
                pf_logf("stream: segment %d fetched in %u ms", seg, fetched_ms);
        }
        stream_ms += win.ms[win_pos] ? win.ms[win_pos] : 3000;
        append_segment(w, stream, astream, video.track_id, audio.track_id,
                       w->seg, len);
        seg++;
        win_pos++;

        if (!started && stream->write_samples > 0) {
            nw_lock(w);
            memset(&w->video, 0, sizeof(w->video));
            w->video.req = j->req;
            w->video.ok = 1;
            w->video.data = stream;
            w->video.len = w->psmf_cap;
            w->video.width = stream->width;
            w->video.height = stream->height;
            w->video.frames = (int)stream->write_samples;
            w->video.audio = astream;
            w->video.start_ticks = stream_start_ticks;
            w->video.seek_ms = stream_seek_ms;
            w->video.from_cache = 0;
            w->video_ready = 1;
            w->video_held = 1;
            nw_unlock(w);
            started = 1;
            pf_logf("stream: started after %d ms, %d samples",
                    (int)pf_vstream_buffered_ms(stream),
                    (int)stream->write_samples);
            pf_log_flush();
        }
        buffered = (int)pf_vstream_buffered_ms(stream);
        if (buffered > NW_STREAM_TARGET_MS) buffered = NW_STREAM_TARGET_MS;
        nw_stream_stage(w, 1, buffered, "");
        pf_log_flush();
    }

    port_set_wait_hook(NULL, NULL);
    if (cache) {
        pf_cache_close(cache, 1);
        cache = NULL;
        nw_lock(w);
        w->cache_active = 0;
        pf_atomic_store(&w->cache_seek_req, 0);
        nw_unlock(w);
    }
    if (nw_job_cancelled(w)) {
        pf_vstream_abort(stream);
        if (astream) pf_astream_abort(astream);
    } else if (interrupted) {
        pf_vstream_fail(stream);
        if (astream) pf_astream_fail(astream);
    } else {
        pf_vstream_end(stream);
        if (astream) pf_astream_end(astream);
    }
    if (!started) {
        nw_stream_fail(w, j->req,
                       interrupted && stream_err[0] ? stream_err
                                                    : "no video samples could be fetched");
        goto cleanup;
    }
    if (interrupted) {
        nw_stream_fail(w, j->req,
                       stream_err[0] ? stream_err : "playback interrupted");
        goto cleanup;
    }
    nw_stream_stage(w, 2, (int)pf_vstream_buffered_ms(stream), "");
    pf_logf("stream: end, %u samples, %u ms buffered",
            (unsigned)stream->write_samples,
            (unsigned)pf_vstream_buffered_ms(stream));

cleanup:
    if (!started) port_video_release_reserved();
    stream_cleanup(w);
}
