/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Network worker: owns the Jellyfin session, the poster cache and all blocking
 * I/O.  The UI thread talks to it through bounded queues and never blocks. */
#ifndef MODEL_WORKER_H
#define MODEL_WORKER_H

#include "base/session.h"
#include "base/report.h"
#include "jelly/api.h"
#include "jelly/trickplay.h"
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
    NW_JOB_BANDWIDTH,
    NW_JOB_SEARCH,
    NW_JOB_MUSIC,
    NW_JOB_AUDIO,
    NW_JOB_LYRICS,
    NW_JOB_PLAYLIST,
    NW_JOB_THEME,
    NW_JOB_EXTRAS,
    NW_JOB_TRICKPLAY,
    NW_JOB_UPDATE_LIST,
    NW_JOB_UPDATE_DOWNLOAD,
    NW_JOB_ISSUE,
    NW_JOB_PRELOAD
};

/* Playlist worker operations (NetJob.op). */
enum {
    NW_PLAYLIST_LIST = 0,
    NW_PLAYLIST_ITEMS,
    NW_PLAYLIST_CREATE,
    NW_PLAYLIST_RENAME,
    NW_PLAYLIST_DELETE,
    NW_PLAYLIST_ADD,
    NW_PLAYLIST_REMOVE
};

typedef struct NwBandwidthEvent {
    int  req;
    int  ok;
    int  fallback;          /* measured through the item-download fallback */
    int  via_vpn;           /* the sample ran through the WireGuard tunnel */
    int  kbps;              /* measured throughput */
    int  suggested_kbps;    /* one of the Settings -> Playback bitrates */
    int  quality;           /* PF_BW_POOR..PF_BW_EXCELLENT */
    uint32_t bytes;
    uint32_t elapsed_ms;
    char err[API_ERR_MAX];
} NwBandwidthEvent;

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

/* The worker owns the file buffer; it stays valid until the next audio request
 * or nw_audio_release().  The UI hands it straight to the port decoder. */
typedef struct NwAudioEvent {
    int  req;
    int  ok;
    const void *data;
    size_t len;
    char item_id[PF_ID_MAX];
    char err[API_ERR_MAX];
    PfPlaybackSource src;
    int chapter_count;
    Chapter chapters[PF_CHAPTER_MAX];
} NwAudioEvent;

typedef struct NwLyricsEvent {
    int  req;
    int  ok;
    PfLyrics lyrics;
    char err[API_ERR_MAX];
} NwLyricsEvent;

typedef struct NwPlaylistEvent {
    int  req;
    int  op;
    int  ok;
    ListData list;
    char id[PF_ID_MAX];
    char err[API_ERR_MAX];
} NwPlaylistEvent;

typedef struct NwMusicEvent {
    int  req;
    int  ok;
    Item item;
    char err[API_ERR_MAX];
} NwMusicEvent;

typedef struct NwVpnTestEvent {
    int  req;
    int  ok;
    int  status;
    char msg[API_ERR_MAX];
} NwVpnTestEvent;

/* Chapters plus media segments for the item the player is showing.  Fetched
 * once per playback start; either half may be empty. */
typedef struct NwExtrasEvent {
    int  req;
    int  ok;
    int  chapter_count;
    int  segment_count;
    Chapter chapters[PF_CHAPTER_MAX];
    PfSegment segments[PF_SEGMENT_MAX];
    char err[API_ERR_MAX];
} NwExtrasEvent;

/* A decoded 160x90 trickplay preview.  The pixels travel in the event so a
 * later job cannot overwrite them while the UI is copying. */
typedef struct NwTrickEvent {
    int  req;
    int  ok;
    int  thumb_index;
    uint16_t pixels[PF_TRICK_PREVIEW_W * PF_TRICK_PREVIEW_H];
    int  width, height;
    char err[API_ERR_MAX];
} NwTrickEvent;

/* A parsed GitHub releases list.  The first entry is the latest stable
 * release. */
typedef struct NwUpdateListEvent {
    int          req;
    int          ok;
    PfUpdateList list;
    char         err[API_ERR_MAX];
} NwUpdateListEvent;

/* Worker progress phases for nw_update_progress(). */
enum {
    NW_UPDATE_PHASE_IDLE = 0,
    NW_UPDATE_PHASE_DOWNLOAD = 1,
    NW_UPDATE_PHASE_INSTALL = 2      /* unzipping / staging the update */
};

/* Result of staging an EBOOT under <data>/staging/EBOOT.PBP.  On success the
 * pending file is already written and the main thread only has to launch the
 * staged build. */
typedef struct NwUpdateDownloadEvent {
    int           req;
    int           ok;
    unsigned long bytes;
    char          version[PF_UPDATE_VERSION_MAX];
    char          staged[PF_UPDATE_PATH_MAX];
    char          err[API_ERR_MAX];
} NwUpdateDownloadEvent;

/* Created GitHub issue report (Diagnostics -> send this run's log). */
typedef struct NwIssueEvent {
    int  req;
    int  ok;
    int  number;            /* created issue number, 0 when unknown */
    char url[PF_REPORT_URL_MAX];          /* html_url of the created issue */
    char err[API_ERR_MAX];
} NwIssueEvent;

typedef struct NwError {
    int  req;
    int  kind;              /* job kind */
    char msg[API_ERR_MAX];
} NwError;

/* A job skipped because APCTL was not connected.  Shared so the UI can tell a
 * dead link from a server failure without matching loose words like "network". */
#define NW_ERR_OFFLINE \
    "Network is offline. It will retry when the connection returns."
int nw_error_is_offline(const char *msg);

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
    uint32_t stream_fail_age_ms; /* current stream failure streak age */
    int  stream_fail_count;      /* consecutive stream transport failures */

    int  bw_running;
    int  bw_progress;       /* 0..99 while the worker samples the link */

    int  preload_active;
    int  preload_done;
    int  preload_total;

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
/* Global search; parent_id empty searches every supported library. */
void nw_request_search(NetWorker *w, int req, const char *query,
                       const char *parent_id, int start, int limit);
void nw_request_detail(NetWorker *w, int req, const char *item_id);
void nw_request_play_next(NetWorker *w, int req, const char *item_id, int item_type);
/* Resolves the episode after `item_id` for autoplay. */
void nw_request_next_episode(NetWorker *w, int req, const char *item_id,
                             const char *season_id, const char *series_id);
void nw_request_playback(NetWorker *w, int req, const char *item_id,
                         int bitrate_kbps, long long start_ticks,
                         int audio_stream, int sub_stream);
/* Fetches a text subtitle track as SRT for local rendering. */
void nw_request_subtitle(NetWorker *w, int req, const char *item_id,
                         const char *media_source_id, int index);
/* Fetches chapters and media segments for the playing item. */
void nw_request_extras(NetWorker *w, int req, const char *item_id);
int  nw_take_extras(NetWorker *w, NwExtrasEvent *out);
/* Decodes one trickplay thumbnail for a seek position. */
void nw_request_trickplay(NetWorker *w, int req, const char *item_id,
                          const char *media_source_id, int tile_index,
                          int width, int tile_w, int tile_h,
                          int thumb_w, int thumb_h, int sx, int sy);
int  nw_take_trickplay(NetWorker *w, NwTrickEvent *out);
/* Downloads HLS segments and muxes a PSMF window for the video decoder. */
void nw_request_stream(NetWorker *w, int req, const char *url,
                       long long start_ticks);
/* Music child lists (artist albums, album tracks, playlist lists) use their
 * own result slot so a fast track request cannot drop an album page. */
void nw_request_music(NetWorker *w, int req, const char *parent_id, int recursive,
                      const char *include_types, int start, int limit,
                      int sort_mode, int artist_mode);
/* Resolves PlaybackInfo for an audio item and downloads an MP3 rendition. */
void nw_request_audio(NetWorker *w, int req, const char *item_id,
                      long long start_ticks);
void nw_audio_release(NetWorker *w);
void nw_request_lyrics(NetWorker *w, int req, const char *item_id);
void nw_request_playlist(NetWorker *w, int req, int op, const char *playlist_id,
                         const char *name, const char *item_id,
                         const char *entry_id);
void nw_request_theme(NetWorker *w, int req, const char *item_id);
int  nw_take_music(NetWorker *w, int *req, ListData *out);
int  nw_take_audio(NetWorker *w, NwAudioEvent *out);
int  nw_take_lyrics(NetWorker *w, NwLyricsEvent *out);
int  nw_take_playlist(NetWorker *w, NwPlaylistEvent *out);
int  nw_take_theme(NetWorker *w, NwMusicEvent *out);
void nw_request_image(NetWorker *w, int req, const char *id, int backdrop,
                      const char *tag, int slot);
void nw_request_mark(NetWorker *w, int req, const char *item_id, int favorite, int value);
/* Measures the link with Jellyfin's Playback/BitrateTest endpoint (or a
 * bounded item download) and suggests a Playback bitrate. */
void nw_request_bandwidth(NetWorker *w, int req, const char *fallback_item_id);
/* GitHub releases list and staged EBOOT download for Settings -> Software
 * update.  The download writes staging/EBOOT.PBP and EBOOT.PBP.tmp and leaves
 * update.pending behind; the UI launches the staged build. */
void nw_request_update_list(NetWorker *w, int req);
void nw_request_update_download(NetWorker *w, int req, const char *url,
                                unsigned long size, const char *version,
                                int package);
int  nw_take_update_list(NetWorker *w, NwUpdateListEvent *out);
int  nw_take_update(NetWorker *w, NwUpdateDownloadEvent *out);
/* Sends the current run's log as a GitHub issue.  The sealed token is read by
 * the UI and wiped from the worker after the request. */
void nw_request_issue(NetWorker *w, int req, const char *title_id,
                      const char *token);
int  nw_take_issue(NetWorker *w, NwIssueEvent *out);
void nw_update_progress(NetWorker *w, int *phase, unsigned long *bytes,
                        unsigned long *total);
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
/* Starts filling the poster cache, or stops a run that is in progress. */
void nw_preload_toggle(NetWorker *w);
void nw_request_vpn(NetWorker *w);
void nw_request_vpn_retry(NetWorker *w);
void nw_request_vpn_test(NetWorker *w, int req);
int  nw_take_vpn_test(NetWorker *w, NwVpnTestEvent *out);

int  nw_take_home(NetWorker *w, int *req, HomeData *out);
int  nw_take_list(NetWorker *w, int *req, ListData *out);
int  nw_take_search(NetWorker *w, int *req, SearchData *out);
int  nw_take_detail(NetWorker *w, int *req, ItemDetail *out);
int  nw_take_image(NetWorker *w, NwImageEvent *out);
int  nw_take_mark(NetWorker *w, NwMarkEvent *out);
int  nw_take_session(NetWorker *w, NwSessionEvent *out);
int  nw_take_error(NetWorker *w, NwError *out);
int  nw_take_play_next(NetWorker *w, NwItemEvent *out);
int  nw_take_playback(NetWorker *w, NwPlaybackEvent *out);
int  nw_take_bandwidth(NetWorker *w, NwBandwidthEvent *out);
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
