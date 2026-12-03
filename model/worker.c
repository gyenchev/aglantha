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
    w->api.on_auth = nw_auth_cb;
    w->api.on_auth_ud = w;
    if (!w->api.session.device_id[0])
        snprintf(w->api.session.device_id, sizeof(w->api.session.device_id),
                 "aglantha-%08x", (unsigned)port_random());
}

static void process(NetWorker *w, NetJob *j)
{
    if (j->kind != NJ_CLEAR_CACHE) {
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
    if (j->kind != NJ_CLEAR_CACHE && j->kind != NJ_IMAGE &&
        j->kind != NJ_REPORT && j->kind != NJ_PING) {
        PfResult nr = port_net_ensure(30000);
        if (nr != PF_OK) {
            const char *msg = nr == PF_E_TIMEOUT
                ? "Wi-Fi connection timed out"
                : "Wi-Fi is not connected. Check the PSP network settings.";
            nw_post_error(w, j->req, j->kind, msg);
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
    case NJ_IMAGE: nw_job_image(w, j); break;
    case NJ_MARK_PLAYED:
    case NJ_MARK_FAV: nw_job_mark(w, j); break;
    case NJ_CLEAR_CACHE:
        /* Only the worker touches the cache, so no lock is needed here. */
        if (w->cache) poster_cache_clear(w->cache);
        pf_logf("poster cache cleared");
        break;
    default: break;
    }
    nw_lock(w);
    if (w->vpn_enabled) {
        pf_strlcpy(w->vpn_state, vpn_state(), sizeof(w->vpn_state));
        pf_strlcpy(w->vpn_error, vpn_error(), sizeof(w->vpn_error));
    }
    w->jobs_done++;
    nw_unlock(w);
}

static void worker_main(void *arg)
{
    NetWorker *w = (NetWorker *)arg;
    pf_logf("worker: started");
    for (;;) {
        NetJob job;
        Settings config;
        int have = 0;
        int apply_config = 0;
        int clear_auth = 0;
        if (pf_atomic_load(&w->stop)) break;
        nw_lock(w);
        if (w->config_pending) {
            config = w->pending_config;
            clear_auth = w->pending_clear_auth;
            w->config_pending = 0;
            apply_config = 1;
        }
        if (w->job_count > 0) {
            job = w->jobs[w->job_head];
            w->job_head = (w->job_head + 1) % NW_JOB_MAX;
            w->job_count--;
            have = 1;
        }
        nw_unlock(w);
        if (apply_config) {
            /* ApiCtx and VPN setup are worker-owned; never mutate them while a
             * blocking request is using the current configuration. */
            configure_api(w, &config, clear_auth);
            nw_lock(w);
            w->vpn_enabled = config.vpn_enabled;
            pf_strlcpy(w->vpn_config_path, config.vpn_config_path,
                       sizeof(w->vpn_config_path));
            nw_unlock(w);
        }
        if (have) {
            process(w, &job);
            nw_drain_reports(w);
            nw_vpn_maintain();
            nw_vpn_refresh_stats(w);
            continue;
        }
        nw_drain_reports(w);
        port_sema_wait(w->wake, 200);
        nw_vpn_maintain();
        nw_vpn_refresh_stats(w);

        {
            uint32_t now = port_now_ms();
            int do_flush = 0;
            nw_lock(w);
            if (w->cache && w->cache->dirty &&
                (pf_elapsed_ms_at_least(w->last_put_ms, now, 3000) ||
                 pf_elapsed_ms_at_least(w->last_flush_ms, now, 8000))) {
                do_flush = 1;
                w->last_flush_ms = now;
            }
            nw_unlock(w);
            if (do_flush) poster_cache_flush(w->cache);
        }
        pf_log_flush();
    }
    nw_lock(w);
    if (w->cache) poster_cache_flush(w->cache);
    w->running = 0;
    nw_unlock(w);
    pf_logf("worker: stopped");
}

NetWorker *nw_start(const Settings *settings,
                    uint16_t *poster_bank, uint16_t *backdrop_bank)
{
    NetWorker *w;
    if (!settings || !poster_bank || !backdrop_bank) return NULL;
    w = (NetWorker *)pf_mem_calloc(1, sizeof(*w));
    if (!w) return NULL;
    if (port_mutex_init(&w->lock) != PF_OK) goto fail;
    if (port_sema_init(&w->wake, 0) != PF_OK) goto fail;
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
        uint32_t max_bytes = (uint32_t)PF_CLAMP(settings->cache_mb, 2, 128) * 1024u * 1024u;
        w->cache = poster_cache_open(w->cache_path, max_bytes);
        if (!w->cache) pf_logf("cache: could not open %s (continuing without)", w->cache_path);
    }
    w->last_put_ms = port_now_ms();
    w->last_flush_ms = w->last_put_ms;

    /* The subtitle scratch buffer is a fixed 256 KB and only needed once a
     * film renders subtitles locally, but asking for it that late fails on
     * the PSP: the 6 MB C heap is fragmented by browsing/playback long before
     * then, so a 256 KB block is no longer available even with system RAM
     * free.  Reserve it here, with the other long-lived worker buffers. */
    if (!w->subtext) {
        w->subtext = (char *)pf_mem_alloc(NW_SUBTEXT_CAP);
        if (w->subtext) {
            w->subtext_cap = NW_SUBTEXT_CAP;
        } else {
            uint32_t freemem = 0, maxblock = 0;
            port_memory_info(&freemem, &maxblock);
            pf_logf("worker: no memory for the %u KB subtitle buffer "
                    "(free %u KB, largest %u KB)",
                    (unsigned)(NW_SUBTEXT_CAP / 1024u),
                    (unsigned)(freemem / 1024u), (unsigned)(maxblock / 1024u));
        }
    }

    if (port_thread_start(&w->thread, "net", worker_main, w, 192) != PF_OK) {
        pf_logf("worker: could not start thread");
        goto fail;
    }
    pf_logf("worker: %s", w->cache ? "cache ready" : "no cache");
    return w;

fail:
    if (w->cache) poster_cache_close(w->cache);
    if (w->lock) port_mutex_destroy(w->lock);
    if (w->wake) port_sema_destroy(w->wake);
    pf_mem_free(w->img565);
    pf_mem_free_aligned(w->imgbuf);
    pf_mem_free(w->text);
    pf_mem_free(w->subtext);
    pf_mem_free(w->trick_px);
    pf_mem_free(w->trick_buf);
    pf_mem_free(w->plist);
    pf_mem_free(w->abuf);
    pf_mem_free(w->seg);
    pf_mem_free_aligned(w->fseg);
    pf_mem_free(w->update_body);
    port_mem_free_large(w->psmf);
    port_mem_free_large(w->audio_file);
    pf_mem_free(w);
    return NULL;
}

void nw_stop(NetWorker *w)
{
    if (!w) return;
    /* Publish the exit request before anything that can wake the worker: the
     * loop re-checks the flag after every wake-up, so a lost semaphore post
     * cannot keep it alive.  SEQ_CST store (release). */
    pf_atomic_store(&w->stop, 1);
    /* A WireGuard handshake blocks the worker for its full timeout; cancel it
     * so the join below does not have to wait for the whole retry window. */
    vpn_cancel();
    port_sema_post(w->wake);
    if (port_thread_join(w->thread, 8000) == PF_OK) {
        port_thread_destroy(w->thread);
    } else {
        pf_logf("worker: did not stop in 8s; leaving it to process exit");
        return;
    }
    pf_net_use_vpn(0);
    vpn_stop();
    if (w->cache) poster_cache_close(w->cache);
    port_mutex_destroy(w->lock);
    port_sema_destroy(w->wake);
    if (w->subtitle_ready) pf_mem_free((void *)w->subtitle.data);
    pf_mem_free(w->trick_px);
    pf_mem_free(w->trick_buf);
    pf_mem_free(w->img565);
    pf_mem_free_aligned(w->imgbuf);
    pf_mem_free(w->text);
    pf_mem_free(w->subtext);
    pf_mem_free(w->plist);
    pf_mem_free(w->abuf);
    pf_mem_free(w->seg);
    pf_mem_free_aligned(w->fseg);
    pf_mem_free(w->update_body);
    port_mem_free_large(w->psmf);
    port_mem_free_large(w->audio_file);
    pf_mem_free(w);
}
