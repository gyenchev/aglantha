/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "view/text.h"
#include "view/font.h"
#include "view/icons.h"
#include "port/port.h"

static int g_scale_num = 1;
static int g_scale_den = 1;
/* Last persistent UI scale, kept while a subtitle draw borrows the globals. */
static int g_ui_num = 1;
static int g_ui_den = 1;

/* The subtitle renderer switches to its own scale for one draw and restores
 * the UI scale afterwards.  Trimming the glyph cache on those transitions
 * would throw away every UI glyph twice per frame, so only a move between the
 * three persistent UI scales clears the cache. */
static int ui_scale(int num, int den)
{
    return num == den || num * 5 == den * 4 || num * 3 == den * 2;
}

void text_set_scale(int num, int den)
{
    int old_num;
    int old_den;
    if (num <= 0 || den <= 0) return;
    if (num == g_scale_num && den == g_scale_den) return;
    old_num = g_scale_num;
    old_den = g_scale_den;
    g_scale_num = num;
    g_scale_den = den;
    if (ui_scale(num, den)) {
        g_ui_num = num;
        g_ui_den = den;
    }
    port_set_font_smoothing(num != den);
    if (ui_scale(old_num, old_den) && ui_scale(num, den))
        font_cache_trim();
}

void text_get_scale(int *num, int *den)
{
    if (num) *num = g_scale_num;
    if (den) *den = g_scale_den;
}

static int text_scale(int value, int scale)
{
    int v = value * scale * g_scale_num;
    return (v + g_scale_den / 2) / g_scale_den;
}

/* Pixel height to rasterize at for one text scale. */
static int font_px_at(int scale, int num, int den)
{
    int v = (FONT_PIXEL_H * scale * num + den / 2) / den;
    if (v < 7) v = 7;
    if (v > 32) v = 32;
    return v;
}

/* Pixel height to rasterize at for the current text scale. */
static int font_px(int scale)
{
    return font_px_at(scale, g_scale_num, g_scale_den);
}

static int icon_advance_q8(uint32_t cp, int scale)
{
    int icon = ui_icon_index(cp);
    int adv = icon == 6 || icon == 7 ? 25 : UI_ICON_ADVANCE;
    (void)cp;
    return text_scale(adv, scale) * 256;
}

static uint32_t utf8_next(const char **sp)
{
    const unsigned char *s = (const unsigned char *)*sp;
    uint32_t cp;
    if (!*s) return 0;
    if (s[0] < 0x80) { cp = s[0]; *sp += 1; return cp; }
    if ((s[0] & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
        cp = ((uint32_t)(s[0] & 0x1F) << 6) | (s[1] & 0x3F);
        *sp += 2;
        return cp;
    }
    if ((s[0] & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        cp = ((uint32_t)(s[0] & 0x0F) << 12) |
             ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        *sp += 3;
        return cp;
    }
    if ((s[0] & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 &&
        (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        cp = ((uint32_t)(s[0] & 0x07) << 18) |
             ((uint32_t)(s[1] & 0x3F) << 12) |
             ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        *sp += 4;
        return cp;
    }
    *sp += 1;
    return '?';
}

static int glyph_advance_q8(uint32_t cp, int px)
{
    FontGlyph g;
    if (font_glyph(cp, px, &g)) return g.adv_q8;
    if (font_glyph('?', px, &g)) return g.adv_q8;
    return 4 * 256;
}

int text_width_n(const char *s, size_t n, int scale)
{
    long long w_q8 = 0;
    size_t used = 0;
    int px = font_px(scale);
    if (!s) return 0;
    while (*s && used < n) {
        const char *before = s;
        uint32_t cp = utf8_next(&s);
        used += (size_t)(s - before);
        if (ui_icon_index(cp) >= 0)
            w_q8 += icon_advance_q8(cp, scale);
        else
            w_q8 += glyph_advance_q8(cp, px);
    }
    return (int)((w_q8 + 128) >> 8);
}

int text_width(const char *s, int scale)
{
    return text_width_n(s, (size_t)-1, scale);
}

int text_line_height(int scale)
{
    return text_scale(FONT_LINE_H, scale);
}

int text_wrap_line_height(int scale)
{
    return text_scale(FONT_LINE_H - 2, scale);
}

int text_top_leading(int scale)
{
    return font_top_leading(font_px(scale));
}

static uint16_t atlas_u(int px)
{
    long v = (long)px * 65536 / FONT_ATLAS_W;
    return (uint16_t)(v < 0 ? 0 : v > 65535 ? 65535 : v);
}

static uint16_t atlas_v(int px)
{
    long v = (long)px * 65536 / FONT_ATLAS_H;
    return (uint16_t)(v < 0 ? 0 : v > 65535 ? 65535 : v);
}

static void glyph_quad(PortQuad *q, int x, int y, const FontGlyph *g,
                       uint16_t color)
{
    q->x = (int16_t)(x + g->x0);
    q->y = (int16_t)(y + g->y0);
    q->w = (int16_t)g->w;
    q->h = (int16_t)g->h;
    q->u0 = atlas_u(g->u);
    q->v0 = atlas_v(g->v);
    q->u1 = atlas_u(g->u + g->w);
    q->v1 = atlas_v(g->v + g->h);
    q->color = color;
    q->alpha = 255;
}

static void icon_quad(PortQuad *q, int x, int y, int scale, int icon,
                      uint16_t color)
{
    int col = icon % UI_ICON_COLS;
    int row = icon / UI_ICON_COLS;
    int normal = text_scale(UI_ICON_SIZE, scale);
    int size = (icon == 6 || icon == 7) ? text_scale(24, scale) : normal;
    q->x = (int16_t)x;
    q->y = (int16_t)(y - (size - normal) / 2);
    q->w = (int16_t)size;
    q->h = (int16_t)size;
    q->u0 = (uint16_t)(col * 16384);
    q->v0 = (uint16_t)(row * 16384);
    q->u1 = (uint16_t)(q->u0 + 16383);
    q->v1 = (uint16_t)(q->v0 + 16383);
    /* Controller art carries its own colours (PSP-style face buttons and
     * keycaps); do not tint it with the surrounding text colour. */
    q->color = 0xFFFF;
    q->alpha = 255;
    (void)color;
}

static int draw_text_n_impl(int x, int y, const char *s, size_t n, int scale,
                             uint16_t color, int max_w,
                             const uint8_t *style, const uint16_t *palette,
                             int decorate, int skip_icons)
{
    PortQuad quads[128];
    int count = 0;
    int batch = -1;   /* 0 = small atlas, 1 = large atlas */
    long long pen_q8 = (long long)x << 8;
    size_t used = 0;
    int limit = max_w > 0 ? max_w : 0;
    int px = font_px(scale);
    int baseline = y + font_ascent(px);
    const char *start = s;
    if (!s) return x;
    while (*s && used < n) {
        const char *before = s;
        uint32_t cp = utf8_next(&s);
        int icon = ui_icon_index(cp);
        int adv_q8;
        size_t off = (size_t)(before - start);
        used += (size_t)(s - before);
        if (icon >= 0) {
            adv_q8 = icon_advance_q8(cp, scale);
            if (limit && (int)(pen_q8 >> 8) + ((adv_q8 + 128) >> 8) - x > limit)
                break;
            if (!skip_icons) {
                PortQuad q;
                if (count) {
                    port_draw_quads(batch ? PORT_TEX_FONT_LARGE : PORT_TEX_FONT,
                                    quads, count);
                    count = 0;
                    batch = -1;
                }
                icon_quad(&q, (int)(pen_q8 >> 8), y, scale, icon, color);
                port_draw_quads(PORT_TEX_ICONS, &q, 1);
            }
        } else {
            FontGlyph g;
            uint8_t sb = style ? style[off] : 0;
            uint8_t si = (uint8_t)(sb & PF_STYLE_COLOR_MASK);
            uint16_t gc = color;
            int bold, italic, underline;
            if (!font_glyph(cp, px, &g) && !font_glyph('?', px, &g)) {
                pen_q8 += 4 * 256;
                continue;
            }
            adv_q8 = g.adv_q8;
            if (limit && (int)(pen_q8 >> 8) + ((adv_q8 + 128) >> 8) - x > limit)
                break;
            if (palette && si) gc = palette[si];
            bold = decorate && (sb & PF_STYLE_BOLD);
            italic = decorate && (sb & PF_STYLE_ITALIC);
            underline = decorate && (sb & PF_STYLE_UNDERLINE);
            if (g.w > 0 && g.h > 0) {
                PortQuad q;
                int gx = (int)(pen_q8 >> 8);
                if (count && batch != g.large) {
                    port_draw_quads(batch ? PORT_TEX_FONT_LARGE : PORT_TEX_FONT,
                                    quads, count);
                    count = 0;
                }
                if (count + 6 >= (int)PF_ARRAY_LEN(quads)) {
                    port_draw_quads(batch ? PORT_TEX_FONT_LARGE : PORT_TEX_FONT,
                                    quads, count);
                    count = 0;
                }
                batch = g.large;
                glyph_quad(&q, gx, baseline, &g, gc);
                if (italic) {
                    /* No skew in the quad blitter: draw three horizontal
                     * slices, each shifted a pixel further right towards the
                     * top.  Reads as an oblique face at 1x */
                    int k;
                    for (k = 0; k < 3; k++) {
                        PortQuad part = q;
                        int y0 = q.y + q.h * k / 3;
                        int y1 = q.y + q.h * (k + 1) / 3;
                        part.y = (int16_t)y0;
                        part.h = (int16_t)(y1 - y0);
                        part.v0 = (uint16_t)(q.v0 + (int)(q.v1 - q.v0) * k / 3);
                        part.v1 = (uint16_t)(q.v0 + (int)(q.v1 - q.v0) * (k + 1) / 3);
                        part.x = (int16_t)(q.x + 2 - k);
                        if (part.h <= 0) continue;
                        quads[count++] = part;
                        if (bold) {
                            part.x = (int16_t)(part.x + 1);
                            quads[count++] = part;
                        }
                    }
                } else {
                    quads[count++] = q;
                    if (bold) {
                        q.x = (int16_t)(q.x + 1);
                        quads[count++] = q;
                    }
                }
                if (underline)
                    port_rect(gx, baseline + 2, (adv_q8 + 128) >> 8, 1, gc);
            }
        }
        pen_q8 += adv_q8;
    }
    if (count)
        port_draw_quads(batch ? PORT_TEX_FONT_LARGE : PORT_TEX_FONT,
                        quads, count);
    return (int)((pen_q8 + 128) >> 8);
}

static int draw_text_n(int x, int y, const char *s, size_t n, int scale,
                       uint16_t color, int max_w,
                       const uint8_t *style, const uint16_t *palette)
{
    return draw_text_n_impl(x, y, s, n, scale, color, max_w, style, palette,
                            1, 0);
}

int text_draw(int x, int y, const char *s, int scale, uint16_t color)
{
    return draw_text_n(x, y, s, (size_t)-1, scale, color, 0, NULL, NULL);
}

int text_draw_max(int x, int y, const char *s, int scale, uint16_t color, int max_w)
{
    int w = text_width(s, scale);
    if (w <= max_w) return draw_text_n(x, y, s, (size_t)-1, scale, color, 0, NULL, NULL);
    {
        char tmp[256];
        text_ellipsize(tmp, sizeof(tmp), s, max_w, scale);
        return draw_text_n(x, y, tmp, (size_t)-1, scale, color, 0, NULL, NULL);
    }
}

void text_draw_center(int x, int y, int w, const char *s, int scale, uint16_t color)
{
    int tw = text_width(s, scale);
    text_draw(x + (w - tw) / 2, y, s, scale, color);
}

void text_ellipsize(char *dst, size_t cap, const char *src, int max_w, int scale)
{
    int px = font_px(scale);
    int ell_w = font_advance(0x2026, px);
    int budget;
    long long width_q8 = 0;
    const char *s = src;
    size_t out = 0;
    if (!dst || cap == 0) return;
    dst[0] = 0;
    if (!src) return;
    if (text_width(src, scale) <= max_w) {
        /* Copy whole codepoints so a short byte cap cannot cut a UTF-8
         * sequence in half. */
        while (*s) {
            const char *before = s;
            size_t n;
            (void)utf8_next(&s);
            n = (size_t)(s - before);
            if (out + n >= cap) break;
            memcpy(dst + out, before, n);
            out += n;
        }
        dst[out] = 0;
        return;
    }
    budget = max_w - ell_w;
    if (budget < 0) budget = 0;
    while (*s && out + 5 < cap) {
        const char *before = s;
        uint32_t cp = utf8_next(&s);
        int adv_q8 = (ui_icon_index(cp) >= 0
                      ? icon_advance_q8(cp, scale)
                      : glyph_advance_q8(cp, px));
        int adv = (adv_q8 + 128) >> 8;
        /* The old code measured the copied prefix with text_width_n() for
         * every codepoint; the running q8 sum gives the same rounded width
         * in one pass. */
        if ((int)((width_q8 + 128) >> 8) + adv > budget) {
            s = before;
            break;
        }
        {
            size_t n = (size_t)(s - before);
            if (out + n >= cap) break;
            memcpy(dst + out, before, n);
            out += n;
            dst[out] = 0;
        }
        width_q8 += adv_q8;
    }
    if (out + 4 < cap) {
        memcpy(dst + out, "\xE2\x80\xA6", 3);
        out += 3;
        dst[out] = 0;
    }
}

static int wrapped_walk(int x, int y, int w, int scale, uint16_t color,
                        const char *s, const uint8_t *style,
                        const uint16_t *palette, int first_line, int max_lines,
                        int draw, int center, int keep_blank)
{
    int total = 0, drawn = 0;
    int line_h = text_wrap_line_height(scale);
    int px = font_px(scale);
    const char *p = s;
    if (!s || w <= 0) return 0;

    while (*p) {
        const char *line_start = p;
        const char *last_space = NULL;
        const char *last_fit = NULL;
        const char *q = p;
        long long width_q8 = 0;
        size_t n;
        int nl = 0;

        while (*q) {
            const char *before = q;
            uint32_t cp = utf8_next(&q);
            if (cp == '\n') { nl = 1; q = before; break; }
            width_q8 += ui_icon_index(cp) >= 0
                      ? icon_advance_q8(cp, scale)
                      : glyph_advance_q8(cp, px);
            if (cp == ' ') last_space = q;
            if (width_q8 <= (long long)w << 8) {
                last_fit = q;
            } else {
                if (last_space && last_space > line_start) q = last_space;
                else if (last_fit && last_fit > line_start) q = last_fit;
                else q = before;
                break;
            }
        }
        if (q == line_start && *q && *q != '\n') {
            /* Guarantee progress on a glyph wider than the whole line. */
            utf8_next(&q);
        }
        n = (size_t)(q - line_start);
        while (n > 0 && (line_start[n - 1] == ' ' || line_start[n - 1] == '\r'))
            n--;
        if (n > 0 || (keep_blank && nl && q[1] != 0)) {
            if (total >= first_line && (max_lines <= 0 || drawn < max_lines)) {
                if (draw && n > 0) {
                    int lx = x;
                    if (center) {
                        int lw = text_width_n(line_start, n, scale);
                        lx += (w - lw) / 2;
                    }
                    draw_text_n(lx, y + drawn * line_h, line_start, n, scale,
                                color, w, style ? style + (line_start - s) : NULL,
                                palette);
                }
                drawn++;
            }
            total++;
        }
        if (*q == '\n') q++;
        while (*q == ' ') q++;
        p = q;
    }
    return draw ? drawn : total;
}

int text_draw_wrapped(int x, int y, int w, int scale, uint16_t color,
                      const char *s, int max_lines)
{
    return text_draw_wrapped_from(x, y, w, scale, color, s, 0, max_lines);
}

int text_draw_wrapped_from(int x, int y, int w, int scale, uint16_t color,
                           const char *s, int first_line, int max_lines)
{
    int drawn = wrapped_walk(x, y, w, scale, color, s, NULL, NULL,
                             first_line, max_lines, 1, 0, 0);
    return drawn * text_wrap_line_height(scale);
}

int text_draw_wrapped_notes_from(int x, int y, int w, int scale,
                                 uint16_t color, const char *s,
                                 int first_line, int max_lines)
{
    int drawn = wrapped_walk(x, y, w, scale, color, s, NULL, NULL,
                             first_line, max_lines, 1, 0, 1);
    return drawn * text_wrap_line_height(scale);
}

int text_wrap_count(int w, int scale, const char *s)
{
    return wrapped_walk(0, 0, w, scale, 0, s, NULL, NULL, 0, 0, 0, 0, 0);
}

int text_wrap_count_notes(int w, int scale, const char *s)
{
    return wrapped_walk(0, 0, w, scale, 0, s, NULL, NULL, 0, 0, 0, 0, 1);
}

int text_draw_wrapped_center(int x, int y, int w, int scale, uint16_t color,
                             const char *s, int max_lines)
{
    int drawn = wrapped_walk(x, y, w, scale, color, s, NULL, NULL,
                             0, max_lines, 1, 1, 0);
    return drawn * text_wrap_line_height(scale);
}

int text_draw_wrapped_center_styled(int x, int y, int w, int scale,
                                    uint16_t color, const char *s,
                                    const uint8_t *style,
                                    const uint16_t *palette, int max_lines)
{
    int drawn = wrapped_walk(x, y, w, scale, color, s, style, palette,
                             0, max_lines, 1, 1, 0);
    return drawn * text_wrap_line_height(scale);
}

/* One laid-out wrapped line: the bytes, their length and the width used for
 * centring.  An outline pass needs the same lines eight times, so lay them
 * out once instead of re-wrapping on every draw. */
#define TEXT_WRAP_MAX_LINES 8

typedef struct TextLine {
    const char *start;
    size_t len;
    int width;
} TextLine;

/* Mirrors the wrapping in wrapped_walk(), stopping after max_lines non-empty
 * lines.  Returns the number of lines stored. */
static int wrap_layout(TextLine *lines, int max_lines, int w, int scale,
                       const char *s)
{
    int count = 0;
    int px = font_px(scale);
    const char *p = s;
    if (!s || w <= 0 || max_lines <= 0) return 0;

    while (*p && count < max_lines) {
        const char *line_start = p;
        const char *last_space = NULL;
        const char *last_fit = NULL;
        const char *q = p;
        long long width_q8 = 0;
        size_t n;

        while (*q) {
            const char *before = q;
            uint32_t cp = utf8_next(&q);
            if (cp == '\n') { q = before; break; }
            width_q8 += ui_icon_index(cp) >= 0
                      ? icon_advance_q8(cp, scale)
                      : glyph_advance_q8(cp, px);
            if (cp == ' ') last_space = q;
            if (width_q8 <= (long long)w << 8) {
                last_fit = q;
            } else {
                if (last_space && last_space > line_start) q = last_space;
                else if (last_fit && last_fit > line_start) q = last_fit;
                else q = before;
                break;
            }
        }
        if (q == line_start && *q && *q != '\n') {
            /* Guarantee progress on a glyph wider than the whole line. */
            utf8_next(&q);
        }
        n = (size_t)(q - line_start);
        while (n > 0 && (line_start[n - 1] == ' ' || line_start[n - 1] == '\r'))
            n--;
        if (n > 0) {
            lines[count].start = line_start;
            lines[count].len = n;
            lines[count].width = text_width_n(line_start, n, scale);
            count++;
        }
        if (*q == '\n') q++;
        while (*q == ' ') q++;
        p = q;
    }
    return count;
}

static int draw_wrapped_outline(int x, int y, int max_w, int scale,
                                uint16_t color, const char *s,
                                const uint8_t *style, const uint16_t *palette,
                                uint16_t outline_color, int outline_radius,
                                int max_lines)
{
    static const int ox[8] = { -1, 0, 1, -1, 1, -1, 0, 1 };
    static const int oy[8] = { -1, -1, -1, 0, 0, 1, 1, 1 };
    TextLine lines[TEXT_WRAP_MAX_LINES];
    int line_h = text_wrap_line_height(scale);
    int count, i, d;

    if (max_lines <= 0 || max_lines > TEXT_WRAP_MAX_LINES)
        max_lines = TEXT_WRAP_MAX_LINES;
    count = wrap_layout(lines, max_lines, max_w, scale, s);

    /* Outline first, offset outermost, so later lines cannot paint over an
     * earlier line's fill: matches the previous eight full passes. */
    if (outline_radius > 0) {
        for (d = 0; d < 8; d++) {
            for (i = 0; i < count; i++) {
                int lx = x + (max_w - lines[i].width) / 2 +
                         ox[d] * outline_radius;
                draw_text_n_impl(lx, y + i * line_h + oy[d] * outline_radius,
                                 lines[i].start, lines[i].len, scale,
                                 outline_color, max_w, NULL, NULL, 0, 0);
            }
        }
    }
    for (i = 0; i < count; i++) {
        int lx = x + (max_w - lines[i].width) / 2;
        draw_text_n(lx, y + i * line_h, lines[i].start, lines[i].len, scale,
                    color, max_w,
                    style ? style + (lines[i].start - s) : NULL, palette);
    }
    return count * line_h;
}

int text_draw_wrapped_outline(int x, int y, int max_w, int scale,
                              const char *s, uint16_t color,
                              uint16_t outline_color, int outline_radius,
                              int max_lines)
{
    return draw_wrapped_outline(x, y, max_w, scale, color, s, NULL, NULL,
                                outline_color, outline_radius, max_lines);
}

int text_draw_wrapped_outline_styled(int x, int y, int max_w, int scale,
                                     uint16_t color, const char *s,
                                     const uint8_t *style,
                                     const uint16_t *palette,
                                     uint16_t outline_color,
                                     int outline_radius, int max_lines)
{
    return draw_wrapped_outline(x, y, max_w, scale, color, s, style, palette,
                                outline_color, outline_radius, max_lines);
}

static void prewarm_px(const char *s, int px)
{
    const char *p = s;
    FontGlyph g;
    while (*p) {
        uint32_t cp;
        if (font_cache_full()) break;
        cp = utf8_next(&p);
        if (ui_icon_index(cp) >= 0) continue;
        font_glyph(cp, px, &g);
    }
}

void text_prewarm(const char *s)
{
    int ui_px;
    if (!s) return;
    ui_px = font_px_at(1, g_ui_num, g_ui_den);
    prewarm_px(s, ui_px);
    /* A subtitle draw is borrowing the scale globals; warm its size too. */
    if (!ui_scale(g_scale_num, g_scale_den) && font_px(1) != ui_px)
        prewarm_px(s, font_px(1));
}

void text_draw_shadow(int x, int y, const char *s, int scale, uint16_t color,
                      uint16_t shadow)
{
    text_draw(x + scale, y + scale, s, scale, shadow);
    text_draw(x, y, s, scale, color);
}

int text_draw_no_icons(int x, int y, const char *s, int scale, uint16_t color)
{
    return draw_text_n_impl(x, y, s, (size_t)-1, scale, color, 0, NULL, NULL,
                            0, 1);
}
