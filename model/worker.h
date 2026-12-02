/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Network worker: owns the Jellyfin session, the poster cache and all blocking
 * I/O.  The UI thread talks to it through bounded queues and never blocks. */
#ifndef MODEL_WORKER_H
#define MODEL_WORKER_H

#include "base/session.h"
#include "jelly/api.h"
#include "model/poster_cache.h"
#include "model/settings.h"
#include "model/update.h"
#include "vpn/wg.h"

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
    NW_JOB_BROWSE,
    NW_JOB_UPDATE_CHECK,
    NW_JOB_UPDATE_DOWNLOAD,
    NW_JOB_DIAG_EXPORT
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
    PfSessionInfo session;
    char user[96];          /* PfConnConfig.user, for the saved profile */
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

/* Result of reading an update manifest.  configured == 0 means neither
 * update_url nor update.txt exists; the page then explains how to set it. */
typedef struct NwUpdateEvent {
    int  req;
    int  ok;
    int  configured;
    int  newer;             /* remote version is newer than PF_VERSION */
    int  from_file;         /* manifest was read from <data>/update.txt */
    unsigned long size;
    char version[UPDATE_VERSION_MAX];
    char current[UPDATE_VERSION_MAX];
    char notes[UPDATE_NOTES_MAX];
    char url[UPDATE_URL_MAX];   /* absolute download URL */
    char err[API_ERR_MAX];
} NwUpdateEvent;

typedef struct NwDownloadEvent {
    int  req;
    int  ok;
    unsigned long bytes;
    char name[32];          /* EBOOT.PBP.new / aglantha-psp.zip */
    char path[320];
    char err[API_ERR_MAX];
} NwDownloadEvent;

typedef struct NwDiagEvent {
    int  req;
    int  ok;
    char path[320];
    char err[API_ERR_MAX];
} NwDiagEvent;

typedef struct NwError {
    int  req;
    int  kind;              /* job kind */
    char msg[API_ERR_MAX];
} NwError;

#define NW_VPN_RATE_SAMPLES 60

/* Snapshot of the worker and tunnel state handed to the UI.  The tunnel and
 * peer counters come straight from the WireGuard engine, so they are kept in
 * one embedded WgStats instead of being mirrored field by field. */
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
    uint32_t vpn_rx_rate_kbps[NW_VPN_RATE_SAMPLES];
    uint32_t vpn_tx_rate_kbps[NW_VPN_RATE_SAMPLES];
    int  vpn_rate_head;
    int  vpn_rate_count;
    char vpn_profile[64];

    WgStats vpn;        /* tunnel state, peers and drop counters */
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

/* Update check/download run on the worker; the UI keeps one in-flight request.
 * The download writes EBOOT.PBP.new or aglantha-psp.zip next to the app and
 * never replaces the running EBOOT. */
void nw_request_update_check(NetWorker *w, int req);
void nw_request_update_download(NetWorker *w, int req, const char *url,
                                long long expected_bytes);
void nw_update_progress(NetWorker *w, int *active, unsigned long *bytes,
                        unsigned long *total);
int  nw_take_update(NetWorker *w, NwUpdateEvent *out);
int  nw_take_download(NetWorker *w, NwDownloadEvent *out);

/* Writes a pre-built support bundle to aglantha-support.txt. */
void nw_request_diag_export(NetWorker *w, int req, const char *text);
int  nw_take_diag(NetWorker *w, NwDiagEvent *out);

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
