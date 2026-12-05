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

void nw_enqueue(NetWorker *w, const NetJob *job)
{
    /* Progress reports are not urgent; start/stop reports and navigation
     * must not wait behind a screenful of poster downloads. */
    int priority = job->kind != NJ_IMAGE && job->kind != NJ_PING &&
                   job->kind != NJ_PRELOAD;
    nw_lock(w);
    if (w->job_count >= NW_JOB_MAX) {
        if (job->kind == NJ_PRELOAD) w->preload_active = 0;
        nw_unlock(w);
        if (job->kind == NJ_IMAGE) {
            pf_logf("worker: queue full, failing image request %d", job->req);
            nw_post_image(w, job->req, job->slot, 0, job->id, job->backdrop);
        } else if (job->kind == NJ_PING) {
            /* Keepalives are disposable. */
        } else if (job->kind == NJ_BROWSE) {
            /* Memory-mode toggles are best effort; the next one retries. */
        } else if (job->kind == NJ_PRELOAD) {
            pf_logf("worker: queue full, poster preload stopped");
        } else {
            pf_logf("worker: queue full, dropping job %d", job->kind);
            nw_post_error(w, job->req, job->kind, "Network queue full");
        }
        return;
    }
    if (priority) {
        w->job_head = (w->job_head + NW_JOB_MAX - 1) % NW_JOB_MAX;
        w->jobs[w->job_head] = *job;
    } else {
        w->jobs[(w->job_head + w->job_count) % NW_JOB_MAX] = *job;
    }
    w->job_count++;
    nw_unlock(w);
    port_sema_post(w->wake);
}

int nw_take_pending_subtitle(NetWorker *w, NetJob *out)
{
    int i, kept = 0, found = 0;
    nw_lock(w);
    for (i = 0; i < w->job_count; i++) {
        int src = (w->job_head + i) % NW_JOB_MAX;
        if (w->jobs[src].kind == NJ_SUBTITLE) {
            /* Subtitle changes supersede earlier selections; enqueue puts the
             * newest request first. */
            if (!found) {
                *out = w->jobs[src];
                found = 1;
            }
            continue;
        }
        if (kept != i)
            w->jobs[(w->job_head + kept) % NW_JOB_MAX] = w->jobs[src];
        kept++;
    }
    if (found) w->job_count = kept;
    nw_unlock(w);
    return found;
}

void nw_set_config(NetWorker *w, const Settings *s, int clear_auth)
{
    if (!w || !s) return;
    nw_lock(w);
    w->pending_config = *s;
    w->pending_clear_auth = w->config_pending
        ? w->pending_clear_auth || clear_auth : clear_auth;
    w->config_pending = 1;
    nw_unlock(w);
    pf_logf("worker: config updated (%s:%d%s, vpn %s)", s->conn.host, s->conn.port,
            clear_auth ? ", auth cleared" : "", s->vpn_enabled ? "on" : "off");
}

static void fill_base_job(NetJob *j, int kind, int req)
{
    memset(j, 0, sizeof(*j));
    j->kind = kind;
    j->req = req;
    j->slot = -1;
}

void nw_request_auth(NetWorker *w, int req)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_AUTH, req);
    nw_enqueue(w, &j);
}

void nw_request_home(NetWorker *w, int req, unsigned flags)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_HOME, req);
    j.flags = (int)flags;
    nw_enqueue(w, &j);
}

void nw_request_list(NetWorker *w, int req, const char *parent_id, int recursive,
                     const char *include_types, const char *search,
                     int start, int limit, int sort_mode, int filter_mode)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_LIST, req);
    pf_strlcpy(j.parent, parent_id ? parent_id : "", sizeof(j.parent));
    pf_strlcpy(j.include, include_types ? include_types : "", sizeof(j.include));
    pf_strlcpy(j.search, search ? search : "", sizeof(j.search));
    j.recursive = recursive;
    j.start = start;
    j.limit = limit;
    j.sort = sort_mode;
    j.filter = filter_mode;
    nw_enqueue(w, &j);
}

void nw_request_search(NetWorker *w, int req, const char *query,
                       const char *parent_id, int start, int limit)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_SEARCH, req);
    pf_strlcpy(j.search, query ? query : "", sizeof(j.search));
    pf_strlcpy(j.parent, parent_id ? parent_id : "", sizeof(j.parent));
    j.start = start;
    j.limit = limit;
    nw_enqueue(w, &j);
}

void nw_request_detail(NetWorker *w, int req, const char *item_id)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_DETAIL, req);
    pf_strlcpy(j.id, item_id ? item_id : "", sizeof(j.id));
    nw_enqueue(w, &j);
}

void nw_request_play_next(NetWorker *w, int req, const char *item_id, int item_type)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_PLAY_NEXT, req);
    pf_strlcpy(j.id, item_id ? item_id : "", sizeof(j.id));
    j.item_type = item_type;
    nw_enqueue(w, &j);
}

void nw_request_next_episode(NetWorker *w, int req, const char *item_id,
                             const char *season_id, const char *series_id)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_PLAY_NEXT, req);
    pf_strlcpy(j.id, item_id ? item_id : "", sizeof(j.id));
    pf_strlcpy(j.parent, season_id ? season_id : "", sizeof(j.parent));
    pf_strlcpy(j.series, series_id ? series_id : "", sizeof(j.series));
    j.item_type = PF_ITEM_EPISODE;
    nw_enqueue(w, &j);
}

void nw_request_playback(NetWorker *w, int req, const char *item_id,
                         int bitrate_kbps, long long start_ticks,
                         int audio_stream, int sub_stream)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_PLAYBACK, req);
    pf_strlcpy(j.id, item_id ? item_id : "", sizeof(j.id));
    j.bitrate = bitrate_kbps;
    j.ticks = start_ticks;
    j.audio_index = audio_stream;
    j.sub_index = sub_stream;
    nw_enqueue(w, &j);
}

void nw_request_subtitle(NetWorker *w, int req, const char *item_id,
                         const char *media_source_id, int index)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_SUBTITLE, req);
    pf_strlcpy(j.id, item_id ? item_id : "", sizeof(j.id));
    pf_strlcpy(j.parent, media_source_id ? media_source_id : "", sizeof(j.parent));
    j.sub_index = index;
    nw_enqueue(w, &j);
}

void nw_request_extras(NetWorker *w, int req, const char *item_id)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_EXTRAS, req);
    pf_strlcpy(j.id, item_id ? item_id : "", sizeof(j.id));
    nw_enqueue(w, &j);
}

void nw_request_trickplay(NetWorker *w, int req, const char *item_id,
                          const char *media_source_id, int tile_index,
                          int width, int tile_w, int tile_h,
                          int thumb_w, int thumb_h, int sx, int sy)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_TRICKPLAY, req);
    pf_strlcpy(j.id, item_id ? item_id : "", sizeof(j.id));
    pf_strlcpy(j.parent, media_source_id ? media_source_id : "",
               sizeof(j.parent));
    j.tp_index = tile_index;
    j.tp_width = width;
    j.tp_tile_w = tile_w;
    j.tp_tile_h = tile_h;
    j.tp_thumb_w = thumb_w;
    j.tp_thumb_h = thumb_h;
    j.tp_sx = sx;
    j.tp_sy = sy;
    nw_enqueue(w, &j);
}

void nw_request_stream(NetWorker *w, int req, const char *url,
                       long long start_ticks)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_STREAM, req);
    pf_strlcpy(j.url, url ? url : "", sizeof(j.url));
    j.ticks = start_ticks;
    nw_enqueue(w, &j);
}

void nw_request_music(NetWorker *w, int req, const char *parent_id, int recursive,
                      const char *include_types, int start, int limit,
                      int sort_mode, int artist_mode)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_MUSIC, req);
    pf_strlcpy(j.parent, parent_id ? parent_id : "", sizeof(j.parent));
    pf_strlcpy(j.include, include_types ? include_types : "", sizeof(j.include));
    j.recursive = recursive;
    j.start = start;
    j.limit = limit;
    j.sort = sort_mode;
    j.op = artist_mode;
    nw_enqueue(w, &j);
}

void nw_request_audio(NetWorker *w, int req, const char *item_id,
                      long long start_ticks)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_AUDIO, req);
    pf_strlcpy(j.id, item_id ? item_id : "", sizeof(j.id));
    j.ticks = start_ticks;
    nw_enqueue(w, &j);
}

void nw_audio_release(NetWorker *w)
{
    if (!w) return;
    nw_lock(w);
    memset(&w->audio, 0, sizeof(w->audio));
    w->audio_ready = 0;
    nw_unlock(w);
}

void nw_request_lyrics(NetWorker *w, int req, const char *item_id)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_LYRICS, req);
    pf_strlcpy(j.id, item_id ? item_id : "", sizeof(j.id));
    nw_enqueue(w, &j);
}

void nw_request_playlist(NetWorker *w, int req, int op, const char *playlist_id,
                         const char *name, const char *item_id,
                         const char *entry_id)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_PLAYLIST, req);
    j.op = op;
    pf_strlcpy(j.id, playlist_id ? playlist_id : "", sizeof(j.id));
    pf_strlcpy(j.name, name ? name : "", sizeof(j.name));
    pf_strlcpy(j.parent, item_id ? item_id : "", sizeof(j.parent));
    pf_strlcpy(j.entry, entry_id ? entry_id : "", sizeof(j.entry));
    nw_enqueue(w, &j);
}

void nw_request_theme(NetWorker *w, int req, const char *item_id)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_THEME, req);
    pf_strlcpy(j.id, item_id ? item_id : "", sizeof(j.id));
    nw_enqueue(w, &j);
}

void nw_request_image(NetWorker *w, int req, const char *id, int backdrop,
                      const char *tag, int slot)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_IMAGE, req);
    pf_strlcpy(j.id, id ? id : "", sizeof(j.id));
    pf_strlcpy(j.tag, tag ? tag : "", sizeof(j.tag));
    j.backdrop = backdrop;
    j.slot = slot;
    nw_enqueue(w, &j);
}

void nw_request_mark(NetWorker *w, int req, const char *item_id, int favorite, int value)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, favorite ? NJ_MARK_FAV : NJ_MARK_PLAYED, req);
    pf_strlcpy(j.id, item_id ? item_id : "", sizeof(j.id));
    j.value = value;
    nw_enqueue(w, &j);
}

void nw_request_ping(NetWorker *w)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_PING, 0);
    nw_enqueue(w, &j);
}

void nw_request_bandwidth(NetWorker *w, int req, const char *fallback_item_id)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_BANDWIDTH, req);
    pf_strlcpy(j.id, fallback_item_id ? fallback_item_id : "", sizeof(j.id));
    nw_enqueue(w, &j);
}

void nw_request_update_list(NetWorker *w, int req)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_UPDATE_LIST, req);
    nw_enqueue(w, &j);
}

void nw_request_update_download(NetWorker *w, int req, const char *url,
                                unsigned long size, const char *version,
                                int package)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_UPDATE_DOWNLOAD, req);
    pf_strlcpy(j.url, url ? url : "", sizeof(j.url));
    pf_strlcpy(j.name, version ? version : "", sizeof(j.name));
    j.package = package ? 1 : 0;
    j.ticks = (long long)size;
    nw_enqueue(w, &j);
}

void nw_request_issue(NetWorker *w, int req, const char *title_id,
                      const char *token)
{
    NetJob j;
    if (!w) return;
    /* The UI serialises reports, so one token slot is enough; the worker
     * wipes it as soon as the request starts. */
    nw_lock(w);
    pf_strlcpy(w->issue_token, token ? token : "", sizeof(w->issue_token));
    nw_unlock(w);
    fill_base_job(&j, NJ_ISSUE, req);
    pf_strlcpy(j.report_id, title_id ? title_id : "", sizeof(j.report_id));
    nw_enqueue(w, &j);
}

int nw_cache_range(NetWorker *w, long long *start_ticks, long long *end_ticks)
{
    int ok;
    if (!w) return 0;
    nw_lock(w);
    ok = w->cache_active && w->cache_end_ticks > w->cache_start_ticks;
    if (ok) {
        if (start_ticks) *start_ticks = w->cache_start_ticks;
        if (end_ticks) *end_ticks = w->cache_end_ticks;
    }
    nw_unlock(w);
    return ok;
}

int nw_ram_buffer_ms(NetWorker *w)
{
    int ms = 0;
    if (!w) return 0;
    nw_lock(w);
    if (w->psmf) {
        PfVideoStream *s = (PfVideoStream *)w->psmf;
        if (s->magic == PF_VSTREAM_MAGIC)
            ms = (int)pf_vstream_buffered_ms(s);
    }
    nw_unlock(w);
    return ms;
}

int nw_cache_usage(NetWorker *w, uint32_t *used, uint32_t *cap)
{
    int ok;
    if (!w) return 0;
    nw_lock(w);
    ok = w->cache_active && w->cache_store.cap_bytes > 0;
    if (ok) {
        if (used) *used = w->cache_used_bytes;
        if (cap) *cap = w->cache_store.cap_bytes;
    }
    nw_unlock(w);
    return ok;
}

int nw_buffer_range(NetWorker *w, long long *start_ticks, long long *end_ticks)
{
    int ok = 0;
    long long start = 0, end = 0;
    if (!w) return 0;
    nw_lock(w);
    if (w->cache_active && w->cache_end_ticks > w->cache_start_ticks) {
        start = w->cache_start_ticks;
        end = w->cache_end_ticks;
        ok = end > start;
    } else if (w->psmf) {
        PfVideoStream *s = (PfVideoStream *)w->psmf;
        if (s->magic == PF_VSTREAM_MAGIC && s->write_ms > s->read_ms) {
            start = w->stream_start_ticks + (long long)s->read_ms * 10000LL;
            end = w->stream_start_ticks + (long long)s->write_ms * 10000LL;
            ok = end > start;
        }
    }
    nw_unlock(w);
    if (ok) {
        if (start_ticks) *start_ticks = start;
        if (end_ticks) *end_ticks = end;
    }
    return ok;
}

void nw_request_cache_seek(NetWorker *w, int req, long long ticks)
{
    if (!w) return;
    nw_lock(w);
    w->cache_seek_req_id = req;
    w->cache_seek_ticks = ticks;
    /* Release (SEQ_CST) so the id/ticks above are visible to a worker that
     * acquire-loads the flag.  The worker still reads the pair under lock. */
    pf_atomic_store(&w->cache_seek_req, 1);
    nw_unlock(w);
    port_sema_post(w->wake);
}

void nw_request_clear_cache(NetWorker *w)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_CLEAR_CACHE, 0);
    nw_enqueue(w, &j);
}

void nw_requeue_preload(NetWorker *w)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_PRELOAD, 0);
    nw_enqueue(w, &j);
}

void nw_preload_toggle(NetWorker *w)
{
    if (!w) return;
    nw_lock(w);
    if (w->preload_active) {
        pf_atomic_store(&w->preload_abort, 1);
        nw_unlock(w);
        return;
    }
    w->preload_active = 1;
    w->preload_done = 0;
    w->preload_total = 0;
    w->preload_start = 0;
    w->preload_index = 0;
    w->preload_page_valid = 0;
    pf_atomic_store(&w->preload_abort, 0);
    nw_unlock(w);
    pf_logf("preload: requested");
    nw_requeue_preload(w);
}

void nw_request_vpn(NetWorker *w)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_VPN, 0);
    nw_enqueue(w, &j);
}

void nw_request_vpn_test(NetWorker *w, int req)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_VPN_TEST, req);
    nw_enqueue(w, &j);
}

void nw_request_vpn_retry(NetWorker *w)
{
    NetJob j;
    if (!w) return;
    nw_lock(w);
    w->vpn_retry = 1;
    nw_unlock(w);
    fill_base_job(&j, NJ_VPN, 0);
    nw_enqueue(w, &j);
}

void nw_flush(NetWorker *w)
{
    (void)w;
    /* The worker flushes the pack itself when idle and on shutdown. */
    pf_log_flush();
}
