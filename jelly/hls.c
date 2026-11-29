/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "jelly/hls.h"

/* Longest playlist line we keep: Jellyfin's segment URIs repeat the full
 * transcode query string.  Longer lines are truncated, but the rest of the
 * line is still skipped so it cannot be mistaken for the next entry. */
#define HLS_LINE_MAX 2048

static int line_next(const char **p, char *line, size_t cap)
{
    const char *s = *p;
    size_t n = 0;
    if (!*s) return 0;
    while (*s && *s != '\n' && *s != '\r') {
        if (n + 1 < cap) line[n++] = *s;
        s++;
    }
    while (*s == '\r' || *s == '\n') s++;
    line[n] = 0;
    *p = s;
    return 1;
}

int pf_hls_variant(const char *text, char *buf, size_t cap)
{
    const char *p = text;
    char line[HLS_LINE_MAX];
    int want = 0;
    if (!text || !buf || cap == 0) return 0;
    buf[0] = 0;
    while (line_next(&p, line, sizeof(line))) {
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
    while (line_next(&p, line, sizeof(line))) {
        if (!strncmp(line, "#EXTINF:", 8)) {
            const char *v = line + 8;
            double sec = 0;
            int intpart = 0, frac = 0, fraclen = 0;
            while (*v >= '0' && *v <= '9') intpart = intpart * 10 + (*v++ - '0');
            if (*v == '.') {
                v++;
                while (*v >= '0' && *v <= '9' && fraclen < 3) {
                    frac = frac * 10 + (*v++ - '0');
                    fraclen++;
                }
            }
            while (fraclen < 3) { frac *= 10; fraclen++; }
            sec = intpart + frac / 1000.0;
            pending_ms = (int)(sec * 1000.0);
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
    while (line_next(&p, line, sizeof(line))) {
        if (!strncmp(line, "#EXTINF:", 8)) {
            int i = 8, intpart = 0, frac = 0, n = 0;
            while (line[i] >= '0' && line[i] <= '9') intpart = intpart * 10 + (line[i++] - '0');
            if (line[i] == '.') {
                i++;
                while (line[i] >= '0' && line[i] <= '9' && n < 3) {
                    frac = frac * 10 + (line[i++] - '0');
                    n++;
                }
            }
            while (n++ < 3) frac *= 10;
            pending = intpart * 1000 + frac;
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
    while (line_next(&c->p, line, sizeof(line))) {
        if (!strncmp(line, "#EXTINF:", 8)) {
            const char *v = line + 8;
            int intpart = 0, frac = 0, fraclen = 0;
            while (*v >= '0' && *v <= '9') intpart = intpart * 10 + (*v++ - '0');
            if (*v == '.') {
                v++;
                while (*v >= '0' && *v <= '9' && fraclen < 3) {
                    frac = frac * 10 + (*v++ - '0');
                    fraclen++;
                }
            }
            while (fraclen++ < 3) frac *= 10;
            c->pending_ms = intpart * 1000 + frac;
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

static int extinf_ms(const char *line)
{
    const char *v = line + 8;
    int intpart = 0, frac = 0, fraclen = 0;
    while (*v >= '0' && *v <= '9') intpart = intpart * 10 + (*v++ - '0');
    if (*v == '.') {
        v++;
        while (*v >= '0' && *v <= '9' && fraclen < 3) {
            frac = frac * 10 + (*v++ - '0');
            fraclen++;
        }
    }
    while (fraclen++ < 3) frac *= 10;
    return intpart * 1000 + frac;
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
        w->pending_ms = extinf_ms(line);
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

static void resolve_path(const char *base, const char *uri, char *out,
                         size_t cap)
{
    const char *slash;
    size_t dir_len;
    if (uri[0] == '/') {
        pf_strlcpy(out, uri, cap);
        return;
    }
    slash = strrchr(base, '/');
    if (!slash) { pf_strlcpy(out, uri, cap); return; }
    dir_len = (size_t)(slash - base) + 1;
    if (dir_len >= cap) dir_len = cap - 1;
    memcpy(out, base, dir_len);
    pf_strlcpy(out + dir_len, uri, cap - dir_len);
}

void pf_hls_resolve(const char *base, const char *uri, char *out, size_t cap)
{
    const char *scheme, *host_end, *slice;
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!uri || !uri[0]) return;
    if (!strncmp(uri, "http://", 7) || !strncmp(uri, "https://", 8)) {
        pf_strlcpy(out, uri, cap);
        return;
    }
    if (!base || !base[0]) { pf_strlcpy(out, uri, cap); return; }
    scheme = strstr(base, "://");
    if (!scheme) {
        resolve_path(base, uri, out, cap);
        return;
    }
    host_end = scheme + 3;
    slice = strchr(host_end, '/');
    if (uri[0] == '/') {
        size_t host_len = slice ? (size_t)(slice - base) : strlen(base);
        if (host_len >= cap) host_len = cap - 1;
        memcpy(out, base, host_len);
        pf_strlcpy(out + host_len, uri, cap - host_len);
        return;
    }
    slice = strrchr(host_end, '/');
    if (!slice) {
        pf_strlcpy(out, base, cap);
        pf_strlcat(out, "/", cap);
        pf_strlcat(out, uri, cap);
        return;
    }
    {
        size_t dir_len = (size_t)(slice - base) + 1;
        if (dir_len >= cap) dir_len = cap - 1;
        memcpy(out, base, dir_len);
        pf_strlcpy(out + dir_len, uri, cap - dir_len);
    }
}
