/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "jelly/subtitle.h"

#include <stdlib.h>
#include <string.h>

static int sub_digit(char c)
{
    return c >= '0' && c <= '9';
}

static long long parse_timestamp(const char *s, const char *e)
{
    long long parts[3] = { 0, 0, 0 };
    long long ms = 0;
    int part = 0, digits = 0, frac = 0;

    while (s < e && (*s == ' ' || *s == '\t')) s++;
    while (s < e) {
        char c = *s;
        if (sub_digit(c)) {
            parts[part] = parts[part] * 10 + (c - '0');
            digits = 1;
            s++;
        } else if (c == ':' && part < 2) {
            part++;
            digits = 0;
            s++;
        } else if ((c == ',' || c == '.') && part < 3) {
            s++;
            break;
        } else {
            break;
        }
    }
    if (!digits) return -1;
    while (s < e && frac < 3 && sub_digit(*s)) {
        ms = ms * 10 + (*s - '0');
        frac++;
        s++;
    }
    while (frac < 3) {
        ms *= 10;
        frac++;
    }
    if (part == 2)
        return parts[0] * 3600000LL + parts[1] * 60000LL + parts[2] * 1000LL + ms;
    if (part == 1)
        return parts[0] * 60000LL + parts[1] * 1000LL + ms;
    return parts[0] * 1000LL + ms;
}

static const char *find_arrow(const char *s, const char *e)
{
    while (s + 2 < e) {
        if (s[0] == '-' && s[1] == '-' && s[2] == '>') return s;
        s++;
    }
    return NULL;
}

static int parse_timing(const char *s, const char *e, long long *start,
                        long long *end)
{
    const char *arrow = find_arrow(s, e);
    long long a, b;
    if (!arrow) return 0;
    a = parse_timestamp(s, arrow);
    b = parse_timestamp(arrow + 3, e);
    if (a < 0 || b < 0) return 0;
    *start = a;
    *end = b;
    return 1;
}

static int line_is_blank(const char *s, const char *e)
{
    while (s < e) {
        if (*s != ' ' && *s != '\t' && *s != '\r') return 0;
        s++;
    }
    return 1;
}

static void text_put(PfSubtitle *st, uint32_t *out, char c)
{
    if (*out + 1 < st->text_cap) st->text[(*out)++] = c;
}

static void append_line(PfSubtitle *st, const char *s, const char *e,
                        uint32_t cue_start)
{
    uint32_t before = st->text_len;
    uint32_t start, out;
    int wrapped = st->text_len > cue_start;

    if (wrapped) {
        if (st->text_len + 1 >= st->text_cap) return;
        st->text[st->text_len++] = '\n';
    }
    start = st->text_len;
    out = start;

    while (s < e) {
        char c = *s;
        if (c == '{') {
            const char *q = s + 1;
            while (q < e && *q != '}') q++;
            s = q < e ? q + 1 : s + 1;
            continue;
        }
        if (c == '<') {
            const char *q = s + 1;
            while (q < e && *q != '>') q++;
            s = q < e ? q + 1 : s + 1;
            continue;
        }
        if (c == '\\' && s + 1 < e) {
            char n = s[1];
            if (n == 'N' || n == 'n') {
                text_put(st, &out, '\n');
                s += 2;
                continue;
            }
            if (n == 'h') {
                text_put(st, &out, ' ');
                s += 2;
                continue;
            }
        }
        if (c == '&') {
            if (e - s >= 5 && !strncmp(s, "&amp;", 5)) {
                text_put(st, &out, '&');
                s += 5;
                continue;
            }
            if (e - s >= 4 && !strncmp(s, "&lt;", 4)) {
                text_put(st, &out, '<');
                s += 4;
                continue;
            }
            if (e - s >= 4 && !strncmp(s, "&gt;", 4)) {
                text_put(st, &out, '>');
                s += 4;
                continue;
            }
            if (e - s >= 6 && !strncmp(s, "&quot;", 6)) {
                text_put(st, &out, '"');
                s += 6;
                continue;
            }
            if (e - s >= 5 && !strncmp(s, "&#39;", 5)) {
                text_put(st, &out, '\'');
                s += 5;
                continue;
            }
            if (e - s >= 6 && !strncmp(s, "&nbsp;", 6)) {
                text_put(st, &out, ' ');
                s += 6;
                continue;
            }
        }
        if (c != '\r') text_put(st, &out, c);
        s++;
    }

    /* Trim spaces and empty line breaks at both ends. */
    while (start < out && (st->text[start] == ' ' || st->text[start] == '\t' ||
                           st->text[start] == '\n'))
        start++;
    while (out > start && (st->text[out - 1] == ' ' || st->text[out - 1] == '\t' ||
                           st->text[out - 1] == '\n'))
        out--;
    if (out == start) {
        st->text_len = before;
        return;
    }
    if (start > (wrapped ? before + 1 : before))
        memmove(st->text + (wrapped ? before + 1 : before), st->text + start,
                out - start);
    st->text_len = (wrapped ? before + 1 : before) + (out - start);
}

static void flush_cue(PfSubtitle *st, int *count, int *active,
                      long long *start, long long *end, uint32_t *text_start)
{
    uint32_t len;
    if (!*active) return;
    *active = 0;
    len = st->text_len - *text_start;
    if (len == 0 || *count >= PF_SUB_MAX_CUES) return;
    if (st->text_len + 1 >= st->text_cap) return;
    st->text[st->text_len] = 0;
    st->cues[*count].start_ms = *start;
    st->cues[*count].end_ms = *end > *start ? *end : *start + 3000;
    st->cues[*count].text_off = *text_start;
    st->cues[*count].text_len = len;
    (*count)++;
    st->text_len++;
    *text_start = st->text_len;
}

void pf_subtitle_init(PfSubtitle *st)
{
    if (!st) return;
    memset(st, 0, sizeof(*st));
}

void pf_subtitle_free(PfSubtitle *st)
{
    if (!st) return;
    free(st->cues);
    free(st->text);
    memset(st, 0, sizeof(*st));
}

PfResult pf_subtitle_parse(PfSubtitle *st, const char *data, size_t len)
{
    const char *p, *end;
    long long cue_start = 0, cue_end = 0;
    uint32_t text_start = 0;
    int active = 0, count = 0, capacity = 0;

    if (!st || !data) return PF_E_ARG;
    pf_subtitle_free(st);
    if (len == 0) return PF_E_PARSE;

    p = data;
    end = data + len;
    while (p < end) {
        const char *eol = p;
        while (eol < end && *eol != '\n') eol++;
        if (find_arrow(p, eol)) capacity++;
        p = eol < end ? eol + 1 : end;
    }
    if (capacity <= 0) return PF_E_PARSE;
    if (capacity > PF_SUB_MAX_CUES) capacity = PF_SUB_MAX_CUES;

    st->cues = (PfSubtitleCue *)calloc((size_t)capacity, sizeof(*st->cues));
    st->text = (char *)malloc(len + 2);
    if (!st->cues || !st->text) {
        pf_subtitle_free(st);
        return PF_E_MEM;
    }
    st->text_cap = (uint32_t)(len + 2);
    st->text_len = 0;

    p = data;
    count = 0;
    active = 0;
    text_start = 0;
    st->text_len = 0;
    while (p < end) {
        const char *line = p;
        const char *eol = p;
        const char *line_end;
        while (eol < end && *eol != '\n') eol++;
        line_end = eol;
        if (line_end > line && line_end[-1] == '\r') line_end--;
        p = eol < end ? eol + 1 : end;

        if (parse_timing(line, line_end, &cue_start, &cue_end)) {
            flush_cue(st, &count, &active, &cue_start, &cue_end, &text_start);
            text_start = st->text_len;
            active = 1;
            continue;
        }
        if (!active) continue;
        if (line_is_blank(line, line_end)) {
            flush_cue(st, &count, &active, &cue_start, &cue_end, &text_start);
            text_start = st->text_len;
            continue;
        }
        append_line(st, line, line_end, text_start);
    }
    flush_cue(st, &count, &active, &cue_start, &cue_end, &text_start);
    st->count = count;
    if (count <= 0) {
        pf_subtitle_free(st);
        return PF_E_PARSE;
    }
    return PF_OK;
}

const char *pf_subtitle_active(const PfSubtitle *st, long long pos_ms,
                               int delay_ms)
{
    const char *best = NULL;
    long long best_start = -1;
    int i;
    if (!st || !st->cues || st->count <= 0) return NULL;
    pos_ms -= delay_ms;
    for (i = 0; i < st->count; i++) {
        const PfSubtitleCue *c = &st->cues[i];
        if (pos_ms < c->start_ms || pos_ms >= c->end_ms) continue;
        if (c->start_ms >= best_start && st->text[c->text_off]) {
            best = st->text + c->text_off;
            best_start = c->start_ms;
        }
    }
    return best;
}
