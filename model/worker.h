/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Network worker: owns the Jellyfin session, the poster cache and all blocking
 * I/O.  The UI thread talks to it through bounded queues and never blocks. */
#ifndef MODEL_WORKER_H
#define MODEL_WORKER_H

#include "jelly/api.h"
#include "model/poster_cache.h"
#include "model/settings.h"

#define NW_POSTER_SLOTS 27
#define NW_POSTER_W 128
#define NW_POSTER_H 192
#define NW_POSTER_TEX_H 256
#define NW_BACKDROP_W 480
#define NW_BACKDROP_H 256
#define NW_BACKDROP_TEX_W 512

enum {
    NW_IMG_FAILED = 0,
    NW_IMG_OK = 1
};

/* Job kinds are echoed in NwError so pages can match failures. */
enum {
    NW_JOB_AUTH = 1,
    NW_JOB_HOME,
    NW_JOB_LIST,
    NW_JOB_DETAIL,
    NW_JOB_IMAGE,
    NW_JOB_MARK_PLAYED,
    NW_JOB_MARK_FAV,
    NW_JOB_CLEAR_CACHE,
    NW_JOB_VPN,
    NW_JOB_PLAY_NEXT,
    NW_JOB_PLAYBACK,
    NW_JOB_SUBTITLE,
    NW_JOB_STREAM,
    NW_JOB_REPORT,
    NW_JOB_PING,
    NW_JOB_VPN_TEST,
    NW_JOB_BROWSE
};

typedef struct NwImageEvent {
    int  req;
    int  slot;
    int  ok;
    char id[PF_ID_MAX];
} NwImageEvent;

typedef struct NwMarkEvent {
    int  req;
    int  ok;
    int  favorite;
    int  value;
    char id[PF_ID_MAX];
    char err[API_ERR_MAX];
} NwMarkEvent;

typedef struct NwSessionEvent {
    int  ok;
    char token[300];
    char user_id[40];
    char user[96];
    char server_name[96];
    char server_version[32];
    char err[API_ERR_MAX];
} NwSessionEvent;

typedef struct NwPlaybackEvent {
    int  req;
    int  ok;
    PfPlaybackSource src;
    char err[API_ERR_MAX];
} NwPlaybackEvent;

typedef struct NwSubtitleEvent {
    int  req;
    int  ok;
    /* When ok is set, data is an owned NUL-terminated heap copy allocated by
     * the worker.  The receiver must release it with
     * pf_mem_free((void *)data), including when it drops the event. */
    const char *data;
    size_t len;
    char err[API_ERR_MAX];
} NwSubtitleEvent;

/* A prepared PSMF decode window.  The buffer belongs to the worker and stays
 * valid until nw_video_release(). */
typedef struct NwVideoEvent {
    int     req;
    int     ok;
    const void *data;
    const void *audio;      /* PfAudioStream, or NULL */
    size_t  len;
    int     width, height, frames;
    long long start_ticks;  /* absolute position of sample 0 */
    int     seek_ms;        /* fast-forward to this point after open */
    int     from_cache;
    char    err[API_ERR_MAX];
} NwVideoEvent;

typedef struct NwItemEvent {
    int  req;
    int  ok;            /* 1 = item is valid, 0 = nothing to play */
    Item item;
} NwItemEvent;

typedef struct NwVpnTestEvent {
    int  req;
    int  ok;
    int  status;
    char msg[API_ERR_MAX];
} NwVpnTestEvent;

typedef struct NwError {
    int  req;
    int  kind;              /* job kind */
    char msg[API_ERR_MAX];
} NwError;

#define NW_VPN_PEERS 4
#define NW_VPN_RATE_SAMPLES 60

typedef struct NwVpnPeer {
    char     public_key[45];
    char     endpoint[96];
    int      endpoint_port;
    int      up;
    int      handshaking;
    uint32_t handshake_ms;
    uint32_t last_recv_ms;
    uint64_t rx_bytes, tx_bytes;
    uint32_t rx_packets, tx_packets;
    uint32_t rekeys, cookies, retries, drops;
    char     allowed[96];
} NwVpnPeer;

typedef struct NwStats {
    int  running;
    int  jobs_done;
    int  cache_entries;
    int  cache_hits;
    int  cache_misses;
    uint32_t cache_bytes;
    uint32_t cache_max;
    int  pending;
    int  vpn_enabled;
    char vpn_state[24];
    char vpn_error[160];
    int  vpn_up;
    uint64_t vpn_rx_bytes, vpn_tx_bytes;
    uint32_t vpn_rx_packets, vpn_tx_packets;
    uint32_t vpn_handshake_ms, vpn_last_recv_ms;
    uint32_t vpn_tx_counter, vpn_rx_counter;
    char vpn_endpoint[96];
    int  vpn_endpoint_port;

    int      vpn_peer_count;
    NwVpnPeer vpn_peers[NW_VPN_PEERS];
    uint32_t vpn_rekeys, vpn_cookies, vpn_attempts;
    uint32_t vpn_drops_queue, vpn_drops_replay, vpn_drops_decrypt;
    uint32_t vpn_drops_allowed, vpn_drops_malformed;
    int      vpn_socket_reopens;
    uint32_t vpn_rx_rate_kbps[NW_VPN_RATE_SAMPLES];
    uint32_t vpn_tx_rate_kbps[NW_VPN_RATE_SAMPLES];
    int      vpn_rate_head;
    int      vpn_rate_count;
    char     vpn_profile[64];
    char     vpn_address[32];
    char     vpn_dns[64];
    int      vpn_mtu;
} NwStats;

typedef struct NetWorker NetWorker;

NetWorker *nw_start(const Settings *settings,
                    uint16_t *poster_bank, uint16_t *backdrop_bank);
void nw_stop(NetWorker *w);
void nw_set_config(NetWorker *w, const Settings *settings, int clear_auth);

void nw_request_auth(NetWorker *w, int req);
void nw_request_home(NetWorker *w, int req, unsigned flags);
void nw_request_list(NetWorker *w, int req, const char *parent_id, int recursive,
                     const char *include_types, const char *search,
                     int start, int limit, int sort_mode, int filter_mode);
void nw_request_detail(NetWorker *w, int req, const char *item_id);
void nw_request_play_next(NetWorker *w, int req, const char *item_id, int item_type);
void nw_request_playback(NetWorker *w, int req, const char *item_id,
                         int bitrate_kbps, long long start_ticks,
                         int audio_stream, int sub_stream);
/* Fetches a text subtitle track as SRT for local rendering. */
void nw_request_subtitle(NetWorker *w, int req, const char *item_id,
                         const char *media_source_id, int index);
/* Downloads HLS segments and muxes a PSMF window for the video decoder. */
void nw_request_stream(NetWorker *w, int req, const char *url,
                       long long start_ticks);
void nw_request_image(NetWorker *w, int req, const char *id, int backdrop,
                      const char *tag, int slot);
void nw_request_mark(NetWorker *w, int req, const char *item_id, int favorite, int value);
/* Best-effort playback reporting; failures never reach the UI. */
void nw_request_report(NetWorker *w, const PfPlaybackReport *report);
void nw_wait_reports(NetWorker *w, int timeout_ms);
/* Cheap request that keeps the PSP's idle Wi-Fi link alive. */
void nw_request_ping(NetWorker *w);
/* Frees the poster-scale buffers while the player is open and reallocates
 * them lazily when browsing resumes. */
void nw_set_browse(NetWorker *w, int browsing);
/* Playback cache range and a local seek inside it. */
int  nw_cache_range(NetWorker *w, long long *start_ticks, long long *end_ticks);
/* Absolute ticks currently buffered (SD cache, else the live RAM ring). */
int  nw_buffer_range(NetWorker *w, long long *start_ticks, long long *end_ticks);
/* Seconds queued in the decoder's RAM ring. */
int  nw_ram_buffer_ms(NetWorker *w);
/* Live bytes in the SD playback cache and the configured cap. */
int  nw_cache_usage(NetWorker *w, uint32_t *used, uint32_t *cap);
void nw_request_cache_seek(NetWorker *w, int req, long long ticks);
void nw_request_clear_cache(NetWorker *w);
void nw_request_vpn(NetWorker *w);
void nw_request_vpn_retry(NetWorker *w);
void nw_request_vpn_test(NetWorker *w, int req);
int  nw_take_vpn_test(NetWorker *w, NwVpnTestEvent *out);

int  nw_take_home(NetWorker *w, int *req, HomeData *out);
int  nw_take_list(NetWorker *w, int *req, ListData *out);
int  nw_take_detail(NetWorker *w, int *req, ItemDetail *out);
int  nw_take_image(NetWorker *w, NwImageEvent *out);
int  nw_take_mark(NetWorker *w, NwMarkEvent *out);
int  nw_take_session(NetWorker *w, NwSessionEvent *out);
int  nw_take_error(NetWorker *w, NwError *out);
int  nw_take_play_next(NetWorker *w, NwItemEvent *out);
int  nw_take_playback(NetWorker *w, NwPlaybackEvent *out);
int  nw_take_subtitle(NetWorker *w, NwSubtitleEvent *out);
int  nw_take_video(NetWorker *w, NwVideoEvent *out);
/* Buffer progress: stage 0 = playlist/init, 1 = fetching segments,
 * 2 = finished.  ms/target are the muxed duration and the window goal. */
void nw_video_progress(NetWorker *w, int *ms, int *target, int *stage,
                       char *err, size_t errcap);
void nw_video_release(NetWorker *w);
void nw_get_stats(NetWorker *w, NwStats *out);
void nw_flush(NetWorker *w);

#endif
