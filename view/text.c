/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "view/text.h"
#include "view/font.h"
#include "view/icons.h"
#include "port/port.h"

static int g_scale_num = 1;
static int g_scale_den = 1;

void text_set_scale(int num, int den)
{
    if (num <= 0 || den <= 0) return;
    g_scale_num = num;
    g_scale_den = den;
    port_set_font_smoothing(num != den);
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

void font_bind_texture(void)
{
    port_tex_upload(PORT_TEX_FONT, font_atlas_pixels, FONT_ATLAS_W, FONT_ATLAS_H,
                    PORT_FMT_RGBA8888);
    port_tex_upload(PORT_TEX_FONT_CYR, font_cyr_atlas_pixels, FONT_ATLAS_W,
                    FONT_ATLAS_H, PORT_FMT_RGBA8888);
}

int font_cell(uint32_t cp)
{
    int i;
    if (cp >= 32 && cp < 256) return (int)cp;
    for (i = 0; i < font_extra_count; i++)
        if (font_extra_glyphs[i].codepoint == cp) return font_extra_glyphs[i].cell;
    return '?';
}

int font_advance(uint32_t cp)
{
    int cell = font_cell(cp);
    int adv = font_glyphs[cell].advance;
    return adv > 0 ? adv : 4;
}

static int glyph_advance(uint32_t cp)
{
    int icon = ui_icon_index(cp);
    if (icon >= 0)
        return icon == 6 || icon == 7 ? 25 : UI_ICON_ADVANCE;
    if (cp >= FONT_CYR_FIRST && cp <= FONT_CYR_LAST) {
        int adv = font_cyr_glyphs[cp - FONT_CYR_FIRST].advance;
        return adv > 0 ? adv : 4;
    }
    return font_advance(cp);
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

int text_width_n(const char *s, size_t n, int scale)
{
    int w = 0;
    size_t used = 0;
    if (!s) return 0;
    while (*s && used < n) {
        const char *before = s;
        uint32_t cp = utf8_next(&s);
        used += (size_t)(s - before);
        w += text_scale(glyph_advance(cp), scale);
    }
    return w;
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
    return text_scale(FONT_LINE_H - 4, scale);
}

static void glyph_quad(PortQuad *q, int x, int y, int scale, int cell, uint16_t color)
{
    int col = cell % FONT_COLS;
    int row = cell / FONT_COLS;
    q->x = (int16_t)x;
    q->y = (int16_t)y;
    q->w = (int16_t)text_scale(FONT_CELL_SIZE, scale);
    q->h = (int16_t)text_scale(FONT_CELL_SIZE, scale);
    q->u0 = (uint16_t)(col * 4096);
    q->v0 = (uint16_t)(row * 4096);
    q->u1 = (uint16_t)(q->u0 + 4095);
    q->v1 = (uint16_t)(q->v0 + 4095);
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

static int draw_text_n(int x, int y, const char *s, size_t n, int scale,
                       uint16_t color, int max_w)
{
    PortQuad quads[128];
    int count = 0;
    int batch_tex = PORT_TEX_FONT;
    int pen = x;
    size_t used = 0;
    int limit = max_w > 0 ? max_w : 0;
    if (!s) return x;
    while (*s && used < n) {
        const char *before = s;
        uint32_t cp = utf8_next(&s);
        int icon = ui_icon_index(cp);
        int adv = text_scale(glyph_advance(cp), scale);
        used += (size_t)(s - before);
        if (limit && pen + adv - x > limit) break;
        if (icon >= 0) {
            PortQuad q;
            if (count) {
                port_draw_quads(batch_tex, quads, count);
                count = 0;
            }
            icon_quad(&q, pen, y, scale, icon, color);
            port_draw_quads(PORT_TEX_ICONS, &q, 1);
            batch_tex = PORT_TEX_FONT;
        } else {
            int cell, tex;
            if (cp >= FONT_CYR_FIRST && cp <= FONT_CYR_LAST) {
                cell = (int)(cp - FONT_CYR_FIRST);
                tex = PORT_TEX_FONT_CYR;
            } else {
                cell = font_cell(cp);
                tex = PORT_TEX_FONT;
            }
            if (count && tex != batch_tex) {
                port_draw_quads(batch_tex, quads, count);
                count = 0;
            }
            if (count >= (int)PF_ARRAY_LEN(quads)) {
                port_draw_quads(batch_tex, quads, count);
                count = 0;
            }
            if (!count) batch_tex = tex;
            glyph_quad(&quads[count++], pen, y, scale, cell, color);
        }
        pen += adv;
    }
    if (count) port_draw_quads(batch_tex, quads, count);
    return pen;
}

int text_draw(int x, int y, const char *s, int scale, uint16_t color)
{
    return draw_text_n(x, y, s, (size_t)-1, scale, color, 0);
}

int text_draw_max(int x, int y, const char *s, int scale, uint16_t color, int max_w)
{
    int w = text_width(s, scale);
    if (w <= max_w) return draw_text_n(x, y, s, (size_t)-1, scale, color, 0);
    {
        char tmp[256];
        text_ellipsize(tmp, sizeof(tmp), s, max_w, scale);
        return draw_text_n(x, y, tmp, (size_t)-1, scale, color, 0);
    }
}

void text_draw_center(int x, int y, int w, const char *s, int scale, uint16_t color)
{
    int tw = text_width(s, scale);
    text_draw(x + (w - tw) / 2, y, s, scale, color);
}

void text_ellipsize(char *dst, size_t cap, const char *src, int max_w, int scale)
{
    int ell_w = text_scale(font_advance(0x2026), scale);
    int budget;
    const char *s = src;
    size_t out = 0;
    if (!dst || cap == 0) return;
    dst[0] = 0;
    if (!src) return;
    if (text_width(src, scale) <= max_w) { pf_strlcpy(dst, src, cap); return; }
    budget = max_w - ell_w;
    if (budget < 0) budget = 0;
    while (*s && out + 5 < cap) {
        const char *before = s;
        uint32_t cp = utf8_next(&s);
        int adv = text_scale(glyph_advance(cp), scale);
        if (text_width_n(dst, out, scale) + adv > budget) { s = before; break; }
        {
            size_t n = (size_t)(s - before);
            if (out + n >= cap) break;
            memcpy(dst + out, before, n);
            out += n;
            dst[out] = 0;
        }
    }
    if (out + 4 < cap) {
        memcpy(dst + out, "\xE2\x80\xA6", 3);
        out += 3;
        dst[out] = 0;
    }
}

static int wrapped_walk(int x, int y, int w, int scale, uint16_t color,
                        const char *s, int first_line, int max_lines,
                        int draw, int center)
{
    int total = 0, drawn = 0;
    int line_h = text_wrap_line_height(scale);
    const char *p = s;
    if (!s || w <= 0) return 0;

    while (*p) {
        const char *line_start = p;
        const char *last_space = NULL;
        const char *last_fit = NULL;
        const char *q = p;
        int width = 0;
        size_t n;

        while (*q) {
            const char *before = q;
            uint32_t cp = utf8_next(&q);
            if (cp == '\n') break;
            width += text_scale(glyph_advance(cp), scale);
            if (cp == ' ') last_space = q;
            if (width <= w) {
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
            if (total >= first_line && (max_lines <= 0 || drawn < max_lines)) {
                if (draw) {
                    int lx = x;
                    if (center) {
                        int lw = text_width_n(line_start, n, scale);
                        lx += (w - lw) / 2;
                    }
                    draw_text_n(lx, y + drawn * line_h, line_start, n, scale,
                                color, w);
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
    int drawn = wrapped_walk(x, y, w, scale, color, s, first_line, max_lines, 1, 0);
    return drawn * text_wrap_line_height(scale);
}

int text_wrap_count(int w, int scale, const char *s)
{
    return wrapped_walk(0, 0, w, scale, 0, s, 0, 0, 0, 0);
}

int text_draw_wrapped_center(int x, int y, int w, int scale, uint16_t color,
                             const char *s, int max_lines)
{
    int drawn = wrapped_walk(x, y, w, scale, color, s, 0, max_lines, 1, 1);
    return drawn * text_wrap_line_height(scale);
}

void text_draw_shadow(int x, int y, const char *s, int scale, uint16_t color,
                      uint16_t shadow)
{
    text_draw(x + scale, y + scale, s, scale, shadow);
    text_draw(x, y, s, scale, color);
}
