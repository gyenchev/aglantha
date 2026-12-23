/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Private surface of the network worker.  Only the worker translation units
 * (model/worker.c and model/nw_*.c) include this; UI code uses worker.h. */
#ifndef MODEL_NW_INTERNAL_H
#define MODEL_NW_INTERNAL_H

#include "model/worker.h"
#include "io/net.h"
#include "jelly/api.h"
#include "jelly/hls.h"
#include "jelly/playback_cache.h"
#include "jelly/videostream.h"
#include "model/poster_cache.h"
#include "model/settings.h"
#include "port/port.h"
#include "vpn/vpn.h"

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
#define NW_BW_SAMPLE_BYTES (512 * 1024)
#define NW_BW_SAMPLES 3
#define NW_BW_TIMEOUT_MS 12000
#define NW_AUDIO_FILE_CAP (6 * 1024 * 1024)
/* GitHub's five current releases are ~24 KB; a bounded body keeps a hostile
 * or much larger response from growing the heap.  The JSON parser uses the
 * bounded static arena in model/update.c. */
#define NW_UPDATE_BODY_CAP (128 * 1024)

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
#define NJ_BANDWIDTH NW_JOB_BANDWIDTH
#define NJ_SEARCH NW_JOB_SEARCH
#define NJ_MUSIC NW_JOB_MUSIC
#define NJ_AUDIO NW_JOB_AUDIO
#define NJ_LYRICS NW_JOB_LYRICS
#define NJ_PLAYLIST NW_JOB_PLAYLIST
#define NJ_THEME NW_JOB_THEME
#define NJ_EXTRAS NW_JOB_EXTRAS
#define NJ_TRICKPLAY NW_JOB_TRICKPLAY
#define NJ_UPDATE_LIST NW_JOB_UPDATE_LIST
#define NJ_UPDATE_DOWNLOAD NW_JOB_UPDATE_DOWNLOAD
#define NJ_ISSUE NW_JOB_ISSUE
#define NJ_PRELOAD NW_JOB_PRELOAD

typedef struct NetJob {
    int  kind;
    int  req;
    int  start, limit, sort, filter, flags;
    int  slot, value, recursive;
    int  backdrop;
    int  preload;           /* image job dispatched by the poster preload */
    int  item_type;
    int  bitrate;
    int  audio_index, sub_index;
    int  op;
    int  package;            /* update download: 1 = release zip */
    int  tp_width, tp_tile_w, tp_tile_h;
    int  tp_thumb_w, tp_thumb_h, tp_index, tp_sx, tp_sy;
    long long ticks;
    char id[PF_ID_MAX];
    char parent[PF_ID_MAX];
    char series[PF_ID_MAX];
    char tag[24];
    char include[64];
    char search[64];
    char name[96];
    char entry[PF_ID_MAX];
    char url[1200];
    char report_id[PF_REPORT_ID_MAX];
    PfPlaybackReport report;
} NetJob;

/* Independent request lanes.  Each lane has its own queue, thread and API
 * context, so a blocked request only stalls that lane.  The API lane owns the
 * shared JSON scratch and the poster preload; images, playback and playback
 * reports/subtitles have their own transport. */
enum {
    NW_LANE_API = 0,
    NW_LANE_IMAGE,
    NW_LANE_STREAM,
    NW_LANE_CONTROL,
    NW_LANE_PUBLIC,     /* GitHub: public internet, never the tunnel */
    NW_LANE_COUNT
};

typedef struct NwLane {
    struct NetWorker *w;
    int        id;
    PortThread *thread;
    PortSema  *wake;
    NetJob    *jobs;
    int        cap;
    int        head, count;
} NwLane;

struct NetWorker {
    PortMutex *lock;
    PortSema  *wake;   /* API lane alias */
    int        running;
    volatile int stop;          /* pf_atomic_*: UI asks the worker to exit */
    Settings   pending_config;
    int        config_pending;
    int        pending_clear_auth;

    NwLane lanes[NW_LANE_COUNT];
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
    /* Poster preload: one paged run, processed in small batches. */
    int preload_active;
    volatile int preload_abort;     /* pf_atomic_*: set by the settings row */
    int preload_pending;            /* preload image jobs queued or running */
    int preload_done, preload_total;
    int preload_start, preload_index, preload_page_valid;
    /* pf_atomic_*: release-stored after cache_seek_req_id/ticks are published,
     * acquire-loaded by the worker, which then reads the id/ticks under lock. */
    volatile int cache_seek_req;
    int cache_seek_req_id;
    long long cache_seek_ticks;

    ApiCtx api;
    ApiCtx img_api;
    ApiCtx stream_api;
    ApiCtx ctl_api;
    PfConnConfig conn;
    PfSessionInfo lane_session;   /* token snapshot for the non-API lanes */
    PosterCache *cache;
    PortMutex *cache_lock;
    PortMutex *jpeg_lock;
    char cache_path[320];

    uint16_t *poster_bank;
    uint16_t *backdrop_bank;
    uint16_t *img565;
    uint8_t  *imgbuf;
    uint16_t *pre_img565;   /* preload has its own scratch so it can run beside
                             * a browsing image request */
    uint8_t  *pre_imgbuf;
    int       img_busy;
    volatile int browse_paused;     /* pf_atomic_*: player owns the scratch banks */

    int home_ready, home_req;
    HomeData home;
    int list_ready, list_req;
    ListData list;
    int search_ready, search_req;
    SearchData search;
    int play_next_ready;
    NwItemEvent play_next;
    int playback_ready;
    NwPlaybackEvent playback;
    int subtitle_ready;
    NwSubtitleEvent subtitle;
    int video_ready;
    NwVideoEvent video;
    uint8_t *psmf;
    uint32_t psmf_cap, psmf_len;
    long long stream_start_ticks;
    uint8_t *seg;
    uint8_t *fseg;          /* feeder scratch, separate from the network one */
    volatile int fseg_lock;  /* API lane may reserve it while the stream runs */
    uint8_t *text;
    uint8_t *plist;
    size_t   plist_cap;
    uint8_t *abuf;
    size_t   abuf_cap;
    uint8_t *audio_file;
    size_t   audio_file_cap;
    int music_ready, music_req;
    ListData music;
    int audio_ready;
    int audio_busy;
    int audio_release_pending;
    NwAudioEvent audio;
    int lyrics_ready;
    NwLyricsEvent lyrics;
    int playlist_ready;
    NwPlaylistEvent playlist;
    int theme_ready;
    NwMusicEvent theme;
    int stream_stage;       /* 0 playlist/init, 1 segments, 2 done, -1 error */
    int stream_ms;
    int stream_target;
    uint32_t stream_fail_at; /* first transport failure in the current streak */
    int stream_fail_count;   /* consecutive stream transport failures */
    char stream_err[API_ERR_MAX];
    volatile int stream_abort;      /* pf_atomic_*: player closed the stream */
    int stream_busy;        /* stream lane owns stream scratch */
    int video_held;         /* UI/decoder owns psmf/abuf until nw_video_release */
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
    NwBandwidthEvent bw;
    int bw_ready;
    int bw_running;
    int bw_progress;
    NwExtrasEvent extras;
    int extras_ready;
    NwTrickEvent trick;
    int trick_ready;
    NwUpdateListEvent update_list;
    int update_list_ready;
    NwUpdateDownloadEvent update;
    int update_ready;
    NwIssueEvent issue;
    int issue_ready;
    char issue_token[PF_REPORT_TOKEN_MAX];
    int update_phase;
    unsigned long update_bytes;
    unsigned long update_total;
    uint8_t *update_body;
    uint16_t *trick_px;
    uint8_t *trick_buf;
    size_t trick_buf_cap;

    int jobs_done;
    uint32_t last_put_ms;
    uint32_t last_flush_ms;

    int vpn_enabled;
    int vpn_active;
    int vpn_retry;
    uint32_t vpn_start_retry_at;   /* backoff after a failed start */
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

/* Cross-translation-unit internals.  None of this leaves model/: the public
 * API stays in worker.h. */

/* worker.c */
int  nw_path_join_checked(char *dst, size_t cap, const char *dir,
                          const char *name);
void nw_auth_cb(void *ud, ApiCtx *ctx);

/* nw_stream.c / nw_stream_fetch.c */
int  nw_job_cancelled(NetWorker *w);
int  nw_stream_reserve_feed(NetWorker *w);
void nw_stream_stage(NetWorker *w, int stage, int ms, const char *err);
void nw_stream_fail(NetWorker *w, int req, const char *err);
PfResult nw_stream_fetch_window(NetWorker *w, const char *url,
                                PfHlsWindow *win, char *arena, size_t cap,
                                int skip_index, int skip_ms,
                                uint32_t deadline_ms,
                                char *err, size_t errcap);
PfResult nw_stream_fetch_segment(NetWorker *w, PfVideoStream *stream,
                                 const char *url, size_t *len,
                                 uint32_t deadline_ms,
                                 char *err, size_t errcap);
void nw_job_stream(NetWorker *w, NetJob *j);

/* nw_queue.c */
int  nw_enqueue(NetWorker *w, const NetJob *job);
void nw_sync_lane_api(NetWorker *w, int lane);

/* worker.c cache helpers (safe across the image, preload and control lanes). */
int  nw_cache_get(NetWorker *w, const char *key, void *pixels, int wpx, int hpx);
int  nw_cache_put(NetWorker *w, const char *key, const void *pixels, int wpx,
                  int hpx);
void nw_cache_flush(NetWorker *w);
void nw_cache_clear(NetWorker *w);
int  nw_cache_dirty(NetWorker *w);
void nw_cache_stats(NetWorker *w, int *entries, uint32_t *bytes,
                    uint32_t *max, int *hits, int *misses);

/* nw_jobs.c */
void nw_job_auth(NetWorker *w, NetJob *j);
void nw_job_home(NetWorker *w, NetJob *j);
void nw_job_list(NetWorker *w, NetJob *j);
void nw_job_search(NetWorker *w, NetJob *j);
void nw_job_detail(NetWorker *w, NetJob *j);
void nw_job_play_next(NetWorker *w, NetJob *j);
void nw_job_playback(NetWorker *w, NetJob *j);
void nw_job_subtitle(NetWorker *w, NetJob *j);
void nw_job_extras(NetWorker *w, NetJob *j);
void nw_job_trickplay(NetWorker *w, NetJob *j);
void nw_job_mark(NetWorker *w, NetJob *j);
void nw_job_ping(NetWorker *w);
void nw_job_bandwidth(NetWorker *w, NetJob *j);
void nw_job_music(NetWorker *w, NetJob *j);
void nw_job_audio(NetWorker *w, NetJob *j);
void nw_job_lyrics(NetWorker *w, NetJob *j);
void nw_job_playlist(NetWorker *w, NetJob *j);
void nw_job_theme(NetWorker *w, NetJob *j);
void nw_job_update_list(NetWorker *w, NetJob *j);
void nw_job_update_download(NetWorker *w, NetJob *j);
void nw_job_issue(NetWorker *w, NetJob *j);

/* Turn a full URL into the (host, port, path) shape the HTTP client wants,
 * and surface GitHub's JSON error message.  Used by the update check, the
 * asset download and the issue report. */
PfResult nw_resolve_url(const char *url, char *path, size_t pathcap,
                        PfConnConfig *conn, char *err, size_t errcap);
void nw_format_http_error(char *err, size_t cap, const char *body, size_t len,
                          int status, const char *fallback);

/* nw_image.c */
void nw_job_image(NetWorker *w, NetJob *j);
void nw_job_preload(NetWorker *w, NetJob *j);
void nw_job_browse(NetWorker *w);
void nw_preload_finish(NetWorker *w);
void nw_preload_cursor_save(int next, int total);
int  nw_preload_cursor_load(int *next, int *total);
void nw_preload_cursor_clear(void);
/* nw_queue.c */
void nw_requeue_preload(NetWorker *w);

/* nw_results.c */
void nw_post_error(NetWorker *w, int req, int kind, const char *msg);
void nw_post_image(NetWorker *w, int req, int slot, int ok, const char *id,
                   int backdrop);
void nw_post_mark(NetWorker *w, int req, const char *id, int favorite,
                  int value, int ok, const char *err);
void nw_post_subtitle(NetWorker *w, int req, int ok, const char *data,
                      size_t len, const char *err);
void nw_post_bandwidth(NetWorker *w, const NwBandwidthEvent *ev);

void nw_post_trick(NetWorker *w, int req, int ok, int thumb_index,
                   const uint16_t *pixels, int width, int height,
                   const char *err);
/* nw_report.c */
void nw_drain_reports(NetWorker *w);

/* nw_vpn.c */
void nw_job_vpn_test(NetWorker *w, NetJob *j);
int  nw_vpn_sync(NetWorker *w, char *err, size_t errcap);
void nw_vpn_manage(void *ud);
void nw_vpn_refresh_stats(NetWorker *w);

static inline void nw_lock(NetWorker *w) { port_mutex_lock(w->lock); }
static inline void nw_unlock(NetWorker *w) { port_mutex_unlock(w->lock); }

#endif
