/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "model/nw_internal.h"
#include "io/net.h"
#include "io/http.h"
#include "io/tls.h"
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

static void worker_main(void *arg);

/* pf_path_join() truncates silently; a truncated cache path must never reach
 * the Memory Stick, so require the last component to land intact.  The join
 * copies components in order, so a full trailing name also proves the
 * directory part was not cut. */
int nw_path_join_checked(char *dst, size_t cap, const char *dir,
                         const char *name)
{
    size_t n = pf_path_join(dst, cap, dir, name);
    size_t nlen = strlen(name);
    return n >= nlen && strcmp(dst + n - nlen, name) == 0;
}

void nw_auth_cb(void *ud, ApiCtx *ctx)
{
    NetWorker *w = (NetWorker *)ud;
    NwSessionEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.ok = 1;
    ev.session = ctx->session;
    pf_strlcpy(ev.user, ctx->conn.user, sizeof(ev.user));
    nw_lock(w);
    w->session = ev;
    w->lane_session = ctx->session;
    w->session_ready = 1;
    nw_unlock(w);
}

static void configure_api(NetWorker *w, const Settings *s, int clear_auth)
{
    api_set_conn(&w->api, &s->conn);
    w->conn = s->conn;
    if (clear_auth) {
        api_clear_auth(&w->api);
    } else {
        pf_strlcpy(w->api.session.token, s->token, sizeof(w->api.session.token));
        pf_strlcpy(w->api.session.user_id, s->user_id, sizeof(w->api.session.user_id));
    }
    pf_strlcpy(w->api.session.server_name, s->conn.server_name,
               sizeof(w->api.session.server_name));
    pf_strlcpy(w->api.session.server_version, s->server_version,
               sizeof(w->api.session.server_version));
    pf_strlcpy(w->api.session.device_id, s->device_id,
               sizeof(w->api.session.device_id));
    w->buffer_mode = s->video_buffer;
    w->cache_mb = s->video_cache_mb;
    /* Reserve the SD feeder buffer as soon as SD buffering is configured.
     * It lives in the user partition, so it neither fragments the 6 MB heap
     * nor competes with the network scratch buffer at stream start. */
    if (w->buffer_mode == PF_BUFFER_SD && w->cache_mb > 0)
        nw_stream_reserve_feed(w);
    w->api.on_auth = nw_auth_cb;
    w->api.on_auth_ud = w;
    w->lane_session = w->api.session;
    if (!w->api.session.device_id[0])
        snprintf(w->api.session.device_id, sizeof(w->api.session.device_id),
                 "aglantha-%08x", (unsigned)port_random());
}

int nw_cache_get(NetWorker *w, const char *key, void *pixels, int wpx, int hpx)
{
    int ok;
    if (!w || !w->cache) return 0;
    port_mutex_lock(w->cache_lock);
    ok = poster_cache_get(w->cache, key, pixels, wpx, hpx);
    port_mutex_unlock(w->cache_lock);
    return ok;
}

int nw_cache_put(NetWorker *w, const char *key, const void *pixels, int wpx,
                 int hpx)
{
    int ok;
    if (!w || !w->cache) return 0;
    port_mutex_lock(w->cache_lock);
    ok = poster_cache_put(w->cache, key, pixels, wpx, hpx);
    port_mutex_unlock(w->cache_lock);
    return ok;
}

void nw_cache_flush(NetWorker *w)
{
    if (!w || !w->cache) return;
    port_mutex_lock(w->cache_lock);
    poster_cache_flush(w->cache);
    port_mutex_unlock(w->cache_lock);
}

void nw_cache_clear(NetWorker *w)
{
    if (!w || !w->cache) return;
    port_mutex_lock(w->cache_lock);
    poster_cache_clear(w->cache);
    port_mutex_unlock(w->cache_lock);
    nw_preload_cursor_clear();
    nw_lock(w);
    if (!w->preload_active) {
        w->preload_done = 0;
        w->preload_total = 0;
        w->preload_start = 0;
    }
    nw_unlock(w);
}

int nw_cache_dirty(NetWorker *w)
{
    int dirty;
    if (!w || !w->cache) return 0;
    port_mutex_lock(w->cache_lock);
    dirty = w->cache->dirty;
    port_mutex_unlock(w->cache_lock);
    return dirty;
}

void nw_cache_stats(NetWorker *w, int *entries, uint32_t *bytes,
                    uint32_t *max, int *hits, int *misses)
{
    if (!w || !w->cache) return;
    port_mutex_lock(w->cache_lock);
    poster_cache_stats(w->cache, entries, bytes, max, hits, misses);
    port_mutex_unlock(w->cache_lock);
}

/* GitHub is public internet: these jobs must run with the VPN down instead of
 * failing closed behind nw_vpn_sync(). */
static int job_is_public_internet(int kind)
{
    return kind == NJ_UPDATE_LIST || kind == NJ_UPDATE_DOWNLOAD ||
           kind == NJ_ISSUE;
}

int nw_error_is_offline(const char *msg)
{
    return msg && !strcmp(msg, NW_ERR_OFFLINE);
}

static void process(NetWorker *w, NetJob *j, int lane)
{
    if (lane == NW_LANE_API && j->kind != NJ_CLEAR_CACHE &&
        !job_is_public_internet(j->kind)) {
        char verr[160] = "";
        if (nw_vpn_sync(w, verr, sizeof(verr)) != 0) {
            nw_post_error(w, j->req, j->kind, verr);
            return;
        }
    }
    if (j->kind == NJ_VPN) {
        /* Sync only; status is read by the UI. */
        nw_lock(w);
        if (w->vpn_enabled) {
            pf_strlcpy(w->vpn_state, vpn_state(), sizeof(w->vpn_state));
            pf_strlcpy(w->vpn_error, vpn_error(), sizeof(w->vpn_error));
        }
        w->jobs_done++;
        nw_unlock(w);
        return;
    }
    if (lane == NW_LANE_API && j->kind != NJ_CLEAR_CACHE &&
        j->kind != NJ_IMAGE && j->kind != NJ_REPORT && j->kind != NJ_PING &&
        port_net_state() != PORT_NET_CONNECTED) {
        if (j->kind == NJ_PRELOAD) {
            /* Requeueing now would spin against a dead link. */
            nw_preload_finish(w);
            return;
        }
        if (j->kind != NJ_VPN && j->kind != NJ_BROWSE &&
            j->kind != NJ_VPN_TEST) {
            nw_post_error(w, j->req, j->kind, NW_ERR_OFFLINE);
            return;
        }
    }
    switch (j->kind) {
    case NJ_AUTH: nw_job_auth(w, j); break;
    case NJ_HOME: nw_job_home(w, j); break;
    case NJ_LIST: nw_job_list(w, j); break;
    case NJ_SEARCH: nw_job_search(w, j); break;
    case NJ_DETAIL: nw_job_detail(w, j); break;
    case NJ_PLAY_NEXT: nw_job_play_next(w, j); break;
    case NJ_PLAYBACK: nw_job_playback(w, j); break;
    case NJ_SUBTITLE: nw_job_subtitle(w, j); break;
    case NJ_EXTRAS: nw_job_extras(w, j); break;
    case NJ_TRICKPLAY: nw_job_trickplay(w, j); break;
    case NJ_STREAM: nw_job_stream(w, j); break;
    case NJ_PING: nw_job_ping(w); break;
    case NJ_BANDWIDTH: nw_job_bandwidth(w, j); break;
    case NJ_VPN_TEST: nw_job_vpn_test(w, j); break;
    case NJ_BROWSE: nw_job_browse(w); break;
    case NJ_MUSIC: nw_job_music(w, j); break;
    case NJ_AUDIO: nw_job_audio(w, j); break;
    case NJ_LYRICS: nw_job_lyrics(w, j); break;
    case NJ_PLAYLIST: nw_job_playlist(w, j); break;
    case NJ_THEME: nw_job_theme(w, j); break;
    case NJ_UPDATE_LIST: nw_job_update_list(w, j); break;
    case NJ_UPDATE_DOWNLOAD: nw_job_update_download(w, j); break;
    case NJ_ISSUE: nw_job_issue(w, j); break;
    case NJ_IMAGE: nw_job_image(w, j); break;
    case NJ_PRELOAD: nw_job_preload(w, j); break;
    case NJ_MARK_PLAYED:
    case NJ_MARK_FAV: nw_job_mark(w, j); break;
    case NJ_CLEAR_CACHE:
        nw_cache_clear(w);
        pf_logf("poster cache cleared");
        break;
    default: break;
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
        if (w->vpn_enabled) {
            pf_strlcpy(w->vpn_state, vstate, sizeof(w->vpn_state));
            pf_strlcpy(w->vpn_error, verr, sizeof(w->vpn_error));
        }
        w->jobs_done++;
        nw_unlock(w);
    }
}

static void worker_main(void *arg)
{
    NwLane *lane = (NwLane *)arg;
    NetWorker *w = lane->w;
    pf_logf("worker: lane %d started", lane->id);
    for (;;) {
        NetJob job;
        Settings config;
        int have = 0;
        int apply_config = 0;
        int clear_auth = 0;
        if (pf_atomic_load(&w->stop)) break;
        nw_lock(w);
        if (lane->id == NW_LANE_API && w->config_pending) {
            config = w->pending_config;
            clear_auth = w->pending_clear_auth;
            w->config_pending = 0;
            apply_config = 1;
        }
        if (lane->count > 0) {
            job = lane->jobs[lane->head];
            lane->head = (lane->head + 1) % lane->cap;
            lane->count--;
            have = 1;
        }
        nw_unlock(w);
        if (apply_config) {
            /* ApiCtx and VPN setup are worker-owned; never mutate them while a
             * blocking request is using the current configuration. */
            nw_lock(w);
            configure_api(w, &config, clear_auth);
            nw_unlock(w);
        }
        if (have) {
            process(w, &job, lane->id);
            if (lane->id == NW_LANE_CONTROL) nw_drain_reports(w);
            if (lane->id == NW_LANE_API) nw_vpn_refresh_stats(w);
            continue;
        }
        if (lane->id == NW_LANE_CONTROL) nw_drain_reports(w);
        if (lane->id == NW_LANE_API) nw_vpn_refresh_stats(w);
        port_sema_wait(lane->wake, 200);

        if (lane->id == NW_LANE_API) {
            uint32_t now = port_now_ms();
            int do_flush = 0;
            nw_lock(w);
            if (w->cache &&
                (pf_elapsed_ms_at_least(w->last_put_ms, now, 3000) ||
                 pf_elapsed_ms_at_least(w->last_flush_ms, now, 8000))) {
                do_flush = nw_cache_dirty(w);
                w->last_flush_ms = now;
            }
            nw_unlock(w);
            if (do_flush) nw_cache_flush(w);
        }
        pf_log_flush();
    }
    if (lane->id == NW_LANE_API) {
        nw_cache_flush(w);
        nw_lock(w);
        w->running = 0;
        nw_unlock(w);
    }
    pf_logf("worker: lane %d stopped", lane->id);
}

NetWorker *nw_start(const Settings *settings,
                    uint16_t *poster_bank, uint16_t *backdrop_bank)
{
    static const int lane_caps[NW_LANE_COUNT] = { 32, 32, 2, 8, 4 };
    static const char *lane_names[NW_LANE_COUNT] = {
        "api", "img", "stream", "ctl", "public"
    };
    /* The public lane runs the same GitHub HTTPS path the API lane used to
     * own (TLS handshake plus the 8-release list), so it needs the same
     * headroom; 128 KB overflowed the PSP stack during an update check. */
    static const int lane_stack[NW_LANE_COUNT] = { 192, 192, 192, 192, 192 };
    NetWorker *w;
    int i, started = 0;
    if (!settings || !poster_bank || !backdrop_bank) return NULL;
    w = (NetWorker *)pf_mem_calloc(1, sizeof(*w));
    if (!w) return NULL;
    if (port_mutex_init(&w->lock) != PF_OK) goto fail;
    if (port_mutex_init(&w->cache_lock) != PF_OK) goto fail;
    if (port_mutex_init(&w->jpeg_lock) != PF_OK) goto fail;
    for (i = 0; i < NW_LANE_COUNT; i++) {
        NwLane *lane = &w->lanes[i];
        lane->w = w;
        lane->id = i;
        lane->cap = lane_caps[i];
        lane->jobs = (NetJob *)pf_mem_calloc((size_t)lane->cap, sizeof(NetJob));
        if (!lane->jobs) goto fail;
        if (port_sema_init(&lane->wake, 0) != PF_OK) goto fail;
    }
    /* Compatibility alias for callers that still wake the API lane. */
    w->wake = w->lanes[NW_LANE_API].wake;
    w->poster_bank = poster_bank;
    w->backdrop_bank = backdrop_bank;
    w->running = 1;
    pf_net_use_vpn(0);
    api_init(&w->api, settings);
    configure_api(w, settings, 0);
    w->vpn_enabled = settings->vpn_enabled;
    pf_strlcpy(w->vpn_config_path, settings->vpn_config_path, sizeof(w->vpn_config_path));

    {
        /* A crash or power loss leaves the previous playback cache behind. */
        char stale[340];
        if (nw_path_join_checked(stale, sizeof(stale), port_cache_dir(),
                                 "playback.pak"))
            port_fs_remove(stale);
        else
            pf_logf("cache: stale playback path is too long; skipping removal");
    }
    if (!nw_path_join_checked(w->cache_path, sizeof(w->cache_path),
                              port_cache_dir(), "posters.pak")) {
        w->cache_path[0] = 0;
        pf_logf("cache: cache path is too long; running without a poster cache");
    } else {
        uint32_t max_bytes = (uint32_t)PF_CLAMP(settings->cache_mb, 2, 512) * 1024u * 1024u;
        w->cache = poster_cache_open(w->cache_path, max_bytes);
        if (!w->cache) pf_logf("cache: could not open %s (continuing without)", w->cache_path);
    }
    w->last_put_ms = port_now_ms();
    w->last_flush_ms = w->last_put_ms;

    pf_net_lock_init();
    pf_tls_lock_init();
    vpn_init();
    vpn_pump_start(nw_vpn_manage, w);
    for (i = 0; i < NW_LANE_COUNT; i++) {
        NwLane *lane = &w->lanes[i];
        if (port_thread_start(&lane->thread, lane_names[i], worker_main, lane,
                              lane_stack[i]) != PF_OK) {
            pf_logf("worker: could not start lane %d", i);
            pf_atomic_store(&w->stop, 1);
            while (started > 0) {
                NwLane *prev = &w->lanes[--started];
                port_sema_post(prev->wake);
                if (port_thread_join(prev->thread, 2000) == PF_OK)
                    port_thread_destroy(prev->thread);
                prev->thread = NULL;
            }
            goto fail;
        }
        started++;
    }
    pf_logf("worker: %d lanes, %s", NW_LANE_COUNT,
            w->cache ? "cache ready" : "no cache");
    return w;

fail:
    pf_http_close_idle();
    vpn_pump_stop();
    pf_net_lock_shutdown();
    pf_tls_lock_shutdown();
    if (w->cache) poster_cache_close(w->cache);
    for (i = 0; i < NW_LANE_COUNT; i++) {
        if (w->lanes[i].thread) port_thread_destroy(w->lanes[i].thread);
        if (w->lanes[i].wake) port_sema_destroy(w->lanes[i].wake);
        pf_mem_free(w->lanes[i].jobs);
    }
    if (w->cache_lock) port_mutex_destroy(w->cache_lock);
    if (w->jpeg_lock) port_mutex_destroy(w->jpeg_lock);
    if (w->lock) port_mutex_destroy(w->lock);
    pf_mem_free(w->img565);
    pf_mem_free_aligned(w->imgbuf);
    pf_mem_free(w->pre_img565);
    pf_mem_free_aligned(w->pre_imgbuf);
    pf_mem_free(w->text);
    pf_mem_free(w->trick_px);
    pf_mem_free(w->trick_buf);
    pf_mem_free(w->plist);
    pf_mem_free(w->abuf);
    pf_mem_free(w->seg);
    port_mem_free_large(w->fseg);
    pf_mem_free(w->update_body);
    port_mem_free_large(w->psmf);
    port_mem_free_large(w->audio_file);
    pf_mem_free(w);
    return NULL;
}

void nw_stop(NetWorker *w)
{
    int i, stopped = 1;
    if (!w) return;
    /* Publish the exit request before anything that can wake a lane: every
     * loop re-checks the flag after a wake-up, so a lost semaphore post cannot
     * keep it alive.  SEQ_CST store (release). */
    pf_atomic_store(&w->stop, 1);
    /* A WireGuard handshake blocks its lane for the full timeout; cancel it
     * so the joins below do not have to wait for the retry window. */
    vpn_cancel();
    for (i = 0; i < NW_LANE_COUNT; i++)
        if (w->lanes[i].wake) port_sema_post(w->lanes[i].wake);
    for (i = 0; i < NW_LANE_COUNT; i++) {
        NwLane *lane = &w->lanes[i];
        if (!lane->thread) continue;
        if (port_thread_join(lane->thread, 8000) == PF_OK) {
            port_thread_destroy(lane->thread);
            lane->thread = NULL;
        } else {
            pf_logf("worker: lane %d did not stop in 8s; leaving it",
                    lane->id);
            stopped = 0;
        }
    }
    if (!stopped) {
        vpn_pump_stop();
        return;
    }
    pf_http_close_idle();
    pf_net_use_vpn(0);
    vpn_pump_stop();
    vpn_stop();
    pf_net_lock_shutdown();
    pf_tls_lock_shutdown();
    if (w->cache) poster_cache_close(w->cache);
    for (i = 0; i < NW_LANE_COUNT; i++) {
        if (w->lanes[i].wake) port_sema_destroy(w->lanes[i].wake);
        pf_mem_free(w->lanes[i].jobs);
    }
    port_mutex_destroy(w->cache_lock);
    port_mutex_destroy(w->jpeg_lock);
    port_mutex_destroy(w->lock);
    if (w->subtitle_ready) pf_mem_free((void *)w->subtitle.data);
    pf_mem_free(w->trick_px);
    pf_mem_free(w->trick_buf);
    pf_mem_free(w->img565);
    pf_mem_free_aligned(w->imgbuf);
    pf_mem_free(w->pre_img565);
    pf_mem_free_aligned(w->pre_imgbuf);
    pf_mem_free(w->text);
    pf_mem_free(w->plist);
    pf_mem_free(w->abuf);
    pf_mem_free(w->seg);
    port_mem_free_large(w->fseg);
    pf_mem_free(w->update_body);
    port_mem_free_large(w->psmf);
    port_mem_free_large(w->audio_file);
    pf_mem_free(w);
}
