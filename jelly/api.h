/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef JELLY_API_H
#define JELLY_API_H

#include "base/session.h"
#include "model/item.h"
#include "model/settings.h"
#include "jelly/hls.h"

#define API_ERR_MAX 200

typedef struct ApiCtx {
    PfConnConfig conn;
    PfSessionInfo session;   /* token, user id, server identity */
    int  last_http;
    uint32_t io_timeout_ms;  /* per-request transport timeout, 0 = defaults */
    void (*on_auth)(void *ud, struct ApiCtx *ctx);
    void *on_auth_ud;
} ApiCtx;

enum {
    API_HOME_LIBS   = 1u << 0,
    API_HOME_RESUME = 1u << 1,
    API_HOME_NEXTUP = 1u << 2,
    API_HOME_LATEST = 1u << 3
};

/* Sort override for child lists (seasons, episodes): Jellyfin's own order,
 * ParentIndexNumber then IndexNumber, instead of a user library sort. */
#define API_SORT_INDEX (-1)
/* Album tracks: disc then track, with a stable name tie-break. */
#define API_SORT_TRACK (-2)

typedef struct PfPlaybackSource {
    char url[1200];              /* relative stream URL from the server */
    char play_session_id[64];
    char media_source_id[PF_ID_MAX];
    int  direct;                 /* 1 = original file, 0 = server transcode */
    int  width, height;          /* what we asked the server to produce */
    int  bitrate;                /* bits per second */
    long long start_ticks;       /* where this stream starts */
    int  audio_stream;           /* Jellyfin stream index, -1 = default */
    int  sub_stream;             /* Jellyfin stream index, -1 = off */
    int  track_count;            /* audio/subtitle tracks of this media source */
    int  audio_only;              /* decoded by the audio-only player */
    Track tracks[PF_TRACK_MAX];

    /* Media-source and stream facts for the playback info sheet. */
    char container[24];
    int  source_bitrate;
    char video_codec[16];
    char video_profile[24];
    int  video_bitrate;
    char audio_codec[16];
    int  audio_channels;
    int  audio_bitrate;
    int  audio_rate;
    char reason[96];             /* first TranscodingReasons entry */
    /* Trickplay tile geometry (0 = the server has none). */
    int  tp_width;               /* width of one thumbnail in the URL */
    int  tp_height;
    int  tp_tile_w, tp_tile_h;   /* thumbnails per row / column */
    int  tp_thumb_count;
    int  tp_interval_ms;
} PfPlaybackSource;

#define PF_LYRIC_TEXT 160
typedef struct PfLyricLine {
    long long start_ticks;
    char text[PF_LYRIC_TEXT];
} PfLyricLine;

typedef struct PfLyrics {
    int count;
    int timed;                    /* 1 when the server sent start times */
    PfLyricLine lines[PF_LYRIC_MAX];
} PfLyrics;

/* kind: 0 start, 1 progress, 2 stop.  Sent by the worker so the Jellyfin
 * dashboard and resume points follow playback. */
typedef struct PfPlaybackReport {
    int  kind;
    uint32_t seq;               /* older reports are dropped after a stop */
    char item_id[PF_ID_MAX];
    char media_source_id[PF_ID_MAX];
    char play_session_id[64];
    long long position_ticks;
    long long start_time_ticks;
    int  paused;
    int  failed;
    int  direct;
    int  audio_stream;
    int  sub_stream;
} PfPlaybackReport;

typedef struct MarkResult {
    char id[PF_ID_MAX];
    int  played;
    int  favorite;
    long long position_ticks;
} MarkResult;

void api_init(ApiCtx *ctx, const Settings *s);
void api_clear_auth(ApiCtx *ctx);
void api_set_conn(ApiCtx *ctx, const PfConnConfig *conn);

PfResult api_public_info(ApiCtx *ctx, char *err, size_t errcap);
PfResult api_authenticate(ApiCtx *ctx, char *err, size_t errcap);
PfResult api_home(ApiCtx *ctx, HomeData *out, unsigned flags, char *err, size_t errcap);
PfResult api_list(ApiCtx *ctx, const char *parent_id, int recursive,
                  const char *include_types, const char *search,
                  int start, int limit, int sort_mode, int filter_mode,
                  ListData *out, char *err, size_t errcap);
/* Global search across every supported library.  An empty parent_id searches
 * all libraries; a library id scopes it (the old per-library search).  Uses
 * /Users/{id}/Items rather than /Search/Hints so the results carry real Item
 * fields, artwork tags and UserData. */
PfResult api_search(ApiCtx *ctx, const char *query, const char *parent_id,
                    int start, int limit, SearchData *out,
                    char *err, size_t errcap);
PfResult api_detail(ApiCtx *ctx, const char *item_id, ItemDetail *out,
                    char *err, size_t errcap);
/* The episode a "Play next" press should start, matching Jellyfin: the series
 * next-up episode, or the first episode in season order when there is none.
 * PF_E_NOTFOUND means there is nothing to play. */
PfResult api_play_next(ApiCtx *ctx, const char *item_id, int item_type, Item *out,
                       char *err, size_t errcap);
/* Next episode after `item_id`: resolved from the series episode list, so it
 * does not depend on the just-finished episode's watched state. */
PfResult api_next_episode(ApiCtx *ctx, const char *item_id,
                          const char *season_id, const char *series_id,
                          Item *out, char *err, size_t errcap);
/* Chapters of an item (`Fields=Chapters`), used when the player was opened
 * without visiting the detail page.  Zero chapters is not an error. */
PfResult api_chapters(ApiCtx *ctx, const char *item_id, Chapter *out, int cap,
                      int *count, char *err, size_t errcap);
/* Jellyfin MediaSegments: intro/outro/recap ranges.  Servers without the
 * feature (or an item without segments) answer 404 and yield zero segments. */
PfResult api_media_segments(ApiCtx *ctx, const char *item_id, PfSegment *out,
                            int cap, int *count, char *err, size_t errcap);
/* Asks PlaybackInfo for a PSP-compatible stream (H.264/AAC, 480x272) and
 * returns the URL / play session the player will read. */
PfResult api_playback_info(ApiCtx *ctx, const Item *item, int bitrate_kbps,
                           long long start_ticks, int audio_stream,
                           int sub_stream, const char *play_session_id,
                           PfPlaybackSource *out, char *err, size_t errcap);
/* Audio-only PlaybackInfo: asks for an MP3 stream the PSP can decode, and
 * falls back to a direct MP3 file when the server already has one. */
PfResult api_audio_playback_info(ApiCtx *ctx, const Item *item,
                                 long long start_ticks, PfPlaybackSource *out,
                                 char *err, size_t errcap);
/* Artist pages: the album list and the most-played tracks. */
PfResult api_artist_albums(ApiCtx *ctx, const char *artist_id, int start,
                           int limit, ListData *out, char *err, size_t errcap);
PfResult api_artist_tracks(ApiCtx *ctx, const char *artist_id, int limit,
                           ListData *out, char *err, size_t errcap);
/* Jellyfin's /Items/{id}/InstantMix. */
PfResult api_instant_mix(ApiCtx *ctx, const char *item_id, int limit,
                         ListData *out, char *err, size_t errcap);
/* /Audio/{id}/Lyrics; timed and plain responses are both accepted. */
PfResult api_lyrics(ApiCtx *ctx, const char *item_id, PfLyrics *out,
                    char *err, size_t errcap);
/* The item's theme song, if the server has one (ThemeMedia/ThemeSongs). */
PfResult api_theme_song(ApiCtx *ctx, const char *item_id, Item *out,
                        char *err, size_t errcap);
/* Server playlists (GET /Items?IncludeItemTypes=Playlist and /Playlists/...). */
PfResult api_playlist_list(ApiCtx *ctx, ListData *out, char *err, size_t errcap);
PfResult api_playlist_items(ApiCtx *ctx, const char *playlist_id, ListData *out,
                            char *err, size_t errcap);
PfResult api_playlist_create(ApiCtx *ctx, const char *name, const char *item_id,
                             char *out_id, size_t idcap, char *err,
                             size_t errcap);
PfResult api_playlist_rename(ApiCtx *ctx, const char *playlist_id,
                             const char *name, char *err, size_t errcap);
PfResult api_playlist_delete(ApiCtx *ctx, const char *playlist_id, char *err,
                             size_t errcap);
PfResult api_playlist_add(ApiCtx *ctx, const char *playlist_id,
                          const char *item_id, char *err, size_t errcap);
PfResult api_playlist_remove(ApiCtx *ctx, const char *playlist_id,
                             const char *entry_id, char *err, size_t errcap);
/* Reports start/progress/stop to Jellyfin's Sessions/Playing endpoints. */
PfResult api_report_playback(ApiCtx *ctx, const PfPlaybackReport *report,
                             char *err, size_t errcap);
PfResult api_set_played(ApiCtx *ctx, const char *item_id, int played,
                        MarkResult *out, char *err, size_t errcap);
PfResult api_set_favorite(ApiCtx *ctx, const char *item_id, int favorite,
                          MarkResult *out, char *err, size_t errcap);
/* Downloads `size` bytes from Jellyfin's Playback/BitrateTest endpoint.  When
 * an older/other server has no such endpoint, falls back to a bounded fetch of
 * `fallback_item_id`'s Download endpoint and sets `fallback_used`.  `cap` must
 * be at least `size`. */
PfResult api_bandwidth_test(ApiCtx *ctx, const char *fallback_item_id,
                            int size, uint8_t *out, size_t cap,
                            size_t *out_len, int *fallback_used,
                            char *err, size_t errcap);

/* GET a server path (playlist, init segment, media segment) into memory. */
PfResult api_fetch_path(ApiCtx *ctx, const char *path, uint8_t *out, size_t cap,
                        size_t *out_len, char *err, size_t errcap);

/* Same, but keeps the first `cap` bytes of a larger body (playlists).
 * `truncated` tells whether the body was cut at `cap`. */
PfResult api_fetch_path_prefix(ApiCtx *ctx, const char *path, uint8_t *out,
                               size_t cap, size_t *out_len, int *truncated,
                               char *err, size_t errcap);

/* Streams a media playlist into a bounded PfHlsWindow, discarding the entries
 * before `win->skip_index`/`win->skip_ms` without storing them. */
PfResult api_fetch_playlist_window(ApiCtx *ctx, const char *path,
                                   PfHlsWindow *win, char *err, size_t errcap);

PfResult api_fetch_image(ApiCtx *ctx, const char *item_id, int backdrop,
                         const char *tag, uint8_t *out, size_t cap,
                         size_t *out_len, char *err, size_t errcap);
void     api_image_path(const ApiCtx *ctx, const char *item_id, int backdrop,
                        const char *tag, char *buf, size_t cap);

#endif
