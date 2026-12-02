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

/* ---------------------------------------------------------------- colors */

static uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static int ci_prefix(const char *s, const char *e, const char *prefix)
{
    while (*prefix) {
        char c;
        if (s >= e) return 0;
        c = *s++;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != *prefix++) return 0;
    }
    return 1;
}

static uint8_t style_add(PfSubtitle *st, uint16_t color)
{
    int i;
    for (i = 1; i < st->palette_count; i++)
        if (st->palette[i] == color) return (uint8_t)i;
    if (st->palette_count < (int)PF_ARRAY_LEN(st->palette)) {
        st->palette[st->palette_count] = color;
        return (uint8_t)st->palette_count++;
    }
    return 0;
}

static void style_ensure(PfSubtitle *st)
{
    if (st->style) return;
    st->style = (uint8_t *)calloc(st->text_cap, 1);
}

static int parse_color(const char *s, const char *e, uint16_t *out)
{
    static const struct {
        const char *name;
        uint8_t r, g, b;
    } named[] = {
        { "white", 255, 255, 255 }, { "black", 0, 0, 0 },
        { "red", 255, 0, 0 },       { "green", 0, 128, 0 },
        { "lime", 0, 255, 0 },      { "blue", 0, 0, 255 },
        { "yellow", 255, 255, 0 },  { "cyan", 0, 255, 255 },
        { "aqua", 0, 255, 255 },    { "magenta", 255, 0, 255 },
        { "fuchsia", 255, 0, 255 }, { "gray", 128, 128, 128 },
        { "grey", 128, 128, 128 },  { "silver", 192, 192, 192 },
        { "orange", 255, 165, 0 }
    };
    uint32_t v = 0;
    int n = 0;
    size_t i;
    if (s < e && *s == '#') {
        s++;
        while (s < e && n < 6) {
            int h = pf_hex_nibble(*s);
            if (h < 0) break;
            v = (v << 4) | (uint32_t)h;
            n++;
            s++;
        }
        if (n == 3) {
            uint8_t r = (uint8_t)((v >> 8) & 0xF);
            uint8_t g = (uint8_t)((v >> 4) & 0xF);
            uint8_t b = (uint8_t)(v & 0xF);
            *out = rgb565((uint8_t)(r * 17), (uint8_t)(g * 17),
                          (uint8_t)(b * 17));
        } else if (n == 6) {
            *out = rgb565((uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v);
        } else {
            return 0;
        }
        return 1;
    }
    while (s < e && *s == ' ') s++;
    while (e > s && (e[-1] == ' ' || e[-1] == '"' || e[-1] == '\'')) e--;
    for (i = 0; i < PF_ARRAY_LEN(named); i++) {
        size_t len = strlen(named[i].name);
        if ((size_t)(e - s) == len && ci_prefix(s, e, named[i].name)) {
            *out = rgb565(named[i].r, named[i].g, named[i].b);
            return 1;
        }
    }
    return 0;
}

/* ASS override tags inside { }: colours, \b/\i/\u, \r and \anN. */
static void parse_ass_tag(PfSubtitle *st, const char *s, const char *e,
                          uint8_t *cur, uint8_t *align)
{
    while (s < e) {
        if (*s != '\\') { s++; continue; }
        s++;
        if (s >= e) break;
        if (*s == 'r' || *s == 'R') { *cur = 0; s++; continue; }
        if (*s == 'b' || *s == 'B') {
            int on = (s + 1 < e && s[1] != '0');
            if (on) *cur |= PF_STYLE_BOLD;
            else *cur &= (uint8_t)~PF_STYLE_BOLD;
            while (s < e && *s != '\\') s++;
            continue;
        }
        if (*s == 'i' || *s == 'I') {
            int on = (s + 1 < e && s[1] != '0');
            if (on) *cur |= PF_STYLE_ITALIC;
            else *cur &= (uint8_t)~PF_STYLE_ITALIC;
            while (s < e && *s != '\\') s++;
            continue;
        }
        if (*s == 'u' || *s == 'U') {
            int on = (s + 1 < e && s[1] != '0');
            if (on) *cur |= PF_STYLE_UNDERLINE;
            else *cur &= (uint8_t)~PF_STYLE_UNDERLINE;
            while (s < e && *s != '\\') s++;
            continue;
        }
        if ((*s == 'a' || *s == 'A') && s + 2 < e &&
            (s[1] == 'n' || s[1] == 'N') && s[2] >= '1' && s[2] <= '9' &&
            align) {
            int n = s[2] - '0';
            *align = (uint8_t)(n >= 7 ? PF_SUB_ALIGN_TOP
                            : n >= 4 ? PF_SUB_ALIGN_MIDDLE
                                     : PF_SUB_ALIGN_BOTTOM);
            s += 3;
            continue;
        }
        if (*s == '1' && s + 1 < e && (s[1] == 'c' || s[1] == 'C')) s++;
        if (*s == 'c' || *s == 'C') {
            s++;
            if (s < e && *s == '&' && s + 1 < e &&
                (s[1] == 'H' || s[1] == 'h')) {
                uint32_t v = 0;
                int n = 0;
                const char *q = s + 2;
                while (q < e && n < 8) {
                    int h = pf_hex_nibble(*q);
                    if (h < 0) break;
                    v = (v << 4) | (uint32_t)h;
                    n++;
                    q++;
                }
                if (n >= 6) {
                    style_ensure(st);
                    *cur = (uint8_t)((*cur & (uint8_t)~PF_STYLE_COLOR_MASK) |
                                     style_add(st, rgb565((uint8_t)(v & 0xFF),
                                                          (uint8_t)((v >> 8) & 0xFF),
                                                          (uint8_t)((v >> 16) & 0xFF))));
                } else {
                    *cur &= (uint8_t)~PF_STYLE_COLOR_MASK;
                }
                s = q;
            } else {
                *cur &= (uint8_t)~PF_STYLE_COLOR_MASK;
            }
            continue;
        }
        while (s < e && *s != '\\') s++;
    }
}

/* HTML tags: <font color="...">, <b>, <i>, <u> and their closers. */
static void parse_html_tag(PfSubtitle *st, const char *s, const char *e,
                           uint8_t *cur)
{
    const char *p;
    if (e - s >= 5 && ci_prefix(s, e, "/font")) {
        *cur &= (uint8_t)~PF_STYLE_COLOR_MASK;
        return;
    }
    if (e - s >= 2 && ci_prefix(s, e, "/b")) {
        *cur &= (uint8_t)~PF_STYLE_BOLD;
        return;
    }
    if (e - s >= 2 && ci_prefix(s, e, "/i")) {
        *cur &= (uint8_t)~PF_STYLE_ITALIC;
        return;
    }
    if (e - s >= 2 && ci_prefix(s, e, "/u")) {
        *cur &= (uint8_t)~PF_STYLE_UNDERLINE;
        return;
    }
    if (e - s >= 1 && ci_prefix(s, e, "b")) {
        *cur |= PF_STYLE_BOLD;
        return;
    }
    if (e - s >= 1 && ci_prefix(s, e, "i")) {
        *cur |= PF_STYLE_ITALIC;
        return;
    }
    if (e - s >= 1 && ci_prefix(s, e, "u")) {
        *cur |= PF_STYLE_UNDERLINE;
        return;
    }
    if (e - s < 4 || !ci_prefix(s, e, "font")) return;
    for (p = s + 4; p < e; p++) {
        if (ci_prefix(p, e, "color")) {
            const char *v;
            char quote = 0;
            uint16_t color;
            p += 5;
            while (p < e && (*p == ' ' || *p == '=')) p++;
            if (p < e && (*p == '"' || *p == '\'')) quote = *p++;
            v = p;
            while (p < e && (quote ? *p != quote
                                   : (*p != ' ' && *p != '/' && *p != '>')))
                p++;
            if (parse_color(v, p, &color)) {
                style_ensure(st);
                *cur = (uint8_t)((*cur & (uint8_t)~PF_STYLE_COLOR_MASK) |
                                 style_add(st, color));
            }
            return;
        }
    }
}

/* ------------------------------------------------------------- encodings */

/* Worst case for the CP1251 path: a byte >= 0x80 can map to a code point
 * above U+07FF (0x82 -> U+201A, 0x88 -> U+20AC), which is three UTF-8 bytes.
 * ASCII never grows, so this bounds the whole conversion. */
#define CP1251_MAX_UTF8_BYTES 3

/* --------------------------------------------------------------- parser */

static void text_put(PfSubtitle *st, uint32_t *out, char c, uint8_t style)
{
    if (*out + 1 < st->text_cap) {
        st->text[*out] = c;
        if (st->style) st->style[*out] = style;
        (*out)++;
    }
}

static void append_line(PfSubtitle *st, const char *s, const char *e,
                        uint32_t cue_start, uint8_t *align)
{
    uint32_t before = st->text_len;
    uint32_t start, out;
    int wrapped = st->text_len > cue_start;
    uint8_t cur = 0;

    if (wrapped) {
        if (st->text_len + 1 >= st->text_cap) return;
        if (st->style) st->style[st->text_len] = 0;
        st->text[st->text_len++] = '\n';
    }
    /* Rich-text tags need a style byte for every character of this line, so
     * allocate the map before the first character is written. */
    if (!st->style && (memchr(s, '{', (size_t)(e - s)) ||
                       memchr(s, '<', (size_t)(e - s))))
        style_ensure(st);
    start = st->text_len;
    out = start;

    while (s < e) {
        char c = *s;
        if (c == '{') {
            const char *q = s + 1;
            while (q < e && *q != '}') q++;
            parse_ass_tag(st, s + 1, q < e ? q : e, &cur, align);
            s = q < e ? q + 1 : s + 1;
            continue;
        }
        if (c == '<') {
            const char *q = s + 1;
            while (q < e && *q != '>') q++;
            parse_html_tag(st, s + 1, q < e ? q : e, &cur);
            s = q < e ? q + 1 : s + 1;
            continue;
        }
        if (c == '\\' && s + 1 < e) {
            char n = s[1];
            if (n == 'N' || n == 'n') {
                text_put(st, &out, '\n', cur);
                s += 2;
                continue;
            }
            if (n == 'h') {
                text_put(st, &out, ' ', cur);
                s += 2;
                continue;
            }
        }
        if (c == '&') {
            if (e - s >= 5 && !strncmp(s, "&amp;", 5)) {
                text_put(st, &out, '&', cur);
                s += 5;
                continue;
            }
            if (e - s >= 4 && !strncmp(s, "&lt;", 4)) {
                text_put(st, &out, '<', cur);
                s += 4;
                continue;
            }
            if (e - s >= 4 && !strncmp(s, "&gt;", 4)) {
                text_put(st, &out, '>', cur);
                s += 4;
                continue;
            }
            if (e - s >= 6 && !strncmp(s, "&quot;", 6)) {
                text_put(st, &out, '"', cur);
                s += 6;
                continue;
            }
            if (e - s >= 5 && !strncmp(s, "&#39;", 5)) {
                text_put(st, &out, '\'', cur);
                s += 5;
                continue;
            }
            if (e - s >= 6 && !strncmp(s, "&nbsp;", 6)) {
                text_put(st, &out, ' ', cur);
                s += 6;
                continue;
            }
        }
        if (c != '\r') text_put(st, &out, c, cur);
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
    {
        uint32_t dst = wrapped ? before + 1 : before;
        if (start > dst) {
            memmove(st->text + dst, st->text + start, out - start);
            if (st->style) memmove(st->style + dst, st->style + start, out - start);
        }
        st->text_len = dst + (out - start);
    }
}

static void flush_cue(PfSubtitle *st, int *count, int *active,
                      long long *start, long long *end, uint32_t *text_start,
                      uint8_t align)
{
    uint32_t len;
    if (!*active) return;
    *active = 0;
    len = st->text_len - *text_start;
    if (len == 0 || *count >= PF_SUB_MAX_CUES) return;
    if (st->text_len + 1 >= st->text_cap) return;
    st->text[st->text_len] = 0;
    if (st->style) st->style[st->text_len] = 0;
    st->cues[*count].start_ms = *start;
    st->cues[*count].end_ms = *end > *start ? *end : *start + 3000;
    st->cues[*count].text_off = *text_start;
    st->cues[*count].text_len = len;
    st->cues[*count].align = align;
    (*count)++;
    st->text_len++;
    *text_start = st->text_len;
}

void pf_subtitle_init(PfSubtitle *st)
{
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->palette_count = 1;
}

void pf_subtitle_free(PfSubtitle *st)
{
    if (!st) return;
    free(st->cues);
    free(st->text);
    free(st->style);
    memset(st, 0, sizeof(*st));
    st->palette_count = 1;
}

PfResult pf_subtitle_parse(PfSubtitle *st, const char *data, size_t len)
{
    const char *p, *end;
    long long cue_start = 0, cue_end = 0;
    uint32_t text_start = 0;
    int active = 0, count = 0, capacity = 0;
    uint8_t cue_align = PF_SUB_ALIGN_DEFAULT;
    char *conv = NULL;
    size_t conv_len = 0;
    const char *src;

    if (!st || !data) return PF_E_ARG;
    pf_subtitle_free(st);
    if (len == 0) return PF_E_PARSE;

    src = data;
    /* A UTF-8 BOM is common in SRT files and must not become a glyph. */
    if (len >= 3 && (unsigned char)src[0] == 0xEF &&
        (unsigned char)src[1] == 0xBB && (unsigned char)src[2] == 0xBF) {
        src += 3;
        len -= 3;
    }
    /* Only convert when the bytes are not already UTF-8.  A CP1251 byte can
     * map to a code point above U+07FF, which is three UTF-8 bytes, so the
     * buffer below is the Phase-0 worst case for the converted text. */
    if (!pf_utf8_valid(src, len) &&
        len <= (SIZE_MAX - 1) / CP1251_MAX_UTF8_BYTES) {
        size_t cap = len * CP1251_MAX_UTF8_BYTES + 1;
        conv = (char *)malloc(cap);
        if (conv && pf_cp1251_to_utf8((const uint8_t *)src, len, conv, cap,
                                      &conv_len) == PF_OK) {
            src = conv;
            len = conv_len;
        } else {
            free(conv);
            conv = NULL;
        }
    }

    p = src;
    end = src + len;
    while (p < end) {
        const char *eol = p;
        while (eol < end && *eol != '\n') eol++;
        if (find_arrow(p, eol)) capacity++;
        p = eol < end ? eol + 1 : end;
    }
    if (capacity <= 0) { free(conv); return PF_E_PARSE; }
    if (capacity > PF_SUB_MAX_CUES) capacity = PF_SUB_MAX_CUES;

    st->cues = (PfSubtitleCue *)calloc((size_t)capacity, sizeof(*st->cues));
    st->text = (char *)malloc(len + 2);
    if (!st->cues || !st->text) {
        pf_subtitle_free(st);
        free(conv);
        return PF_E_MEM;
    }
    st->text_cap = (uint32_t)(len + 2);
    st->text_len = 0;
    st->palette_count = 1;

    p = src;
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
            flush_cue(st, &count, &active, &cue_start, &cue_end, &text_start,
                      cue_align);
            text_start = st->text_len;
            cue_align = PF_SUB_ALIGN_DEFAULT;
            active = 1;
            continue;
        }
        if (!active) continue;
        if (line_is_blank(line, line_end)) {
            flush_cue(st, &count, &active, &cue_start, &cue_end, &text_start,
                      cue_align);
            text_start = st->text_len;
            continue;
        }
        append_line(st, line, line_end, text_start, &cue_align);
    }
    flush_cue(st, &count, &active, &cue_start, &cue_end, &text_start,
              cue_align);
    free(conv);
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

int pf_subtitle_active_align(const PfSubtitle *st, long long pos_ms,
                             int delay_ms)
{
    int i, align = PF_SUB_ALIGN_DEFAULT;
    if (!st || !st->cues || st->count <= 0) return align;
    pos_ms -= delay_ms;
    for (i = 0; i < st->count; i++) {
        const PfSubtitleCue *c = &st->cues[i];
        if (pos_ms < c->start_ms || pos_ms >= c->end_ms) continue;
        if (c->align) align = c->align;
    }
    return align;
}
