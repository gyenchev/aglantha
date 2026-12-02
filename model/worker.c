/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "model/worker.h"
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

#define NW_JOB_MAX 32
#define NW_REPORT_EVENTS 16
#define NW_IMAGE_EVENTS 32
#define NW_MARK_EVENTS 8
#define NW_ERROR_EVENTS 8
#define NW_IMG_BUF_CAP (512 * 1024)
#define NW_TEXT_CAP (192 * 1024)
#define NW_PLIST_CAP (512 * 1024)
#define NW_AUDIO_CAP (512 * 1024)
#define NW_SEG_CAP (1024 * 1024)
#define NW_VIDEO_CAP_MAX (4 * 1024 * 1024)
#define NW_VIDEO_CAP_MID (3 * 1024 * 1024)
#define NW_VIDEO_CAP_MIN (2560 * 1024)
#define NW_STREAM_TARGET_MS 30000
#define NW_STREAM_START_MS  3000
#define NW_SEGMENT_RETRY_MS 250
#define NW_SUBTEXT_CAP (256 * 1024)

#define NJ_AUTH NW_JOB_AUTH
#define NJ_HOME NW_JOB_HOME
#define NJ_LIST NW_JOB_LIST
#define NJ_DETAIL NW_JOB_DETAIL
#define NJ_IMAGE NW_JOB_IMAGE
#define NJ_MARK_PLAYED NW_JOB_MARK_PLAYED
#define NJ_MARK_FAV NW_JOB_MARK_FAV
#define NJ_CLEAR_CACHE NW_JOB_CLEAR_CACHE
#define NJ_VPN NW_JOB_VPN
#define NJ_VPN_TEST NW_JOB_VPN_TEST
#define NJ_PLAY_NEXT NW_JOB_PLAY_NEXT
#define NJ_PLAYBACK NW_JOB_PLAYBACK
#define NJ_SUBTITLE NW_JOB_SUBTITLE
#define NJ_STREAM NW_JOB_STREAM
#define NJ_REPORT NW_JOB_REPORT
#define NJ_PING NW_JOB_PING
#define NJ_BROWSE NW_JOB_BROWSE

typedef struct NetJob {
    int  kind;
    int  req;
    int  start, limit, sort, filter, flags;
    int  slot, value, recursive;
    int  backdrop;
    int  item_type;
    int  bitrate;
    int  audio_index, sub_index;
    long long ticks;
    char id[PF_ID_MAX];
    char parent[PF_ID_MAX];
    char tag[24];
    char include[64];
    char search[64];
    char url[1200];
    PfPlaybackReport report;
} NetJob;

struct NetWorker {
    PortMutex *lock;
    PortSema  *wake;
    PortThread *thread;
    int        running;
    volatile int stop;          /* pf_atomic_*: UI asks the worker to exit */
    Settings   pending_config;
    int        config_pending;
    int        pending_clear_auth;

    NetJob jobs[NW_JOB_MAX];
    int    job_head, job_count;
    PfPlaybackReport reports[NW_REPORT_EVENTS];
    int    report_head, report_tail, report_count;
    uint32_t report_last_seq;
    uint32_t ping_log_ms;

    int buffer_mode;
    int cache_mb;
    PfPlaybackCache cache_store;
    int cache_active;
    long long cache_base_ticks;
    long long cache_start_ticks;
    long long cache_end_ticks;
    uint32_t cache_used_bytes;
    /* pf_atomic_*: release-stored after cache_seek_req_id/ticks are published,
     * acquire-loaded by the worker, which then reads the id/ticks under lock. */
    volatile int cache_seek_req;
    int cache_seek_req_id;
    long long cache_seek_ticks;

    ApiCtx api;
    PfConnConfig conn;
    PosterCache *cache;
    char cache_path[320];

    uint16_t *poster_bank;
    uint16_t *backdrop_bank;
    uint16_t *img565;
    uint8_t  *imgbuf;
    volatile int browse_paused;     /* pf_atomic_*: player owns the scratch banks */

    int home_ready, home_req;
    HomeData home;
    int list_ready, list_req;
    ListData list;
    int play_next_ready;
    NwItemEvent play_next;
    int playback_ready;
    NwPlaybackEvent playback;
    int subtitle_ready;
    NwSubtitleEvent subtitle;
    char *subtext;
    size_t subtext_cap;
    int video_ready;
    NwVideoEvent video;
    uint8_t *psmf;
    uint32_t psmf_cap, psmf_len;
    long long stream_start_ticks;
    uint8_t *seg;
    uint8_t *fseg;          /* feeder scratch, separate from the network one */
    uint8_t *text;
    uint8_t *plist;
    size_t   plist_cap;
    uint8_t *abuf;
    size_t   abuf_cap;
    int stream_stage;       /* 0 playlist/init, 1 segments, 2 done, -1 error */
    int stream_ms;
    int stream_target;
    char stream_err[API_ERR_MAX];
    volatile int stream_abort;      /* pf_atomic_*: player closed the stream */
    int detail_ready, detail_req;
    ItemDetail detail;

    NwImageEvent images[NW_IMAGE_EVENTS];
    int image_head, image_tail, image_count;
    NwMarkEvent marks[NW_MARK_EVENTS];
    int mark_head, mark_tail, mark_count;
    NwError errs[NW_ERROR_EVENTS];
    int err_head, err_tail, err_count;
    NwSessionEvent session;
    int session_ready;
    NwVpnTestEvent vpn_test;
    int vpn_test_ready;

    int jobs_done;
    uint32_t last_put_ms;
    uint32_t last_flush_ms;

    int vpn_enabled;
    int vpn_active;
    int vpn_retry;
    char vpn_config_path[200];
    char vpn_last_path[200];
    char vpn_state[24];
    char vpn_error[160];
    WgStats vpn_stats;
    uint32_t vpn_sample_ms;
    uint64_t vpn_sample_rx, vpn_sample_tx;
    uint32_t vpn_rx_rate[NW_VPN_RATE_SAMPLES];
    uint32_t vpn_tx_rate[NW_VPN_RATE_SAMPLES];
    int vpn_rate_head;
    int vpn_rate_count;
};

static void worker_main(void *arg);
static void drain_reports(NetWorker *w);


static void lock(NetWorker *w) { port_mutex_lock(w->lock); }
static void unlock(NetWorker *w) { port_mutex_unlock(w->lock); }

/* pf_path_join() truncates silently; a truncated cache path must never reach
 * the Memory Stick, so require the last component to land intact.  The join
 * copies components in order, so a full trailing name also proves the
 * directory part was not cut. */
static int path_join_checked(char *dst, size_t cap, const char *dir,
                             const char *name)
{
    size_t n = pf_path_join(dst, cap, dir, name);
    size_t nlen = strlen(name);
    return n >= nlen && strcmp(dst + n - nlen, name) == 0;
}

/* Lock-free cancellation checks.  The flags are written by the UI thread and
 * polled here while the worker is blocked in a fetch, so every access goes
 * through the atomics (SEQ_CST, which is at least acquire on load). */
static int job_cancelled(NetWorker *w)
{
    return pf_atomic_load(&w->stop) || pf_atomic_load(&w->stream_abort);
}

static int stream_paused(NetWorker *w)
{
    return job_cancelled(w) || pf_atomic_load(&w->cache_seek_req);
}

static void refresh_vpn_stats(NetWorker *w)
{
    WgStats vs;
    uint32_t now = port_now_ms();
    vpn_get_stats(&vs);
    if (w->vpn_sample_ms == 0) {
        w->vpn_sample_ms = now;
        w->vpn_sample_rx = vs.rx_bytes;
        w->vpn_sample_tx = vs.tx_bytes;
    } else if (pf_elapsed_ms_at_least(w->vpn_sample_ms, now, 1000u)) {
        uint32_t dt = (uint32_t)(now - w->vpn_sample_ms);
        uint64_t drx = vs.rx_bytes >= w->vpn_sample_rx
                     ? vs.rx_bytes - w->vpn_sample_rx : 0;
        uint64_t dtx = vs.tx_bytes >= w->vpn_sample_tx
                     ? vs.tx_bytes - w->vpn_sample_tx : 0;
        uint64_t rx_kbps = drx * 8ULL / (dt ? dt : 1);
        uint64_t tx_kbps = dtx * 8ULL / (dt ? dt : 1);
        w->vpn_rx_rate[w->vpn_rate_head] = (uint32_t)PF_MINV(rx_kbps, 0xFFFFFFFFULL);
        w->vpn_tx_rate[w->vpn_rate_head] = (uint32_t)PF_MINV(tx_kbps, 0xFFFFFFFFULL);
        w->vpn_rate_head = (w->vpn_rate_head + 1) % NW_VPN_RATE_SAMPLES;
        if (w->vpn_rate_count < NW_VPN_RATE_SAMPLES) w->vpn_rate_count++;
        w->vpn_sample_ms = now;
        w->vpn_sample_rx = vs.rx_bytes;
        w->vpn_sample_tx = vs.tx_bytes;
    }
    lock(w);
    w->vpn_stats = vs;
    unlock(w);
}

static void post_vpn_test(NetWorker *w, const NwVpnTestEvent *ev)
{
    lock(w);
    w->vpn_test = *ev;
    w->vpn_test_ready = 1;
    unlock(w);
    port_sema_post(w->wake);
}

static void job_vpn_test(NetWorker *w, NetJob *j)
{
    NwVpnTestEvent ev;
    PfHttpResult hr;
    PfResult r;
    char err[160];
    static uint8_t body[4096];
    memset(&ev, 0, sizeof(ev));
    memset(&hr, 0, sizeof(hr));
    ev.req = j->req;
    if (!w->vpn_enabled) {
        snprintf(ev.msg, sizeof(ev.msg), "VPN is off");
        post_vpn_test(w, &ev);
        return;
    }
    if (port_net_state() != PORT_NET_CONNECTED) {
        snprintf(ev.msg, sizeof(ev.msg), "Wi-Fi is not connected");
        post_vpn_test(w, &ev);
        return;
    }
    err[0] = 0;
    memset(body, 0, sizeof(body));
    r = pf_http_request(&w->api.conn, "GET", "/System/Info/Public",
                        NULL, NULL, 0, body, sizeof(body) - 1, &hr, err,
                        sizeof(err));
    ev.ok = r == PF_OK && hr.status == 200;
    ev.status = hr.status;
    if (ev.ok) {
        pf_strlcpy(ev.msg, "Jellyfin answered through the tunnel",
                   sizeof(ev.msg));
    } else {
        if (hr.status)
            snprintf(ev.msg, sizeof(ev.msg), "%s (HTTP %d)",
                     err[0] ? err : "Request failed", hr.status);
        else
            snprintf(ev.msg, sizeof(ev.msg), "%s",
                     err[0] ? err : "Request failed");
    }
    pf_logf("vpn test: ok=%d status=%d %s", ev.ok, ev.status, ev.msg);
    post_vpn_test(w, &ev);
}

static void post_image(NetWorker *w, int req, int slot, int ok, const char *id, int backdrop);

static void post_error(NetWorker *w, int req, int kind, const char *msg)
{
    NwError *e;
    lock(w);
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
    unlock(w);
}

void nw_get_stats(NetWorker *w, NwStats *out)
{
    WgStats live;
    if (!w || !out) return;
    /* vpn_get_stats copies a lock-protected snapshot; it never touches the
     * engine, so the UI can read it while a request is blocked in the worker. */
    vpn_get_stats(&live);
    lock(w);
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
    unlock(w);
}

static void auth_cb(void *ud, ApiCtx *ctx)
{
    NetWorker *w = (NetWorker *)ud;
    NwSessionEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.ok = 1;
    pf_strlcpy(ev.token, ctx->token, sizeof(ev.token));
    pf_strlcpy(ev.user_id, ctx->user_id, sizeof(ev.user_id));
    pf_strlcpy(ev.user, ctx->conn.user, sizeof(ev.user));
    pf_strlcpy(ev.server_name, ctx->server_name, sizeof(ev.server_name));
    pf_strlcpy(ev.server_version, ctx->server_version, sizeof(ev.server_version));
    lock(w);
    w->session = ev;
    w->session_ready = 1;
    unlock(w);
}

static void configure_api(NetWorker *w, const Settings *s, int clear_auth)
{
    api_set_conn(&w->api, &s->conn);
    w->conn = s->conn;
    if (clear_auth) {
        api_clear_auth(&w->api);
    } else {
        pf_strlcpy(w->api.token, s->token, sizeof(w->api.token));
        pf_strlcpy(w->api.user_id, s->user_id, sizeof(w->api.user_id));
    }
    pf_strlcpy(w->api.server_name, s->conn.server_name, sizeof(w->api.server_name));
    pf_strlcpy(w->api.server_version, s->server_version, sizeof(w->api.server_version));
    pf_strlcpy(w->api.device_id, s->device_id, sizeof(w->api.device_id));
    w->buffer_mode = s->video_buffer;
    w->cache_mb = s->video_cache_mb;
    w->api.on_auth = auth_cb;
    w->api.on_auth_ud = w;
    if (!w->api.device_id[0])
        snprintf(w->api.device_id, sizeof(w->api.device_id), "aglantha-%08x",
                 (unsigned)port_random());
}

static void enqueue(NetWorker *w, const NetJob *job)
{
    /* Progress reports are not urgent; start/stop reports and navigation
     * must not wait behind a screenful of poster downloads. */
    int priority = job->kind != NJ_IMAGE && job->kind != NJ_PING;
    lock(w);
    if (w->job_count >= NW_JOB_MAX) {
        unlock(w);
        if (job->kind == NJ_IMAGE) {
            pf_logf("worker: queue full, failing image request %d", job->req);
            post_image(w, job->req, job->slot, 0, job->id, job->backdrop);
        } else if (job->kind == NJ_PING) {
            /* Keepalives are disposable. */
        } else if (job->kind == NJ_BROWSE) {
            /* Memory-mode toggles are best effort; the next one retries. */
        } else {
            pf_logf("worker: queue full, dropping job %d", job->kind);
            post_error(w, job->req, job->kind, "Network queue full");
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
    unlock(w);
    port_sema_post(w->wake);
}

static int take_pending_subtitle(NetWorker *w, NetJob *out)
{
    int i, kept = 0, found = 0;
    lock(w);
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
    unlock(w);
    return found;
}

void nw_set_config(NetWorker *w, const Settings *s, int clear_auth)
{
    if (!w || !s) return;
    lock(w);
    w->pending_config = *s;
    w->pending_clear_auth = w->config_pending
        ? w->pending_clear_auth || clear_auth : clear_auth;
    w->config_pending = 1;
    unlock(w);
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
    enqueue(w, &j);
}

void nw_request_home(NetWorker *w, int req, unsigned flags)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_HOME, req);
    j.flags = (int)flags;
    enqueue(w, &j);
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
    enqueue(w, &j);
}

void nw_request_detail(NetWorker *w, int req, const char *item_id)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_DETAIL, req);
    pf_strlcpy(j.id, item_id ? item_id : "", sizeof(j.id));
    enqueue(w, &j);
}

void nw_request_play_next(NetWorker *w, int req, const char *item_id, int item_type)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_PLAY_NEXT, req);
    pf_strlcpy(j.id, item_id ? item_id : "", sizeof(j.id));
    j.item_type = item_type;
    enqueue(w, &j);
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
    enqueue(w, &j);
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
    enqueue(w, &j);
}

void nw_request_stream(NetWorker *w, int req, const char *url,
                       long long start_ticks)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_STREAM, req);
    pf_strlcpy(j.url, url ? url : "", sizeof(j.url));
    j.ticks = start_ticks;
    enqueue(w, &j);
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
    enqueue(w, &j);
}

void nw_request_mark(NetWorker *w, int req, const char *item_id, int favorite, int value)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, favorite ? NJ_MARK_FAV : NJ_MARK_PLAYED, req);
    pf_strlcpy(j.id, item_id ? item_id : "", sizeof(j.id));
    j.value = value;
    enqueue(w, &j);
}

void nw_request_report(NetWorker *w, const PfPlaybackReport *report)
{
    if (!w || !report) return;
    lock(w);
    if (report->kind == 2 &&
        (int32_t)(report->seq - w->report_last_seq) > 0) {
        /* Stop is a barrier: progress queued before it must not arrive after
         * it and re-create the server's Now Playing session. */
        w->report_last_seq = report->seq;
    }
    if (w->report_count >= NW_REPORT_EVENTS) {
        if (report->kind != 2) {
            unlock(w);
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
    unlock(w);
    port_sema_post(w->wake);
}

void nw_request_ping(NetWorker *w)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_PING, 0);
    enqueue(w, &j);
}

int nw_cache_range(NetWorker *w, long long *start_ticks, long long *end_ticks)
{
    int ok;
    if (!w) return 0;
    lock(w);
    ok = w->cache_active && w->cache_end_ticks > w->cache_start_ticks;
    if (ok) {
        if (start_ticks) *start_ticks = w->cache_start_ticks;
        if (end_ticks) *end_ticks = w->cache_end_ticks;
    }
    unlock(w);
    return ok;
}

int nw_ram_buffer_ms(NetWorker *w)
{
    int ms = 0;
    if (!w) return 0;
    lock(w);
    if (w->psmf) {
        PfVideoStream *s = (PfVideoStream *)w->psmf;
        if (s->magic == PF_VSTREAM_MAGIC)
            ms = (int)pf_vstream_buffered_ms(s);
    }
    unlock(w);
    return ms;
}

int nw_cache_usage(NetWorker *w, uint32_t *used, uint32_t *cap)
{
    int ok;
    if (!w) return 0;
    lock(w);
    ok = w->cache_active && w->cache_store.cap_bytes > 0;
    if (ok) {
        if (used) *used = w->cache_used_bytes;
        if (cap) *cap = w->cache_store.cap_bytes;
    }
    unlock(w);
    return ok;
}

int nw_buffer_range(NetWorker *w, long long *start_ticks, long long *end_ticks)
{
    int ok = 0;
    long long start = 0, end = 0;
    if (!w) return 0;
    lock(w);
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
    unlock(w);
    if (ok) {
        if (start_ticks) *start_ticks = start;
        if (end_ticks) *end_ticks = end;
    }
    return ok;
}

void nw_request_cache_seek(NetWorker *w, int req, long long ticks)
{
    if (!w) return;
    lock(w);
    w->cache_seek_req_id = req;
    w->cache_seek_ticks = ticks;
    /* Release (SEQ_CST) so the id/ticks above are visible to a worker that
     * acquire-loads the flag.  The worker still reads the pair under lock. */
    pf_atomic_store(&w->cache_seek_req, 1);
    unlock(w);
    port_sema_post(w->wake);
}

void nw_wait_reports(NetWorker *w, int timeout_ms)
{
    uint32_t start;
    if (!w) return;
    start = port_now_ms();
    for (;;) {
        int pending;
        lock(w);
        pending = w->report_count;
        unlock(w);
        if (pending <= 0) return;
        if (pf_elapsed_ms_at_least(start, port_now_ms(), (uint32_t)timeout_ms))
            return;
        port_sleep_ms(10);
    }
}

void nw_request_clear_cache(NetWorker *w)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_CLEAR_CACHE, 0);
    enqueue(w, &j);
}

void nw_request_vpn(NetWorker *w)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_VPN, 0);
    enqueue(w, &j);
}

void nw_request_vpn_test(NetWorker *w, int req)
{
    NetJob j;
    if (!w) return;
    fill_base_job(&j, NJ_VPN_TEST, req);
    enqueue(w, &j);
}

int nw_take_vpn_test(NetWorker *w, NwVpnTestEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    lock(w);
    if (w->vpn_test_ready) {
        *out = w->vpn_test;
        w->vpn_test_ready = 0;
        got = 1;
    }
    unlock(w);
    return got;
}

void nw_request_vpn_retry(NetWorker *w)
{
    NetJob j;
    if (!w) return;
    lock(w);
    w->vpn_retry = 1;
    unlock(w);
    fill_base_job(&j, NJ_VPN, 0);
    enqueue(w, &j);
}

void nw_flush(NetWorker *w)
{
    (void)w;
    /* The worker flushes the pack itself when idle and on shutdown. */
    pf_log_flush();
}

static void post_image(NetWorker *w, int req, int slot, int ok, const char *id, int backdrop)
{
    NwImageEvent *e;
    (void)backdrop;
    lock(w);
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
    unlock(w);
}

/* The worker's poster/backdrop scratch buffers are only needed while the
 * user is browsing.  The player frees them and the next image job allocates
 * them again, which keeps ~750 KB free during video playback. */
static int image_buffers_alloc(NetWorker *w)
{
    if (!w->img565)
        w->img565 = (uint16_t *)pf_mem_alloc(sizeof(uint16_t) *
                                             NW_BACKDROP_W * NW_BACKDROP_H);
    if (!w->imgbuf)
        w->imgbuf = (uint8_t *)pf_mem_alloc_aligned(NW_IMG_BUF_CAP, 64);
    if (!w->img565 || !w->imgbuf) {
        pf_mem_free(w->img565);
        pf_mem_free_aligned(w->imgbuf);
        w->img565 = NULL;
        w->imgbuf = NULL;
        return 0;
    }
    return 1;
}

static void image_buffers_free(NetWorker *w)
{
    pf_mem_free(w->img565);
    pf_mem_free_aligned(w->imgbuf);
    w->img565 = NULL;
    w->imgbuf = NULL;
}

static int image_jobs_pending(NetWorker *w)
{
    int i, pending = 0;
    lock(w);
    for (i = 0; i < w->job_count; i++) {
        const NetJob *j = &w->jobs[(w->job_head + i) % NW_JOB_MAX];
        if (j->kind == NJ_IMAGE) { pending = 1; break; }
    }
    unlock(w);
    return pending;
}

static void job_browse(NetWorker *w)
{
    if (pf_atomic_load(&w->browse_paused)) {
        /* Image jobs already queued will free the buffers when they finish;
         * freeing now would leave them with dangling pointers. */
        if (!image_jobs_pending(w)) {
            image_buffers_free(w);
            pf_logf("worker: browse buffers released");
        }
    } else {
        image_buffers_alloc(w);
        pf_logf("worker: browse buffers ready");
    }
}

void nw_set_browse(NetWorker *w, int browsing)
{
    NetJob j;
    if (!w) return;
    pf_atomic_store(&w->browse_paused, browsing ? 0 : 1);
    memset(&j, 0, sizeof(j));
    j.kind = NJ_BROWSE;
    enqueue(w, &j);
}

static void post_mark(NetWorker *w, int req, const char *id, int favorite, int value,
                      int ok, const char *err)
{
    NwMarkEvent *e;
    lock(w);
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
    unlock(w);
}

static void job_auth(NetWorker *w, NetJob *j)
{
    char err[API_ERR_MAX] = "";
    PfResult r;
    lock(w);
    w->api.on_auth = auth_cb;
    w->api.on_auth_ud = w;
    unlock(w);
    r = api_authenticate(&w->api, err, sizeof(err));
    if (r != PF_OK) {
        pf_logf("auth failed: %s", err);
        post_error(w, j->req, NJ_AUTH, err[0] ? err : pf_result_str(r));
    } else {
        lock(w);
        w->conn = w->api.conn;
        unlock(w);
        pf_logf("auth ok");
    }
}

static void job_home(NetWorker *w, NetJob *j)
{
    HomeData tmp;
    char err[API_ERR_MAX] = "";
    PfResult r = api_home(&w->api, &tmp, (unsigned)j->flags, err, sizeof(err));
    if (r != PF_OK) {
        pf_logf("home failed: %s", err);
        post_error(w, j->req, NJ_HOME, err);
        return;
    }
    lock(w);
    w->home = tmp;
    w->home_req = j->req;
    w->home_ready = 1;
    unlock(w);
    pf_logf("home: %d libraries, %d resume, %d nextup, %d latest",
            tmp.library_count, tmp.resume_count, tmp.nextup_count, tmp.latest_count);
}

static void job_list(NetWorker *w, NetJob *j)
{
    ListData tmp;
    char err[API_ERR_MAX] = "";
    PfResult r = api_list(&w->api, j->parent, j->recursive, j->include,
                          j->search, j->start, j->limit, j->sort, j->filter,
                          &tmp, err, sizeof(err));
    if (r != PF_OK) {
        pf_logf("list failed: %s", err);
        post_error(w, j->req, NJ_LIST, err);
        return;
    }
    lock(w);
    w->list = tmp;
    w->list_req = j->req;
    w->list_ready = 1;
    unlock(w);
    pf_logf("list: %d items (%d total)", tmp.count, tmp.total);
}

static void job_detail(NetWorker *w, NetJob *j)
{
    ItemDetail tmp;
    char err[API_ERR_MAX] = "";
    PfResult r;
    pf_logf("detail: fetch %s", j->id);
    pf_log_flush();
    r = api_detail(&w->api, j->id, &tmp, err, sizeof(err));
    if (r != PF_OK) {
        pf_logf("detail failed: %s", err);
        post_error(w, j->req, NJ_DETAIL, err);
        return;
    }
    lock(w);
    w->detail = tmp;
    w->detail_req = j->req;
    w->detail_ready = 1;
    unlock(w);
}

static void job_play_next(NetWorker *w, NetJob *j)
{
    Item tmp;
    char err[API_ERR_MAX] = "";
    PfResult r = api_play_next(&w->api, j->id, j->item_type, &tmp, err, sizeof(err));
    if (r != PF_OK && r != PF_E_NOTFOUND) {
        pf_logf("play next failed: %s", err);
        post_error(w, j->req, NJ_PLAY_NEXT, err);
        return;
    }
    lock(w);
    memset(&w->play_next, 0, sizeof(w->play_next));
    w->play_next.req = j->req;
    w->play_next.ok = r == PF_OK;
    if (r == PF_OK) w->play_next.item = tmp;
    w->play_next_ready = 1;
    unlock(w);
    if (r == PF_OK) pf_logf("play next: %s", tmp.name);
    else pf_logf("play next: nothing to play");
}

static void job_playback(NetWorker *w, NetJob *j)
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
    lock(w);
    memset(&w->playback, 0, sizeof(w->playback));
    w->playback.req = j->req;
    w->playback.ok = r == PF_OK;
    if (r == PF_OK) w->playback.src = src;
    else pf_strlcpy(w->playback.err, err, sizeof(w->playback.err));
    w->playback_ready = 1;
    unlock(w);
    if (r == PF_OK)
        pf_logf("playback: ready %s", src.direct ? "direct" : "transcode");
    else
        pf_logf("playback: failed: %s", err);
}

static void post_subtitle(NetWorker *w, int req, int ok, const char *data,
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

    lock(w);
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
    unlock(w);
}

static void job_subtitle(NetWorker *w, NetJob *j)
{
    char api_path[800], path[1000], err[API_ERR_MAX] = "";
    const char *media;
    size_t len = 0;
    PfResult r;

    if (!w->subtext) {
        w->subtext = (char *)pf_mem_alloc(NW_SUBTEXT_CAP);
        if (!w->subtext) {
            post_subtitle(w, j->req, 0, NULL, 0, "No memory for subtitles");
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
        post_subtitle(w, j->req, 0, NULL, 0,
                      err[0] ? err : "Subtitle track is not available");
        return;
    }
    w->subtext[len] = 0;
    pf_logf("subtitles: track %d fetched %u bytes", j->sub_index,
            (unsigned)len);
    post_subtitle(w, j->req, 1, w->subtext, len, NULL);
}

static void stream_stage(NetWorker *w, int stage, int ms, const char *err)
{
    lock(w);
    w->stream_stage = stage;
    w->stream_ms = ms;
    w->stream_target = NW_STREAM_TARGET_MS;
    if (err) pf_strlcpy(w->stream_err, err, sizeof(w->stream_err));
    else w->stream_err[0] = 0;
    unlock(w);
}

static void stream_fail(NetWorker *w, int req, const char *err)
{
    lock(w);
    memset(&w->video, 0, sizeof(w->video));
    w->video.req = req;
    w->video.ok = 0;
    pf_strlcpy(w->video.err, err && err[0] ? err : "Playback failed",
               sizeof(w->video.err));
    w->video_ready = 1;
    unlock(w);
    stream_stage(w, -1, 0, w->video.err);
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

static int stream_error_is_transient(PfResult r)
{
    return r == PF_E_NET || r == PF_E_TIMEOUT || r == PF_E_BUSY;
}

/* Fetches one segment while riding out Wi-Fi and VPN outages.  The ring keeps
 * playing what is already buffered; if it drains the decoder simply waits
 * here.  Returns PF_E_CANCEL when the user left, PF_E_NOTFOUND so the caller
 * can refresh the playlist, or a real error when recovery is impossible. */
/* Fetches a bounded window, riding out Wi-Fi/VPN outages.  A playlist refill
 * can take a few seconds for a long film, so it needs the same protection as
 * a segment fetch. */
static PfResult stream_fetch_window(NetWorker *w, const char *url,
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

        if (job_cancelled(w)) return PF_E_CANCEL;
        if (deadline_ms && pf_deadline_reached(began, port_now_ms(), deadline_ms))
            return PF_E_TIMEOUT;
        ns = port_net_state();
        if (vpn_started() && ns == PORT_NET_CONNECTED)
            vpn_maintenance();
        if (ns != PORT_NET_CONNECTED) {
            if (!announced) {
                pf_logf("stream: playlist paused, Wi-Fi %s",
                        ns == PORT_NET_CONNECTING ? "reconnecting" : "is down");
                announced = 1;
            }
            stream_stage(w, 0, 0, "Waiting for Wi-Fi");
        } else {
            /* A retry must not append to a partially read window. */
            pf_hls_window_init(win, arena, cap, skip_index, skip_ms);
            r = api_fetch_playlist_window(&w->api, url, win, err, errcap);
            if (r == PF_OK || r == PF_E_NOTFOUND) {
                if (r == PF_OK && announced)
                    pf_logf("stream: playlist fetch resumed");
                return r;
            }
            if (!stream_error_is_transient(r)) return r;
            if (!announced) {
                pf_logf("stream: playlist paused: %s",
                        err[0] ? err : pf_result_str(r));
                announced = 1;
            }
            stream_stage(w, 0, 0,
                         w->vpn_enabled && !vpn_up() ? "Reconnecting VPN"
                                                     : "Waiting for network");
        }
        port_wait_hook();
        port_sleep_ms(NW_SEGMENT_RETRY_MS);
    }
}

static PfResult stream_fetch_segment(NetWorker *w, PfVideoStream *stream,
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

        if (job_cancelled(w)) return PF_E_CANCEL;
        if (deadline_ms && pf_deadline_reached(began, port_now_ms(), deadline_ms))
            return PF_E_TIMEOUT;
        ns = port_net_state();
        /* Keep WireGuard's own retries alive while we wait; this job owns the
         * worker thread, so the main worker loop cannot tick it. */
        if (vpn_started() && ns == PORT_NET_CONNECTED)
            vpn_maintenance();
        if (ns != PORT_NET_CONNECTED) {
            if (!announced) {
                pf_logf("stream: paused, Wi-Fi %s",
                        ns == PORT_NET_CONNECTING ? "reconnecting" : "is down");
                announced = 1;
            }
            stream_stage(w, 0, buffered, "Waiting for Wi-Fi");
        } else {
            r = api_fetch_path(&w->api, url, w->seg, NW_SEG_CAP, len, err,
                               errcap);
            if (r == PF_OK) {
                if (announced) {
                    pf_logf("stream: segment fetch resumed");
                    pf_log_flush();
                }
                return r;
            }
            if (!stream_error_is_transient(r)) return r;
            if (!announced) {
                pf_logf("stream: paused: %s", err[0] ? err : pf_result_str(r));
                announced = 1;
            }
            /* A VPN drop keeps Wi-Fi connected; retrying the fetch performs a
             * fresh WireGuard handshake inside vpn_tcp_connect(). */
            stream_stage(w, 0, buffered,
                         w->vpn_enabled && !vpn_up() ? "Reconnecting VPN"
                                                     : "Waiting for network");
        }
        port_wait_hook();
        port_sleep_ms(NW_SEGMENT_RETRY_MS);
    }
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
    lock(w);
    w->cache_active = active;
    w->cache_used_bytes = active ? c->bytes_ahead : 0;
    if (active) {
        w->cache_start_ticks = start;
        w->cache_end_ticks = end;
    }
    unlock(w);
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
    NetWorker *w;
    if (!c || !c->cache || !c->stream) return 0;
    w = c->w;
    if (!w->fseg) return 0;
    if (*c->read_idx >= c->cache->count) return 0;
    if (pf_vstream_buffered_ms(c->stream) >= NW_STREAM_TARGET_MS) return 0;
    if (!pf_cache_read(c->cache, *c->read_idx, w->fseg, NW_SEG_CAP, &len)) {
        static uint32_t last_fail;
        uint32_t now = port_now_ms();
        if (!last_fail || pf_elapsed_ms_at_least(last_fail, now, 2000)) {
            last_fail = now;
            pf_logf("cache: read failed at segment %d", *c->read_idx);
        }
        return 0;
    }
    if (pf_vstream_room(c->stream) < len + 65536u) return 0;
    if (c->astream &&
        (pf_astream_buffered_ms(c->astream) >= NW_STREAM_TARGET_MS ||
         pf_astream_room(c->astream) < 192u * 1024u))
        return 0;
    append_segment(w, c->stream, c->astream, c->video_id, c->audio_id,
                   w->fseg, len);
    if (pf_atomic_load(&w->cache_seek_req)) return 0;
    if (!*c->started && c->stream->write_samples > 0) {
        lock(w);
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
        unlock(w);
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
    for (i = 0; i < 4 && stream_feed_one(c); i++)
        ;
}

static void job_stream(NetWorker *w, NetJob *j)
{
    char err[API_ERR_MAX] = "";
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
    int deep = 0, read_idx = 0, playlist_done = 0, cache_write_failed = 0;
    StreamFeedCtx feedctx;
    long long pending_ticks = 0;
    int pending_seek_ms = 0, pending_req = 0;

    memset(&video, 0, sizeof(video));
    memset(&audio, 0, sizeof(audio));
    pf_strlcpy(base, j->url, sizeof(base));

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
    if (!w->psmf) {
        uint32_t freemem = 0, maxblock = 0;
        size_t cap = NW_VIDEO_CAP_MAX;
        port_memory_info(&freemem, &maxblock);
        if (freemem < 13u * 1024u * 1024u)
            cap = NW_VIDEO_CAP_MIN;
        else if (freemem < 20u * 1024u * 1024u)
            cap = NW_VIDEO_CAP_MID;
        w->psmf = (uint8_t *)port_mem_alloc_large(cap);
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
        stream_fail(w, j->req, "out of memory for the video buffer");
        return;
    }
    pf_atomic_store(&w->stream_abort, 0);

    stream_stage(w, 0, 0, "");
    ret = api_fetch_path_prefix(&w->api, base, w->text, NW_TEXT_CAP - 1, &len,
                                &truncated, err, sizeof(err));
    if (ret != PF_OK) {
        pf_logf("stream: playlist %s failed: %s", base, err);
        stream_fail(w, j->req, err);
        return;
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
    ret = stream_fetch_window(w, base, &win, (char *)w->plist,
                              w->plist_cap, -1,
                              want_ms > 0 ? (int)want_ms : -1, 0, err,
                              sizeof(err));
    if (ret == PF_E_CANCEL) return;
    if (ret != PF_OK) {
        pf_logf("stream: playlist %s failed: %s", base, err);
        stream_fail(w, j->req, err);
        return;
    }
    pf_logf("stream: window %d segments at %d%s", win.count, win.first_index,
            win.end ? " (endlist)" : "");
    if (!win.init_uri[0]) {
        stream_fail(w, j->req, "the playlist has no init segment");
        return;
    }
    if (win.count <= 0) {
        stream_fail(w, j->req, "the playlist has no media segments");
        return;
    }

    playlist_start = win.first_index;
    stream_start_ticks = (long long)win.start_ms * 10000LL;
    stream_seek_ms = want_ms > win.start_ms ? (int)(want_ms - win.start_ms) : 0;
    lock(w);
    w->stream_start_ticks = stream_start_ticks;
    unlock(w);
    if (want_ms > 0)
        pf_logf("stream: resume at segment %d (%d ms, +%d ms)",
                playlist_start, win.start_ms, stream_seek_ms);

    pf_hls_resolve(base, win.init_uri, next, sizeof(next));
    ret = stream_fetch_segment(w, NULL, next, &len, 0, err, sizeof(err));
    if (ret != PF_OK) { stream_fail(w, j->req, err); return; }
    if (pf_mp4_parse_init(w->seg, len, &video, &audio) != PF_OK ||
        video.track_id == 0) {
        stream_fail(w, j->req, "the init segment has no H.264 video track");
        return;
    }
    pf_logf("stream: %dx%d, timescale %d, SPS profile %d level %d", video.width,
            video.height, video.timescale,
            video.sps_len > 1 ? video.sps[1] : -1,
            video.sps_len > 3 ? video.sps[3] : -1);

    stream = pf_vstream_init(w->psmf, w->psmf_cap, &video);
    if (!stream || stream->sps_len <= 0 || stream->pps_len <= 0) {
        stream_fail(w, j->req, "the video track has no parameter sets");
        return;
    }
    if (audio.track_id && audio.asc_len > 0 && w->abuf)
        astream = pf_astream_init(w->abuf, w->abuf_cap, &audio);

    if (w->buffer_mode == PF_BUFFER_SD && w->cache_mb > 0) {
        uint32_t cap_mb = (uint32_t)PF_CLAMP(w->cache_mb, 64, 2048);
        uint32_t cap = cap_mb * 1024u * 1024u;
        int path_ok = path_join_checked(cache_path, sizeof(cache_path),
                                        port_cache_dir(), "playback.pak");
        if (path_ok && pf_cache_open(&w->cache_store, cache_path, cap, w->seg,
                                     len)) {
            cache = &w->cache_store;
            lock(w);
            w->cache_active = 1;
            w->cache_base_ticks = stream_start_ticks;
            w->cache_start_ticks = stream_start_ticks;
            w->cache_end_ticks = stream_start_ticks;
            pf_atomic_store(&w->cache_seek_req, 0);
            unlock(w);
            pf_logf("cache: %u MB at %s", (unsigned)cap_mb, cache_path);
        } else if (!path_ok) {
            lock(w);
            w->cache_active = 0;
            pf_atomic_store(&w->cache_seek_req, 0);
            unlock(w);
            pf_logf("cache: cache path is too long; using RAM only");
        } else {
            pf_logf("cache: cannot open %s; using RAM only", cache_path);
        }
    } else {
        lock(w);
        w->cache_active = 0;
        pf_atomic_store(&w->cache_seek_req, 0);
        unlock(w);
    }

    deep = cache != NULL;
    pending_ticks = stream_start_ticks;
    pending_seek_ms = stream_seek_ms;
    pending_req = j->req;
    if (deep) {
        pf_http_set_timeout(2000);
        if (!w->fseg)
            w->fseg = (uint8_t *)pf_mem_alloc_aligned(NW_SEG_CAP, 64);
        if (!w->fseg) {
            pf_logf("stream: no memory for the feed buffer; using RAM");
            pf_cache_close(cache, 1);
            cache = NULL;
            deep = 0;
            pf_http_set_timeout(0);
            lock(w);
            w->cache_active = 0;
            unlock(w);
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
        if (job_cancelled(w)) break;
        {
            NetJob subjob;
            if (take_pending_subtitle(w, &subjob)) {
                job_subtitle(w, &subjob);
                lock(w);
                w->jobs_done++;
                unlock(w);
            }
        }
        drain_reports(w);

        if (pf_atomic_load(&w->cache_seek_req)) {
            lock(w);
            if (pf_atomic_load(&w->cache_seek_req)) {
                seek_ticks = w->cache_seek_ticks;
                seek_req_id = w->cache_seek_req_id;
                pf_atomic_store(&w->cache_seek_req, 0);
                want_seek = 1;
            }
            unlock(w);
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
                    lock(w);
                    w->stream_start_ticks = pending_ticks;
                    unlock(w);
                    stream_stage(w, 0, 0, "");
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
                lock(w);
                w->cache_active = 0;
                pf_atomic_store(&w->cache_seek_req, 0);
                unlock(w);
                continue;
            }
            if (buffered > NW_STREAM_TARGET_MS) buffered = NW_STREAM_TARGET_MS;
            stream_stage(w, 1, buffered, "");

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
                            ret = stream_fetch_window(w, base, &win,
                                                      (char *)w->plist,
                                                      w->plist_cap, skip, -1,
                                                      1500, err, sizeof(err));
                            if (ret == PF_E_TIMEOUT) {
                                drain_reports(w);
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
                        ret = stream_fetch_segment(w, stream, next, &len,
                                                   1500, err, sizeof(err));
                        if (ret == PF_E_TIMEOUT) {
                            drain_reports(w);
                            port_sleep_ms(20);
                            continue;
                        }
                        if (ret == PF_E_NOTFOUND && refreshes < 3) {
                            int skip = win.first_index + win_pos;
                            refreshes++;
                            ret = stream_fetch_window(w, base, &win,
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
            drain_reports(w);
            port_sleep_ms(20);
            continue;
        }

        /* RAM mode: fill at most NW_STREAM_TARGET_MS ahead of the decoder. */
        buffered = (int)pf_vstream_buffered_ms(stream);
        if (buffered >= NW_STREAM_TARGET_MS) {
            drain_reports(w);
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
            ret = stream_fetch_window(w, base, &win, (char *)w->plist,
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
        ret = stream_fetch_segment(w, stream, next, &len, 0, err, sizeof(err));
        if (ret == PF_E_NOTFOUND && refreshes < 3) {
            int skip = win.first_index + win_pos;
            refreshes++;
            ret = stream_fetch_window(w, base, &win, (char *)w->plist,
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
        stream_ms += win.ms[win_pos] ? win.ms[win_pos] : 3000;
        append_segment(w, stream, astream, video.track_id, audio.track_id,
                       w->seg, len);
        seg++;
        win_pos++;

        if (!started && stream->write_samples > 0) {
            lock(w);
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
            unlock(w);
            started = 1;
            pf_logf("stream: started after %d ms, %d samples",
                    (int)pf_vstream_buffered_ms(stream),
                    (int)stream->write_samples);
            pf_log_flush();
        }
        buffered = (int)pf_vstream_buffered_ms(stream);
        if (buffered > NW_STREAM_TARGET_MS) buffered = NW_STREAM_TARGET_MS;
        stream_stage(w, 1, buffered, "");
        pf_log_flush();
    }

    port_set_wait_hook(NULL, NULL);
    pf_http_set_timeout(0);
    if (cache) {
        pf_cache_close(cache, 1);
        cache = NULL;
        lock(w);
        w->cache_active = 0;
        pf_atomic_store(&w->cache_seek_req, 0);
        unlock(w);
    }
    if (job_cancelled(w)) {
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
        stream_fail(w, j->req,
                    interrupted && stream_err[0] ? stream_err
                                                 : "no video samples could be fetched");
        return;
    }
    if (interrupted) {
        stream_fail(w, j->req,
                    stream_err[0] ? stream_err : "playback interrupted");
        return;
    }
    stream_stage(w, 2, (int)pf_vstream_buffered_ms(stream), "");
    pf_logf("stream: end, %u samples, %u ms buffered",
            (unsigned)stream->write_samples,
            (unsigned)pf_vstream_buffered_ms(stream));
}

static void blit_bank(uint16_t *bank, int bank_w, int bank_h, const uint16_t *src,
                      int w, int h)
{
    int y, x;
    for (y = 0; y < h && y < bank_h; y++) {
        for (x = 0; x < w && x < bank_w; x++) bank[y * bank_w + x] = src[y * w + x];
        for (; x < bank_w; x++) bank[y * bank_w + x] = 0;
    }
    for (; y < bank_h; y++)
        for (x = 0; x < bank_w; x++) bank[y * bank_w + x] = 0;
}

static void job_image(NetWorker *w, NetJob *j)
{
    char key[PF_CACHE_KEY_MAX];
    int backdrop = j->backdrop;
    int wpx = backdrop ? NW_BACKDROP_W : NW_POSTER_W;
    int hpx = backdrop ? NW_BACKDROP_H : NW_POSTER_H;
    char err[API_ERR_MAX] = "";
    int ok = 0;

    if (!j->id[0]) {
        post_image(w, j->req, j->slot, 0, j->id, backdrop);
        return;
    }
    if (!image_buffers_alloc(w)) {
        post_image(w, j->req, j->slot, 0, j->id, backdrop);
        return;
    }
    /* The server returns 128x192 posters / 480x256 backdrops; the pack stores
     * the decoded 16-bit image at exactly that size. */
    poster_cache_key(key, sizeof(key), j->id, j->tag, backdrop);

    if (w->cache && poster_cache_get(w->cache, key, w->img565, wpx, hpx)) {
        ok = 1;
    } else {
        uint8_t *buf = w->imgbuf;
        size_t len = 0;
        PfResult r;
        PfResult dr = PF_E_UNSUPPORTED;
        pf_logf("image %s: fetch %s", j->id, backdrop ? "backdrop" : "poster");
        pf_log_flush();
        r = api_fetch_image(&w->api, j->id, backdrop, j->tag, buf,
                            NW_IMG_BUF_CAP, &len, err, sizeof(err));
        pf_logf("image %s: fetch rc %d, %u bytes", j->id, (int)r,
                (unsigned)len);
        pf_log_flush();
        if (r == PF_E_NOTFOUND) {
            pf_logf("image %s: not found", j->id);
        } else if (r == PF_OK && len > 0) {
            const uint8_t *rgba = NULL;
            int iw = 0, ih = 0;
            pf_logf("image %s: decode %u bytes", j->id, (unsigned)len);
            pf_log_flush();
            dr = port_jpeg_decode(buf, len, &rgba, &iw, &ih);
            pf_logf("image %s: decode rc %d %dx%d", j->id, (int)dr, iw, ih);
            pf_log_flush();
            if (dr == PF_OK && rgba) {
                pf_image_scale_565(rgba, iw, ih, w->img565, wpx, hpx, backdrop, 0x0000);
                ok = 1;
                if (w->cache) {
                    poster_cache_put(w->cache, key, w->img565, wpx, hpx);
                    w->last_put_ms = port_now_ms();
                    /* Persist the index with the payload instead of relying on
                     * the idle timer; a crash or forced exit must not turn
                     * every cached thumbnail into a redownload. */
                    poster_cache_flush(w->cache);
                    w->last_flush_ms = w->last_put_ms;
                }
            } else {
                pf_logf("image %s: JPEG decode failed (%d bytes, %d)", j->id,
                        (int)len, (int)dr);
            }
        } else {
            pf_logf("image %s: %s", j->id, err[0] ? err : pf_result_str(r));
        }
    }

    if (ok) {
        if (backdrop)
            blit_bank(w->backdrop_bank, NW_BACKDROP_TEX_W, NW_BACKDROP_H, w->img565,
                      wpx, hpx);
        else if (j->slot >= 0 && j->slot < NW_POSTER_SLOTS)
            blit_bank(w->poster_bank + j->slot * NW_POSTER_W * NW_POSTER_TEX_H,
                      NW_POSTER_W, NW_POSTER_TEX_H, w->img565, wpx, hpx);
    }
    post_image(w, j->req, j->slot, ok, j->id, backdrop);
    if (pf_atomic_load(&w->browse_paused)) image_buffers_free(w);
}

static void job_mark(NetWorker *w, NetJob *j)
{
    MarkResult mr;
    char err[API_ERR_MAX] = "";
    int favorite = j->kind == NJ_MARK_FAV;
    PfResult r = favorite
        ? api_set_favorite(&w->api, j->id, j->value, &mr, err, sizeof(err))
        : api_set_played(&w->api, j->id, j->value, &mr, err, sizeof(err));
    if (r != PF_OK) {
        pf_logf("mark failed: %s", err);
        post_mark(w, j->req, j->id, favorite, j->value, 0, err);
        return;
    }
    post_mark(w, j->req, j->id, favorite, j->value, 1, NULL);
}

static void job_ping(NetWorker *w)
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

static void drain_reports(NetWorker *w)
{
    for (;;) {
        PfPlaybackReport r;
        char err[API_ERR_MAX] = "";
        PfResult res;
        int have = 0;
        lock(w);
        if (w->report_count > 0) {
            r = w->reports[w->report_head];
            have = 1;
        }
        unlock(w);
        if (!have) return;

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
                res = api_report_playback(&w->api, &r, err, sizeof(err));
                if (res != PF_OK)
                    pf_logf("report: failed: %s",
                            err[0] ? err : "request failed");
            }
        }

        lock(w);
        if (w->report_count > 0 &&
            w->reports[w->report_head].seq == r.seq) {
            w->report_head = (w->report_head + 1) % NW_REPORT_EVENTS;
            w->report_count--;
        }
        if ((int32_t)(r.seq - w->report_last_seq) > 0)
            w->report_last_seq = r.seq;
        unlock(w);
    }
}

static int worker_vpn_sync(NetWorker *w, char *err, size_t errcap)
{
    if (!w->vpn_enabled) {
        if (vpn_started()) vpn_stop();
        w->vpn_active = 0;
        w->vpn_retry = 0;
        w->vpn_last_path[0] = 0;
        w->vpn_state[0] = 0;
        w->vpn_error[0] = 0;
        w->vpn_sample_ms = 0;
        w->vpn_rate_head = w->vpn_rate_count = 0;
        memset(w->vpn_rx_rate, 0, sizeof(w->vpn_rx_rate));
        memset(w->vpn_tx_rate, 0, sizeof(w->vpn_tx_rate));
        pf_net_use_vpn(0);
        return 0;
    }
    if (w->vpn_retry) {
        if (vpn_started()) vpn_stop();
        w->vpn_active = 0;
        w->vpn_last_path[0] = 0;
        w->vpn_retry = 0;
    }
    if (vpn_started() && w->vpn_active &&
        !strcmp(w->vpn_last_path, w->vpn_config_path)) {
        pf_net_use_vpn(1);
        return 0;
    }
    if (vpn_started()) vpn_stop();
    w->vpn_active = 0;
    if (vpn_start(w->vpn_config_path, err, errcap) != PF_OK) {
        pf_strlcpy(w->vpn_error, err[0] ? err : "VPN failed to start", sizeof(w->vpn_error));
        pf_strlcpy(w->vpn_state, "error", sizeof(w->vpn_state));
        /* Fail closed: never silently fall back to LAN when VPN is enabled. */
        pf_net_use_vpn(1);
        return -1;
    }
    w->vpn_active = 1;
    w->vpn_error[0] = 0;
    pf_strlcpy(w->vpn_last_path, w->vpn_config_path, sizeof(w->vpn_last_path));
    pf_strlcpy(w->vpn_state, vpn_state(), sizeof(w->vpn_state));
    pf_net_use_vpn(1);
    return 0;
}

static void process(NetWorker *w, NetJob *j)
{
    if (j->kind != NJ_CLEAR_CACHE) {
        char verr[160] = "";
        if (worker_vpn_sync(w, verr, sizeof(verr)) != 0) {
            post_error(w, j->req, j->kind, verr);
            return;
        }
    }
    if (j->kind == NJ_VPN) {
        /* Sync only; status is read by the UI. */
        lock(w);
        if (w->vpn_enabled) {
            pf_strlcpy(w->vpn_state, vpn_state(), sizeof(w->vpn_state));
            pf_strlcpy(w->vpn_error, vpn_error(), sizeof(w->vpn_error));
        }
        w->jobs_done++;
        unlock(w);
        return;
    }
    if (j->kind != NJ_CLEAR_CACHE && j->kind != NJ_IMAGE &&
        j->kind != NJ_REPORT && j->kind != NJ_PING) {
        PfResult nr = port_net_ensure(30000);
        if (nr != PF_OK) {
            const char *msg = nr == PF_E_TIMEOUT
                ? "Wi-Fi connection timed out"
                : "Wi-Fi is not connected. Check the PSP network settings.";
            post_error(w, j->req, j->kind, msg);
            return;
        }
    }
    switch (j->kind) {
    case NJ_AUTH: job_auth(w, j); break;
    case NJ_HOME: job_home(w, j); break;
    case NJ_LIST: job_list(w, j); break;
    case NJ_DETAIL: job_detail(w, j); break;
    case NJ_PLAY_NEXT: job_play_next(w, j); break;
    case NJ_PLAYBACK: job_playback(w, j); break;
    case NJ_SUBTITLE: job_subtitle(w, j); break;
    case NJ_STREAM: job_stream(w, j); break;
    case NJ_PING: job_ping(w); break;
    case NJ_VPN_TEST: job_vpn_test(w, j); break;
    case NJ_BROWSE: job_browse(w); break;
    case NJ_IMAGE: job_image(w, j); break;
    case NJ_MARK_PLAYED:
    case NJ_MARK_FAV: job_mark(w, j); break;
    case NJ_CLEAR_CACHE:
        /* Only the worker touches the cache, so no lock is needed here. */
        if (w->cache) poster_cache_clear(w->cache);
        pf_logf("poster cache cleared");
        break;
    default: break;
    }
    lock(w);
    if (w->vpn_enabled) {
        pf_strlcpy(w->vpn_state, vpn_state(), sizeof(w->vpn_state));
        pf_strlcpy(w->vpn_error, vpn_error(), sizeof(w->vpn_error));
    }
    w->jobs_done++;
    unlock(w);
}

static void worker_vpn_maintain(void)
{
    int active = vpn_started();
    if (active && port_net_state() == PORT_NET_CONNECTED)
        vpn_maintenance();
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
        lock(w);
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
        unlock(w);
        if (apply_config) {
            /* ApiCtx and VPN setup are worker-owned; never mutate them while a
             * blocking request is using the current configuration. */
            configure_api(w, &config, clear_auth);
            lock(w);
            w->vpn_enabled = config.vpn_enabled;
            pf_strlcpy(w->vpn_config_path, config.vpn_config_path,
                       sizeof(w->vpn_config_path));
            unlock(w);
        }
        if (have) {
            process(w, &job);
            drain_reports(w);
            worker_vpn_maintain();
            refresh_vpn_stats(w);
            continue;
        }
        drain_reports(w);
        port_sema_wait(w->wake, 200);
        worker_vpn_maintain();
        refresh_vpn_stats(w);

        {
            uint32_t now = port_now_ms();
            int do_flush = 0;
            lock(w);
            if (w->cache && w->cache->dirty &&
                (pf_elapsed_ms_at_least(w->last_put_ms, now, 3000) ||
                 pf_elapsed_ms_at_least(w->last_flush_ms, now, 8000))) {
                do_flush = 1;
                w->last_flush_ms = now;
            }
            unlock(w);
            if (do_flush) poster_cache_flush(w->cache);
        }
        pf_log_flush();
    }
    lock(w);
    if (w->cache) poster_cache_flush(w->cache);
    w->running = 0;
    unlock(w);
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
        if (path_join_checked(stale, sizeof(stale), port_cache_dir(),
                              "playback.pak"))
            port_fs_remove(stale);
        else
            pf_logf("cache: stale playback path is too long; skipping removal");
    }
    if (!path_join_checked(w->cache_path, sizeof(w->cache_path),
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
    pf_mem_free(w->plist);
    pf_mem_free(w->abuf);
    pf_mem_free(w->seg);
    pf_mem_free_aligned(w->fseg);
    port_mem_free_large(w->psmf);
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
    pf_mem_free(w->img565);
    pf_mem_free_aligned(w->imgbuf);
    pf_mem_free(w->text);
    pf_mem_free(w->subtext);
    pf_mem_free(w->plist);
    pf_mem_free(w->abuf);
    pf_mem_free(w->seg);
    pf_mem_free_aligned(w->fseg);
    port_mem_free_large(w->psmf);
    pf_mem_free(w);
}

int nw_take_home(NetWorker *w, int *req, HomeData *out)
{
    int got = 0;
    if (!w || !out) return 0;
    lock(w);
    if (w->home_ready) {
        *out = w->home;
        if (req) *req = w->home_req;
        w->home_ready = 0;
        got = 1;
    }
    unlock(w);
    return got;
}

int nw_take_list(NetWorker *w, int *req, ListData *out)
{
    int got = 0;
    if (!w || !out) return 0;
    lock(w);
    if (w->list_ready) {
        *out = w->list;
        if (req) *req = w->list_req;
        w->list_ready = 0;
        got = 1;
    }
    unlock(w);
    return got;
}

int nw_take_detail(NetWorker *w, int *req, ItemDetail *out)
{
    int got = 0;
    if (!w || !out) return 0;
    lock(w);
    if (w->detail_ready) {
        *out = w->detail;
        if (req) *req = w->detail_req;
        w->detail_ready = 0;
        got = 1;
    }
    unlock(w);
    return got;
}

int nw_take_play_next(NetWorker *w, NwItemEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    lock(w);
    if (w->play_next_ready) {
        *out = w->play_next;
        w->play_next_ready = 0;
        got = 1;
    }
    unlock(w);
    return got;
}

int nw_take_playback(NetWorker *w, NwPlaybackEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    lock(w);
    if (w->playback_ready) {
        *out = w->playback;
        w->playback_ready = 0;
        got = 1;
    }
    unlock(w);
    return got;
}

int nw_take_subtitle(NetWorker *w, NwSubtitleEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    lock(w);
    if (w->subtitle_ready) {
        *out = w->subtitle;
        w->subtitle_ready = 0;
        got = 1;
    }
    unlock(w);
    return got;
}

int nw_take_video(NetWorker *w, NwVideoEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    lock(w);
    if (w->video_ready) {
        *out = w->video;
        w->video_ready = 0;
        got = 1;
    }
    unlock(w);
    return got;
}

void nw_video_progress(NetWorker *w, int *ms, int *target, int *stage,
                       char *err, size_t errcap)
{
    if (!w) return;
    lock(w);
    if (ms) *ms = w->stream_ms;
    if (target) *target = w->stream_target ? w->stream_target : NW_STREAM_TARGET_MS;
    if (stage) *stage = w->stream_stage;
    if (err && errcap) pf_strlcpy(err, w->stream_err, errcap);
    unlock(w);
}

void nw_video_release(NetWorker *w)
{
    if (!w) return;
    lock(w);
    pf_atomic_store(&w->stream_abort, 1);
    if (w->psmf) pf_vstream_abort((PfVideoStream *)w->psmf);
    if (w->abuf) pf_astream_abort((PfAudioStream *)w->abuf);
    /* Keep the allocation for the next stream: a download may still be
     * writing into it, and the worker is the only writer. */
    w->psmf_len = 0;
    memset(&w->video, 0, sizeof(w->video));
    w->video_ready = 0;
    unlock(w);
}

int nw_take_image(NetWorker *w, NwImageEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    lock(w);
    if (w->image_count > 0) {
        *out = w->images[w->image_head];
        /* ring is FIFO: reuse the oldest slot */
        w->image_head = (w->image_head + 1) % NW_IMAGE_EVENTS;
        w->image_count--;
        got = 1;
    }
    unlock(w);
    return got;
}

int nw_take_mark(NetWorker *w, NwMarkEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    lock(w);
    if (w->mark_count > 0) {
        *out = w->marks[w->mark_head];
        w->mark_head = (w->mark_head + 1) % NW_MARK_EVENTS;
        w->mark_count--;
        got = 1;
    }
    unlock(w);
    return got;
}

int nw_take_session(NetWorker *w, NwSessionEvent *out)
{
    int got = 0;
    if (!w || !out) return 0;
    lock(w);
    if (w->session_ready) {
        *out = w->session;
        w->session_ready = 0;
        got = 1;
    }
    unlock(w);
    return got;
}

int nw_take_error(NetWorker *w, NwError *out)
{
    int got = 0;
    if (!w || !out) return 0;
    lock(w);
    if (w->err_count > 0) {
        *out = w->errs[w->err_head];
        w->err_head = (w->err_head + 1) % NW_ERROR_EVENTS;
        w->err_count--;
        got = 1;
    }
    unlock(w);
    return got;
}
