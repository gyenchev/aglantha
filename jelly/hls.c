/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "jelly/hls.h"

/* Longest playlist line we keep: Jellyfin's segment URIs repeat the full
 * transcode query string, so the line buffer matches the URI limit.  Longer
 * lines are truncated, but the rest of the line is still skipped so it cannot
 * be mistaken for the next entry. */
#define HLS_LINE_MAX PF_HLS_URI_MAX

int pf_hls_variant(const char *text, char *buf, size_t cap)
{
    const char *p = text;
    char line[HLS_LINE_MAX];
    int want = 0;
    if (!text || !buf || cap == 0) return 0;
    buf[0] = 0;
    while (pf_line_next(&p, line, sizeof(line))) {
        if (!strncmp(line, "#EXT-X-STREAM-INF", 17)) { want = 1; continue; }
        if (line[0] == '#') continue;
        if (want && line[0]) {
            pf_strlcpy(buf, line, cap);
            return 1;
        }
    }
    return 0;
}

int pf_hls_media(const char *text, PfHlsMedia *out)
{
    const char *p = text;
    char line[HLS_LINE_MAX];
    int pending_ms = 0;
    if (!text || !out) return 0;
    memset(out, 0, sizeof(*out));
    while (pf_line_next(&p, line, sizeof(line))) {
        if (!strncmp(line, "#EXTINF:", 8)) {
            long long ms = 0;
            pf_extinf_ms(line, &ms);
            pending_ms = (int)ms;
            continue;
        }
        if (!strncmp(line, "#EXT-X-MAP:", 11)) {
            const char *q = strstr(line, "URI=\"");
            if (q) {
                q += 5;
                {
                    size_t n = 0;
                    while (q[n] && q[n] != '"' && n + 1 < sizeof(out->init_uri)) n++;
                    memcpy(out->init_uri, q, n);
                    out->init_uri[n] = 0;
                }
            }
            continue;
        }
        if (line[0] == '#') continue;
        if (line[0] && !out->segment_uri[0]) {
            pf_strlcpy(out->segment_uri, line, sizeof(out->segment_uri));
            out->segment_ms = pending_ms;
        }
        if (line[0]) out->count++;
    }
    return out->segment_uri[0] != 0;
}

int pf_hls_segment_at(const char *text, int index, char *uri, size_t cap,
                      int *ms)
{
    const char *p = text;
    char line[HLS_LINE_MAX];
    int pending = 0, seen = 0;
    if (uri && cap) uri[0] = 0;
    if (!text || index < 0) return 0;
    while (pf_line_next(&p, line, sizeof(line))) {
        if (!strncmp(line, "#EXTINF:", 8)) {
            long long dur_ms = 0;
            pf_extinf_ms(line, &dur_ms);
            pending = (int)dur_ms;
            continue;
        }
        if (line[0] == '#') continue;
        if (!line[0]) continue;
        if (seen++ == index) {
            if (uri) pf_strlcpy(uri, line, cap);
            if (ms) *ms = pending;
            return 1;
        }
    }
    return 0;
}

void pf_hls_cursor_init(PfHlsCursor *c, const char *text)
{
    if (!c) return;
    c->p = text ? text : "";
    c->pending_ms = 0;
}

int pf_hls_cursor_next(PfHlsCursor *c, char *uri, size_t cap, int *ms)
{
    char line[HLS_LINE_MAX];
    if (!c) return 0;
    if (uri && cap) uri[0] = 0;
    while (pf_line_next(&c->p, line, sizeof(line))) {
        if (!strncmp(line, "#EXTINF:", 8)) {
            long long dur_ms = 0;
            pf_extinf_ms(line, &dur_ms);
            c->pending_ms = (int)dur_ms;
            continue;
        }
        if (line[0] == '#') continue;
        if (!line[0]) continue;
        if (uri) pf_strlcpy(uri, line, cap);
        if (ms) *ms = c->pending_ms;
        c->pending_ms = 0;
        return 1;
    }
    return 0;
}

int pf_hls_has_endlist(const char *text)
{
    return text && strstr(text, "#EXT-X-ENDLIST") != NULL;
}

void pf_hls_window_init(PfHlsWindow *w, char *arena, size_t cap,
                        int skip_index, int skip_ms)
{
    if (!w) return;
    memset(w, 0, sizeof(*w));
    w->arena = arena;
    w->arena_cap = cap;
    w->first_index = -1;
    w->next_index = -1;
    w->skip_index = skip_index;
    w->skip_ms = skip_ms;
}

int pf_hls_window_line(PfHlsWindow *w, const char *line)
{
    int seg_ms;
    size_t n;

    if (!w || !line) return 1;
    if (!strncmp(line, "#EXTINF:", 8)) {
        long long ms = 0;
        pf_extinf_ms(line, &ms);
        w->pending_ms = (int)ms;
        return 1;
    }
    if (!strncmp(line, "#EXT-X-MAP:", 11)) {
        const char *q = strstr(line, "URI=\"");
        if (q) {
            size_t m = 0;
            q += 5;
            while (q[m] && q[m] != '"' && m + 1 < sizeof(w->init_uri)) m++;
            memcpy(w->init_uri, q, m);
            w->init_uri[m] = 0;
        }
        return 1;
    }
    if (!strncmp(line, "#EXT-X-ENDLIST", 14)) {
        w->end = 1;
        return 1;
    }
    if (line[0] == '#' || !line[0]) return 1;

    seg_ms = w->pending_ms > 0 ? w->pending_ms : 3000;
    w->pending_ms = 0;

    if (w->skip_index >= 0 && w->index < w->skip_index) {
        w->index++;
        w->acc_ms += seg_ms;
        return 1;
    }
    if (w->skip_ms >= 0) {
        if (w->acc_ms + seg_ms <= w->skip_ms) {
            w->index++;
            w->acc_ms += seg_ms;
            return 1;
        }
        w->skip_ms = -1;   /* the resume point is inside this segment */
    }

    n = strlen(line);
    if (w->count >= PF_HLS_WINDOW_MAX ||
        w->arena_len + n + 1 > w->arena_cap)
        return 0;

    if (w->first_index < 0) {
        w->first_index = w->index;
        w->start_ms = w->acc_ms;
    }
    w->off[w->count] = (uint32_t)w->arena_len;
    memcpy(w->arena + w->arena_len, line, n + 1);
    w->arena_len += n + 1;
    w->ms[w->count] = (uint16_t)(seg_ms > 60000 ? 60000 : seg_ms);
    w->count++;
    w->index++;
    w->acc_ms += seg_ms;
    w->next_index = w->index;
    return 1;
}

const char *pf_hls_window_uri(const PfHlsWindow *w, int i)
{
    if (!w || i < 0 || i >= w->count) return NULL;
    return w->arena + w->off[i];
}

void pf_hls_resolve(const char *base, const char *uri, char *out, size_t cap)
{
    pf_url_resolve(base, uri, out, cap);
}
