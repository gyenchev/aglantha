/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Minimal HLS playlist reading for the player: Jellyfin's fMP4 segments fit the
 * decoder window model (one init segment + whole segments per request). */
#ifndef JELLY_HLS_H
#define JELLY_HLS_H

#include "base/base.h"

/* Jellyfin repeats the whole transcode query string on every segment URI;
 * those URIs are commonly 700-900 bytes. */
#define PF_HLS_URI_MAX 4096
#define PF_HLS_WINDOW_MAX 1024

typedef struct PfHlsMedia {
    char init_uri[PF_HLS_URI_MAX];     /* EXT-X-MAP, may be empty */
    char segment_uri[PF_HLS_URI_MAX];  /* first media segment */
    int  segment_ms;                   /* EXTINF of that segment */
    int  count;                        /* number of segments listed */
} PfHlsMedia;

/* Extracts the first variant URI from a master playlist. */
int pf_hls_variant(const char *text, char *buf, size_t cap);

/* Extracts the init map and the first media segment (with its EXTINF). */
int pf_hls_media(const char *text, PfHlsMedia *out);

/* URI of the index-th media segment (0-based) and its EXTINF duration. */
int pf_hls_segment_at(const char *text, int index, char *uri, size_t cap,
                      int *ms);

/* Sequential reader for a long media playlist.  The cursor points into the
 * text, which must stay valid while it is used. */
typedef struct PfHlsCursor {
    const char *p;
    int pending_ms;
} PfHlsCursor;

void pf_hls_cursor_init(PfHlsCursor *c, const char *text);
int  pf_hls_cursor_next(PfHlsCursor *c, char *uri, size_t cap, int *ms);

/* Bounded window over an arbitrarily long media playlist.  The caller owns
 * the arena; pf_hls_window_line() copies only the URIs that are kept, so a
 * feature-length VOD playlist never needs to be held in RAM.
 *
 * skip_index >= 0 skips that many segments; skip_ms >= 0 skips media time
 * instead (used to resume).  Pass -1 for the unused mode. */
typedef struct PfHlsWindow {
    char     *arena;
    size_t    arena_cap;
    size_t    arena_len;
    uint32_t  off[PF_HLS_WINDOW_MAX];
    uint16_t  ms[PF_HLS_WINDOW_MAX];
    int       count;
    int       first_index;   /* playlist index of entry 0, -1 if none */
    int       next_index;    /* first index after the window */
    int       end;           /* EXT-X-ENDLIST was seen */
    char      init_uri[PF_HLS_URI_MAX];

    int       pending_ms;
    int       index;
    int       acc_ms;
    int       skip_index;
    int       skip_ms;
    int       start_ms;      /* media time before entry 0 */
} PfHlsWindow;

void pf_hls_window_init(PfHlsWindow *w, char *arena, size_t cap,
                        int skip_index, int skip_ms);
/* Feed one playlist line.  Returns 0 when the window is full and reading
 * should stop; the caller still considers the fetch successful. */
int  pf_hls_window_line(PfHlsWindow *w, const char *line);
const char *pf_hls_window_uri(const PfHlsWindow *w, int i);

/* True when the playlist explicitly marks the end of the media.  Exhausting a
 * truncated or partially fetched playlist is not a normal end. */
int  pf_hls_has_endlist(const char *text);

/* Resolves a playlist-relative URI against the playlist URL.  The base may be
 * an absolute URL or a server path such as /videos/<id>/master.m3u8. */
void pf_hls_resolve(const char *base, const char *uri, char *out, size_t cap);

#endif
