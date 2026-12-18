/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "view/widget.h"
#include "view/buttons.h"
#include "view/font.h"
#include "port/port.h"

uint16_t ui_mix(uint16_t a, uint16_t b, int n, int d)
{
    int ar, ag, ab, br, bg, bb, r, g, bl;
    if (d <= 0) return a;
    if (n < 0) n = 0;
    if (n > d) n = d;
    ar = (a >> 11) & 31;
    ag = (a >> 5) & 63;
    ab = a & 31;
    br = (b >> 11) & 31;
    bg = (b >> 5) & 63;
    bb = b & 31;
    r = (ar * (d - n) + br * n) / d;
    g = (ag * (d - n) + bg * n) / d;
    bl = (ab * (d - n) + bb * n) / d;
    return (uint16_t)((r << 11) | (g << 5) | bl);
}

void ui_round_rect(int x, int y, int w, int h, int r, uint16_t color)
{
    int i;
    if (w <= 0 || h <= 0) return;
    if (r < 1) r = 1;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (r < 1) {
        port_rect(x, y, w, h, color);
        return;
    }
    port_rect(x + r, y, w - 2 * r, h, color);
    port_rect(x, y + r, w, h - 2 * r, color);
    for (i = 0; i < r; i++) {
        int inset = r - 1 - i;
        port_rect(x + inset, y + i, w - 2 * inset, 1, color);
        port_rect(x + inset, y + h - 1 - i, w - 2 * inset, 1, color);
    }
}

void ui_round_alpha(int x, int y, int w, int h, int r, uint16_t color,
                    uint8_t alpha)
{
    int i;
    if (w <= 0 || h <= 0 || alpha == 0) return;
    if (r < 1) r = 1;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    for (i = 0; i < h; i++) {
        int inset = 0;
        if (i < r) inset = r - 1 - i;
        else if (i >= h - r) inset = i - (h - r);
        if (w - 2 * inset > 0)
            port_rect_alpha(x + inset, y + i, w - 2 * inset, 1, color, alpha);
    }
}

void ui_ring_alpha(int x, int y, int w, int h, int r, int thick,
                   uint16_t color, uint8_t alpha)
{
    int i, iw, ih, ir;
    if (w <= 0 || h <= 0 || thick <= 0 || alpha == 0) return;
    if (r < 1) r = 1;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (thick > w / 2) thick = w / 2;
    if (thick > h / 2) thick = h / 2;
    if (thick < 1) thick = 1;
    iw = w - thick * 2;
    ih = h - thick * 2;
    ir = r - thick;
    if (ir < 1) ir = 1;
    if (ir * 2 > iw) ir = iw / 2;
    if (ir * 2 > ih) ir = ih / 2;
    if (ir < 1) ir = 1;
    for (i = 0; i < h; i++) {
        int inset = 0, l, rr;
        if (i < r) inset = r - 1 - i;
        else if (i >= h - r) inset = i - (h - r);
        l = x + inset;
        rr = x + w - inset;
        if (rr <= l) continue;
        if (i < thick || i >= h - thick) {
            port_rect_alpha(l, y + i, rr - l, 1, color, alpha);
            continue;
        }
        {
            int iy = i - thick;
            int ii = 0;
            int il, irr;
            if (iy < ir) ii = ir - 1 - iy;
            else if (iy >= ih - ir) ii = iy - (ih - ir);
            il = x + thick + ii;
            irr = x + w - thick - ii;
            if (il > l)
                port_rect_alpha(l, y + i, il - l, 1, color, alpha);
            if (rr > irr)
                port_rect_alpha(irr, y + i, rr - irr, 1, color, alpha);
        }
    }
}

static void glass_draw(const Theme *t, int x, int y, int w, int h, int r,
                       uint16_t base, uint16_t rim)
{
    uint16_t sheen = ui_mix(t->text, t->accent, 1, 2);
    int i, n;
    if (w <= 0 || h <= 0) return;
    if (r < 2) r = 2;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    ui_round_alpha(x + 2, y + 4, w, h, r, 0x0000, 85);
    ui_round_alpha(x + 1, y + 2, w, h, r, 0x0000, 95);
    ui_ring_alpha(x - 1, y - 1, w + 2, h + 2, r + 1, 1, rim, 95);
    ui_round_alpha(x, y, w, h, r, base, 218);
    n = h / 3;
    if (n > 20) n = 20;
    for (i = 0; i < n; i++) {
        int a = 26 * (n - i) / n;
        if (a > 0)
            port_rect_alpha(x + 3, y + 2 + i, w - 6, 1, sheen,
                            (uint8_t)a);
    }
    port_rect_alpha(x + r, y, w - 2 * r, 1, t->text, 70);
}

void ui_glass_panel(const Theme *t, int x, int y, int w, int h, int r)
{
    if (!t) return;
    glass_draw(t, x, y, w, h, r, ui_mix(t->bg, t->panel, 1, 2),
               ui_mix(t->text, t->accent, 1, 3));
}

void ui_glass_pill(const Theme *t, int x, int y, int w, int h)
{
    ui_glass_panel(t, x, y, w, h, h / 2);
}

void ui_focus_tile(const Theme *t, int x, int y, int w, int h, int r)
{
    int i;
    uint16_t rim;
    if (!t || w <= 0 || h <= 0) return;
    if (r < 2) r = 2;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    rim = ui_mix(t->accent, t->text, 1, 3);
    for (i = 3; i >= 1; i--)
        ui_round_alpha(x - i, y - i, w + i * 2, h + i * 2, r + i,
                       t->accent, 16);
    ui_round_alpha(x, y, w, h, r, ui_mix(t->bg, t->accent_dim, 2, 3), 165);
    ui_ring_alpha(x, y, w, h, r, 2, rim, 235);
    ui_round_alpha(x + 2, y + 2, w - 4, h / 2, r > 2 ? r - 2 : 1,
                   t->accent, 30);
    port_rect_alpha(x + r, y, w - r * 2, 1, t->text, 115);
}

void ui_toggle(const Theme *t, int x, int y, int w, int h, int on, int focused)
{
    int knob = h - 4;
    uint16_t track, kcol;
    if (!t || w <= 0 || h <= 0) return;
    if (focused) ui_focus_tile(t, x - 2, y - 2, w + 4, h + 4, h / 2 + 2);
    ui_glass_panel(t, x, y, w, h, h / 2);
    track = on ? t->accent : ui_mix(t->panel, t->bar_bg, 1, 2);
    ui_round_alpha(x + 2, y + 2, w - 4, h - 4, (h - 4) / 2, track,
                   on ? 225 : 170);
    kcol = on ? t->text : (focused ? t->accent : t->text_dim);
    if (knob > 2) {
        int kx = on ? x + w - knob - 2 : x + 2;
        ui_round_alpha(kx + 1, y + 3, knob, knob, knob / 2, 0x0000, 80);
        ui_round_rect(kx, y + 2, knob, knob, knob / 2, kcol);
    }
}

void ui_slider(const Theme *t, int x, int y, int w, int steps, int index,
               int focused)
{
    int i, tx, h = 4;
    if (!t || w <= 1 || steps < 2) return;
    if (index < 0) index = 0;
    if (index >= steps) index = steps - 1;
    tx = x + (w - 1) * index / (steps - 1);
    ui_round_alpha(x, y - h / 2, w, h, h / 2, 0x0000, 110);
    ui_round_alpha(x, y - h / 2, w, h, h / 2,
                   ui_mix(t->panel, t->bar_bg, 1, 2), 220);
    if (tx > x)
        ui_round_rect(x, y - h / 2, tx - x, h, h / 2, t->accent);
    if (steps <= 8) {
        for (i = 0; i < steps; i++) {
            int px = x + (w - 1) * i / (steps - 1);
            port_rect_alpha(px, y + 3, 1, 2, t->text, 75);
        }
    }
    ui_round_alpha(tx - 3, y - 2, 8, 8, 4, 0x0000, 70);
    ui_round_rect(tx - 4, y - 4, 8, 8, 4, focused ? t->text : t->text_dim);
    if (tx >= x + 3)
        ui_round_rect(tx - 2, y - 2, 4, 4, 2, t->accent);
}

void ui_gradient_v(int x, int y, int w, int h, uint16_t top, uint16_t bottom)
{
    int bands, i;
    if (w <= 0 || h <= 0) return;
    bands = h < 12 ? h : (h < 48 ? 12 : 16);
    for (i = 0; i < bands; i++) {
        int y0 = y + h * i / bands;
        int y1 = y + h * (i + 1) / bands;
        uint16_t c = ui_mix(top, bottom, i, bands > 1 ? bands - 1 : 1);
        port_rect(x, y0, w, y1 - y0, c);
    }
}

void ui_gradient_round(int x, int y, int w, int h, int r, uint16_t top,
                       uint16_t bottom)
{
    int i;
    if (w <= 0 || h <= 0) return;
    if (r < 1) r = 1;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    for (i = 0; i < h; i++) {
        int inset = 0;
        if (i < r) inset = r - 1 - i;
        else if (i >= h - r) inset = i - (h - r);
        if (w - 2 * inset > 0)
            port_rect(x + inset, y + i, w - 2 * inset, 1,
                      ui_mix(top, bottom, i, h > 1 ? h - 1 : 1));
    }
}

void ui_shadow(int x, int y, int w, int h)
{
    port_rect_alpha(x + 3, y + 4, w, h, 0x0000, 70);
    port_rect_alpha(x + 1, y + 2, w, h, 0x0000, 35);
}

int ui_anim_pct(uint32_t start_ms, int duration_ms)
{
    int elapsed;
    if (duration_ms <= 0) return 100;
    elapsed = (int)(port_now_ms() - start_ms);
    if (elapsed <= 0) return 0;
    if (elapsed >= duration_ms) return 100;
    return elapsed * 100 / duration_ms;
}

int ui_focus_pulse(int base, int span)
{
    int phase = (int)((port_now_ms() / 16) % 100);
    if (phase > 50) phase = 100 - phase;
    return base + span * phase / 50;
}

int ui_ease(int pct)
{
    int q;
    if (pct <= 0) return 0;
    if (pct >= 100) return 100;
    q = 100 - pct;
    return 100 - (q * q * q) / 10000;
}

void ui_focus_glow(const Theme *t, int x, int y, int w, int h, int spread)
{
    int pulse = ui_focus_pulse(40, 36);
    if (spread < 1) spread = 1;
    port_rect_alpha(x - spread, y - spread, w + spread * 2, h + spread * 2,
                    t->accent, (uint8_t)pulse);
    port_rect_alpha(x - spread + 1, y - spread + 1,
                    w + (spread - 1) * 2, h + (spread - 1) * 2,
                    0xFFFF, (uint8_t)(pulse / 3));
}

/* Canonical geometry: the library/settings variant (gradient inset one pixel,
 * accent bar of height h-4).  VPN's 1/12 tint is intentionally not carried
 * over; four of the five row copies already use 1/10. */
void ui_row_focus(const Theme *t, int x, int y, int w, int h, int focused)
{
    int r, i;
    if (!focused || w <= 0 || h <= 0) return;
    r = h >= 24 ? 5 : 4;
    if (r * 2 > h) r = h / 2;
    for (i = 2; i >= 1; i--)
        ui_round_alpha(x - i, y - i, w + i * 2, h + i * 2, r + i,
                       t->accent, 18);
    ui_round_alpha(x, y, w, h - 1, r, ui_mix(t->bg, t->accent_dim, 2, 3),
                   175);
    ui_round_alpha(x + 1, y + 1, w - 2, (h - 1) / 2, r - 1, t->accent, 28);
    ui_round_rect(x + 3, y + 4, 2, h > 10 ? h - 9 : 2, 1, t->accent);
    port_rect_alpha(x + 5, y + 1, w - 10, 1, t->text, 70);
}

static uint32_t g_page_enter_ms;

#define UI_CLIP_MAX 16

typedef struct UiClip {
    int x, y, w, h;
} UiClip;

static UiClip g_clips[UI_CLIP_MAX];
static int g_clip_depth;
static int g_clip_overflow;
static const UiClip g_clip_full = { 0, 0, PORT_SCREEN_W, PORT_SCREEN_H };

static UiClip clip_intersect(const UiClip *a, const UiClip *b)
{
    UiClip r;
    int x0 = PF_MAXV(a->x, b->x);
    int y0 = PF_MAXV(a->y, b->y);
    int x1 = PF_MINV(a->x + a->w, b->x + b->w);
    int y1 = PF_MINV(a->y + a->h, b->y + b->h);
    r.x = x0;
    r.y = y0;
    r.w = x1 > x0 ? x1 - x0 : 0;
    r.h = y1 > y0 ? y1 - y0 : 0;
    return r;
}

static void clip_apply(const UiClip *c)
{
    port_clip(c->x, c->y, c->w, c->h);
}

void ui_clip_push(int x, int y, int w, int h)
{
    UiClip r;
    UiClip nr;
    if (g_clip_depth >= UI_CLIP_MAX) {
        /* Keep the stack balanced even if a caller nests too deeply; the
         * matching pop is a no-op. */
        g_clip_overflow++;
        return;
    }
    r = g_clip_depth > 0 ? g_clips[g_clip_depth - 1] : g_clip_full;
    nr.x = x;
    nr.y = y;
    nr.w = w;
    nr.h = h;
    g_clips[g_clip_depth++] = clip_intersect(&r, &nr);
    clip_apply(&g_clips[g_clip_depth - 1]);
}

void ui_clip_pop(void)
{
    if (g_clip_overflow > 0) {
        g_clip_overflow--;
        return;
    }
    if (g_clip_depth <= 0) return;
    g_clip_depth--;
    if (g_clip_depth > 0) clip_apply(&g_clips[g_clip_depth - 1]);
    else port_clip_reset();
}

void ui_page_enter(void)
{
    g_page_enter_ms = port_now_ms();
    g_clip_depth = 0;
    g_clip_overflow = 0;
    port_clip_reset();
}

static int wave_sin(int phase)
{
    /* Quarter-wave LUT in 0..1024, linearly interpolated, so the animated
     * backdrop needs no per-column libm calls on the PSP. */
    static const int16_t quarter[65] = {
           0,   25,   50,   75,  100,  125,  150,  175,
         200,  224,  249,  273,  297,  321,  345,  369,
         392,  415,  438,  460,  483,  505,  526,  548,
         569,  590,  610,  630,  650,  669,  688,  706,
         724,  742,  759,  775,  792,  807,  822,  837,
         851,  865,  878,  891,  903,  915,  926,  936,
         946,  955,  964,  972,  980,  987,  993,  999,
        1004, 1009, 1013, 1016, 1019, 1021, 1023, 1024,
        1024
    };
    int p, idx, frac, val, neg = 0;
    p = phase & 1023;
    if (p >= 512) {
        p -= 512;
        neg = 1;
    }
    if (p >= 256) p = 512 - p;
    if (p >= 256) return neg ? -1024 : 1024;
    idx = p >> 2;
    frac = p & 3;
    val = (quarter[idx] * (4 - frac) + quarter[idx + 1] * frac) / 4;
    return neg ? -val : val;
}

void ui_background(const Theme *t, int frame)
{
    static const int base[4] = { 110, 154, 201, 233 };
    static const int amp[4] = { 14, 17, 12, 9 };
    static const int thick[4] = { 9, 13, 8, 6 };
    static const int alpha[4] = { 20, 26, 20, 16 };
    static const int8_t step1[4] = { 2, 2, 3, 3 };
    static const int8_t step2[4] = { 4, 5, 4, 5 };
    int16_t top[PORT_SCREEN_W + 1], bottom[PORT_SCREEN_W + 1];
    uint16_t ribbon;
    uint32_t now = port_now_ms();
    int b, i, y;
    (void)frame;
    ui_gradient_v(0, 0, PORT_SCREEN_W, PORT_SCREEN_H,
                  ui_mix(t->bg_alt, 0xFFFF, 1, 6), t->bg);
    port_rect_alpha(0, 0, PORT_SCREEN_W, 72, t->accent, 6);
    port_rect_alpha(0, PORT_SCREEN_H - 76, PORT_SCREEN_W, 76, t->shadow, 42);
    ribbon = ui_mix(t->accent, t->text, 1, 2);
    for (b = 0; b < 4; b++) {
        int ph1 = (int)((now * (uint32_t)(2 + b)) >> 5) + b * 97;
        int ph2 = (int)((now * (uint32_t)(3 + b)) >> 6) + b * 53;
        for (i = 0; i <= PORT_SCREEN_W; i++) {
            int s = wave_sin(i * step1[b] + ph1) +
                    wave_sin(i * step2[b] - ph2) / 3;
            int yy = base[b] + (amp[b] * s) / 1024;
            if (yy < 0) yy = 0;
            if (yy > PORT_SCREEN_H - 2) yy = PORT_SCREEN_H - 2;
            top[i] = (int16_t)yy;
            bottom[i] = (int16_t)(yy + thick[b]);
        }
        port_ribbon_alpha(0, PORT_SCREEN_W, top, bottom, ribbon,
                          (uint8_t)alpha[b]);
        for (i = 0; i <= PORT_SCREEN_W; i++) {
            top[i] = (int16_t)(top[i] + 1);
            bottom[i] = (int16_t)(top[i] + 1);
        }
        port_ribbon_alpha(0, PORT_SCREEN_W, top, bottom, t->text, 18);
    }
    for (i = 0; i < 20; i++) {
        int x = (i * 127 + 31) % PORT_SCREEN_W;
        y = (i * 73 + 17) % PORT_SCREEN_H;
        port_rect_alpha(x, y, 2, 2, t->text, 30);
    }
}

void ui_fill(const Theme *t, int x, int y, int w, int h, uint16_t color)
{
    (void)t;
    port_rect(x, y, w, h, color);
}

void ui_panel(const Theme *t, int x, int y, int w, int h, uint16_t fill,
              uint16_t border)
{
    uint16_t base, rim;
    int r;
    if (!t || w <= 0 || h <= 0) return;
    r = w < 12 || h < 12 ? 2 : (h < 32 ? 4 : 7);
    base = ui_mix(t->bg, t->panel, 1, 2);
    if (fill == t->bad) base = ui_mix(base, t->bad, 1, 4);
    else if (fill == t->warn) base = ui_mix(base, t->warn, 1, 4);
    else if (fill == t->good) base = ui_mix(base, t->good, 1, 4);
    else if (fill == t->panel_hi) base = ui_mix(base, t->panel_hi, 1, 3);
    rim = (border == t->bad || border == t->warn || border == t->good)
          ? ui_mix(t->text, border, 1, 2)
          : ui_mix(t->text, t->accent, 1, 3);
    glass_draw(t, x, y, w, h, r, base, rim);
    if (border == t->bad || border == t->warn || border == t->good) {
        port_rect_alpha(x + r, y, w - r * 2, 2, border, 200);
    }
}

static int g_status_vpn;
static int g_status_offline;

void ui_status_vpn(int state)
{
    g_status_vpn = state;
}

void ui_status_offline(int down)
{
    g_status_offline = down ? 1 : 0;
}

/* Wi-Fi arcs crossed by a red slash; shared by the header and video corner. */
static void link_lost_badge(const Theme *t, int x, int y)
{
    int i;
    ui_glass_panel(t, x, y, 16, 16, 3);
    port_rect(x + 3, y + 4, 10, 2, t->text);
    port_rect(x + 4, y + 7, 8, 2, t->text);
    port_rect(x + 5, y + 10, 6, 2, t->text);
    for (i = 0; i < 12; i++)
        port_rect(x + 2 + i, y + 13 - i, 3, 1, t->bad);
}

void ui_header(const Theme *t, const char *title, const char *right)
{
    char tbuf[96];
    int pct = ui_ease(ui_anim_pct(g_page_enter_ms, 180));
    int line = PORT_SCREEN_W * pct / 100;
    int line_h = text_line_height(1);
    int vpn_cw = g_status_vpn ? text_width("VPN", 1) + 24 : 0;
    int vpn_w = vpn_cw ? vpn_cw + 4 : 0;
    int off_w = g_status_offline ? 20 : 0;
    int right_w = vpn_w + off_w;
    int ty = (UI_HEADER_H - line_h) / 2;
    int y;
    for (y = 0; y < UI_HEADER_H; y++) {
        int a = 136 - y * 2;
        port_rect_alpha(0, y, PORT_SCREEN_W, 1, 0x0000, (uint8_t)a);
    }
    port_rect_alpha(0, 0, PORT_SCREEN_W, 1, t->text, 28);
    port_rect_alpha(0, UI_HEADER_H - 1, PORT_SCREEN_W, 1, t->accent, 46);
    if (pct < 100 && line > 0) {
        port_rect_alpha(0, UI_HEADER_H - 3, line, 2, t->accent, 90);
        if (line > 18)
            port_rect_alpha(line - 18, UI_HEADER_H - 3, 18, 2, t->selection,
                            190);
    }
    if (!title) title = "";
    text_ellipsize(tbuf, sizeof(tbuf), title, PORT_SCREEN_W - 190 - right_w, 1);
    text_draw_shadow(UI_MARGIN, ty, tbuf, 1, t->text, 0x0000);
    if (g_status_vpn) {
        int mem = g_status_vpn == 2 ? t->good :
                  (g_status_vpn == 3 ? t->bad : t->warn);
        int cx = PORT_SCREEN_W - UI_MARGIN - vpn_cw - off_w;
        int ch = line_h + 6;
        int cy = (UI_HEADER_H - ch) / 2;
        ui_glass_pill(t, cx, cy, vpn_cw, ch);
        port_rect(cx + 6, cy + (ch - 4) / 2, 4, 4, mem);
        text_draw(cx + 14, cy + (ch - line_h) / 2, "VPN", 1, t->text_dim);
    }
    if (g_status_offline)
        link_lost_badge(t, PORT_SCREEN_W - UI_MARGIN - 16,
                        (UI_HEADER_H - 16) / 2);
    if (right && right[0]) {
        char rbuf[64];
        int w;
        text_ellipsize(rbuf, sizeof(rbuf), right, 170 - right_w, 1);
        w = text_width(rbuf, 1);
        text_draw_shadow(PORT_SCREEN_W - UI_MARGIN - w - right_w, ty, rbuf, 1,
                         t->text_dim, 0x0000);
    }
}

static void footer_bg(const Theme *t)
{
    int y;
    for (y = 0; y < UI_FOOTER_H; y++) {
        int a = 82 + y * 3;
        if (a > 158) a = 158;
        port_rect_alpha(0, PORT_SCREEN_H - UI_FOOTER_H + y, PORT_SCREEN_W, 1,
                        0x0000, (uint8_t)a);
    }
    port_rect_alpha(0, PORT_SCREEN_H - UI_FOOTER_H, PORT_SCREEN_W, 1,
                    t->text, 30);
}

void ui_footer(const Theme *t, const char *hints)
{
    int y = PORT_SCREEN_H - UI_FOOTER_H;
    footer_bg(t);
    if (hints && hints[0]) {
        char buf[200];
        int ty = y + (UI_FOOTER_H - text_line_height(1)) / 2;
        text_ellipsize(buf, sizeof(buf), hints, PORT_SCREEN_W - 20, 1);
        text_draw_center(0, ty, PORT_SCREEN_W, buf, 1, t->text_dim);
    }
}

void ui_footer2(const Theme *t, const char *left, const char *right)
{
    int y = PORT_SCREEN_H - UI_FOOTER_H;
    int lw = 0;
    int ty = y + (UI_FOOTER_H - text_line_height(1)) / 2;
    footer_bg(t);
    if (left && left[0]) {
        char buf[220];
        text_ellipsize(buf, sizeof(buf), left, 230, 1);
        lw = text_width(buf, 1);
        text_draw(UI_MARGIN, ty, buf, 1, t->accent);
    }
    if (right && right[0]) {
        char buf[200];
        int w, max_w = PORT_SCREEN_W - UI_MARGIN * 2;
        if (left && left[0]) max_w -= lw + 12;
        if (max_w < 120) max_w = 120;
        text_ellipsize(buf, sizeof(buf), right, max_w, 1);
        w = text_width(buf, 1);
        text_draw(PORT_SCREEN_W - UI_MARGIN - w, ty, buf, 1, t->text_dim);
    }
}

void ui_progress(const Theme *t, int x, int y, int w, int h, int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    ui_round_rect(x, y, w, h, h / 2 > 0 ? h / 2 : 1, t->bar_bg);
    if (pct > 0)
        ui_round_rect(x, y, w * pct / 100, h, h / 2 > 0 ? h / 2 : 1,
                      t->bar_fg);
}

void ui_spinner(const Theme *t, int cx, int cy, int frame)
{
    int i;
    for (i = 0; i < 3; i++) {
        int on = ((frame / 8) % 3) == i;
        uint16_t c = on ? t->accent : t->text_faint;
        port_rect(cx - 14 + i * 12, cy - 1, 5, 3, c);
    }
}

void ui_button(const Theme *t, int x, int y, int w, int h, const char *label,
               int focused, int enabled)
{
    char buf[80];
    int tw, r;
    uint16_t fg;
    if (!t || w <= 0 || h <= 0) return;
    r = h < 28 ? 5 : 6;
    if (r * 2 > h) r = h / 2;
    if (focused) ui_focus_tile(t, x, y, w, h, r);
    else ui_glass_panel(t, x, y, w, h, r);
    fg = !enabled ? t->text_faint : (focused ? t->text : t->text_dim);
    text_ellipsize(buf, sizeof(buf), label ? label : "", w - 12, 1);
    tw = text_width(buf, 1);
    text_draw(x + (w - tw) / 2, y + (h - text_line_height(1)) / 2,
              buf, 1, fg);
    (void)enabled;
}

void ui_action(const Theme *t, int x, int y, int w, int h, const char *label,
               int focused, int enabled, int on, uint16_t tone)
{
    char buf[80];
    int tw, r;
    uint16_t fg;
    if (!t || w <= 0 || h <= 0) return;
    r = h < 28 ? 5 : 6;
    if (r * 2 > h) r = h / 2;
    if (focused) {
        ui_focus_tile(t, x, y, w, h, r);
        fg = t->text;
    } else {
        ui_glass_panel(t, x, y, w, h, r);
        if (on) port_rect_alpha(x + r, y, w - r * 2, 2, tone, 180);
        fg = !enabled ? t->text_faint : (on ? tone : t->text_dim);
    }
    text_ellipsize(buf, sizeof(buf), label ? label : "", w - 10, 1);
    tw = text_width(buf, 1);
    text_draw(x + (w - tw) / 2, y + (h - text_line_height(1)) / 2,
              buf, 1, fg);
}

void ui_modal_frame(const Theme *t, int x, int y, int w, int h,
                    const char *title)
{
    ui_dim(t);
    ui_panel(t, x, y, w, h, t->bg_alt, t->accent);
    if (title && title[0])
        text_draw_center(x, y + 10, w, title, 1, t->accent);
}

void ui_badge(const Theme *t, int x, int y, const char *text, uint16_t fill,
              uint16_t fg)
{
    int w = text_width(text, 1) + 12;
    ui_round_rect(x, y, w, 16, 3, ui_mix(fill, t->shadow, 1, 8));
    ui_gradient_round(x + 1, y + 1, w - 2, 14, 2,
                      ui_mix(fill, 0xFFFF, 1, 8), fill);
    text_draw(x + 6, y + 1, text, 1, fg);
}

void ui_poster(const Theme *t, int slot, int x, int y, int w, int h,
               const char *title, int focused, int played, int favorite,
               int progress)
{
    if (slot >= 0) {
        PortQuad q;
        q.x = (int16_t)x;
        q.y = (int16_t)y;
        q.w = (int16_t)w;
        q.h = (int16_t)h;
        q.u0 = 0;
        q.v0 = 0;
        /* The artwork fills 128x192 of a 128x256 texture.  Stop half a texel
         * short of the last artwork row/column so linear filtering never
         * blends the zero padding into the edge. */
        q.u1 = (uint16_t)(65536 - 65536 / (128 * 2));
        q.v1 = (uint16_t)(192 * 65536 / 256 - 65536 / (256 * 2));
        q.color = 0xFFFF;
        q.alpha = 255;
        port_draw_quads(PORT_TEX_POSTER0 + slot, &q, 1);
    } else {
        int i;
        for (i = 0; i < h; i += 4) {
            uint16_t c = (i / 4) % 2 ? t->panel : t->panel_hi;
            port_rect(x, y + i, w, PF_MINV(4, h - i), c);
        }
        if (title && title[0]) {
            char letter[2] = { title[0], 0 };
            int tw = text_width(letter, 3);
            text_draw(x + (w - tw) / 2, y + h / 2 - 20, letter, 3, t->text_faint);
        }
    }
    if (focused) {
        int pulse = ui_focus_pulse(15, 15);
        int r = w < 40 || h < 40 ? 4 : 5;
        int i;
        for (i = 3; i >= 1; i--)
            ui_round_alpha(x - i, y - i, w + i * 2, h + i * 2, r + i,
                           t->accent, (uint8_t)(pulse + i * 4));
        ui_ring_alpha(x - 2, y - 2, w + 4, h + 4, r, 2,
                      ui_mix(t->accent, t->text, 1, 3), 235);
        port_rect_alpha(x + r, y - 1, w - r * 2, 1, t->text, 120);
    }
    if (progress > 0) ui_progress(t, x, y + h - 3, w, 3, progress);
    if (played) {
        int bs = w / 4;
        int bx, by, tw, ty;
        if (bs > 16) bs = 16;
        if (bs < 10) bs = 10;
        bx = x + w - bs - 2;
        by = y + 2;
        ui_round_rect(bx, by, bs, bs, 3, t->good);
        tw = text_width("\xE2\x9C\x93", 1);
        ty = by + (bs - text_line_height(1)) / 2;
        if (ty < by) ty = by;
        text_draw(bx + (bs - tw) / 2, ty, "\xE2\x9C\x93", 1, 0xFFFF);
    }
    if (favorite) {
        text_draw(x + 4, y + 2, "\xE2\x98\x85", 1, t->warn);
    }
}

void ui_check(const Theme *t, int x, int y, int on, const char *label, int focused)
{
    port_rect(x, y, 18, 18, on ? t->accent : t->panel_hi);
    if (on) text_draw(x + 3, y, "\xE2\x9C\x93", 1, t->on_accent);
    if (focused) {
        port_rect(x - 2, y - 2, 22, 2, t->selection);
        port_rect(x - 2, y + 18, 22, 2, t->selection);
    }
    text_draw(x + 26, y, label ? label : "", 1, t->text);
}

void ui_empty(const Theme *t, int x, int y, int w, int h, const char *title,
              const char *sub)
{
    int ty = y + h / 2 - 30;
    ui_panel(t, x, y, w, h, t->bg_alt, t->panel);
    text_draw_center(x, ty, w, title, 2, t->text);
    if (sub) text_draw_center(x, ty + 34, w, sub, 1, t->text_dim);
}

/* Half-width of the jellyfish bell, one row per entry (r = 30). */
static const uint8_t g_bell_half[30] = {
     7, 10, 13, 14, 16, 18, 19, 20, 21, 22,
    23, 24, 24, 25, 25, 26, 27, 27, 27, 28,
    28, 28, 29, 29, 29, 29, 29, 29, 29, 30
};

void ui_loading(const Theme *t, int x, int y, int w, int h, const char *label,
                int frame)
{
    int cx = x + w / 2;
    int top = y + h / 2 - 46;
    int i, k;
    for (i = 0; i < 30; i++) {
        int half = g_bell_half[i];
        port_rect(cx - half, top + i, half * 2, 1, t->accent);
    }
    port_rect(cx - 30, top + 30, 60, 1, t->accent_dim);
    /* Five tentacles, tips drifting with a slow triangle wave. */
    for (k = -2; k <= 2; k++) {
        int phase = ((frame / 8) + k * 4 + 16) % 16;
        int sway = phase < 8 ? phase - 4 : 12 - phase;
        for (i = 0; i < 13; i++) {
            int dx = sway * i / 24;
            port_rect(cx + k * 10 + dx, top + 31 + i * 2, 2, 2, t->accent);
        }
    }
    text_draw_center(x, top + 68, w, label ? label : "Loading...", 1,
                     t->text_dim);
    {
        int bw = 200;
        int bx = cx - bw / 2;
        int by = top + 88;
        int seg = 56;
        int travel = bw - seg;
        int pos = (int)((unsigned)frame * 3u % (unsigned)(travel * 2));
        if (pos > travel) pos = travel * 2 - pos;
        ui_round_rect(bx, by, bw, 4, 2, t->bar_bg);
        ui_round_rect(bx + pos, by, seg, 4, 2, t->accent);
        port_rect(bx + pos + seg - 12, by, 12, 4,
                  ui_mix(t->accent, 0xFFFF, 1, 3));
    }
}

void ui_error(const Theme *t, int x, int y, int w, int h, const char *title,
              const char *msg, const char *hint)
{
    ui_panel(t, x, y, w, h, t->bg_alt, t->bad);
    text_draw_center(x, y + 18, w, title ? title : "Something went wrong", 2, t->bad);
    if (msg && msg[0]) text_draw_wrapped(x + 16, y + 52, w - 32, 1, t->text, msg, 3);
    if (hint && hint[0]) text_draw_center(x, y + h - 26, w, hint, 1, t->text_dim);
}

void ui_scrollbar(const Theme *t, int x, int y, int h, int offset, int total,
                  int visible)
{
    int bar_h, max_off, pos;
    if (total <= visible || h <= 4) return;
    bar_h = PF_MAXV(16, h * visible / total);
    if (bar_h > h) bar_h = h;
    max_off = total - visible;
    if (offset < 0) offset = 0;
    else if (offset > max_off) offset = max_off;
    pos = y + (h - bar_h) * offset / max_off;
    if (pos + bar_h > y + h) pos = y + h - bar_h;
    ui_round_rect(x, y, 3, h, 1, t->bar_bg);
    ui_round_rect(x, pos, 3, bar_h, 1, t->bar_fg);
}

void ui_toast(const Theme *t, const char *msg, int bad)
{
    int y = PORT_SCREEN_H - UI_FOOTER_H - 30;
    int w;
    char buf[180];
    if (!msg) return;
    text_ellipsize(buf, sizeof(buf), msg, PORT_SCREEN_W - 60, 1);
    w = text_width(buf, 1) + 24;
    ui_panel(t, (PORT_SCREEN_W - w) / 2, y, w, 24, bad ? t->bad : t->panel_hi,
             bad ? t->text : t->accent);
    text_draw_center((PORT_SCREEN_W - w) / 2, y + 3, w, buf, 1,
                     bad ? 0xFFFF : t->text);
}

/* Corner badge for a dropped link while the picture owns the screen: a small
 * Wi-Fi symbol under a red slash, so nothing covers the video. */
void ui_link_lost(const Theme *t)
{
    link_lost_badge(t, PORT_SCREEN_W - UI_MARGIN - 16, UI_MARGIN);
}

void ui_tabs_ex(const Theme *t, int x, int y, int w, int h,
                const char *const *labels, int count, int active, int focus)
{
    int i, tw, line;
    if (!t || count <= 0 || w <= 0 || h <= 0) return;
    ui_glass_panel(t, x, y, w, h, h / 2);
    tw = w / count;
    line = text_line_height(1);
    for (i = 0; i < count; i++) {
        int tx = x + i * tw;
        int ty = y + (h - line) / 2;
        if (i == active) {
            int r = (h - 2) / 2;
            if (focus)
                ui_focus_tile(t, tx + 4, y + 1, tw - 8, h - 2, r);
            else {
                ui_round_alpha(tx + 4, y + 1, tw - 8, h - 2, r,
                               t->accent_dim, 185);
                ui_ring_alpha(tx + 4, y + 1, tw - 8, h - 2, r, 1,
                              ui_mix(t->accent, t->text, 1, 3), 190);
                ui_round_alpha(tx + 5, y + 2, tw - 10, (h - 2) / 2,
                               r > 1 ? r - 1 : 1, t->accent, 28);
            }
            if (focus) {
                const char *name = labels[i] ? labels[i] : "";
                int nw = text_width(name, 1);
                text_draw_shadow(tx + (tw - nw) / 2, ty, name, 1, 0xFFFF,
                                 0x0000);
            } else {
                text_draw_center(tx, ty, tw, labels[i] ? labels[i] : "", 1,
                                 t->text);
            }
        } else {
            text_draw_center(tx, ty, tw, labels[i] ? labels[i] : "", 1,
                             t->text_dim);
        }
    }
}

void ui_tabs(const Theme *t, int x, int y, int w, int h,
             const char *const *labels, int count, int active)
{
    ui_tabs_ex(t, x, y, w, h, labels, count, active, 0);
}

void ui_stat_tile(const Theme *t, int x, int y, int w, int h,
                  const char *label, const char *value, const char *sub,
                  uint16_t value_color)
{
    int pad = 7;
    int ly = y + 4;
    int vy = ly + text_line_height(1);
    ui_panel(t, x, y, w, h, t->panel, t->panel_hi);
    text_draw_max(x + pad, ly, label ? label : "", 1, t->text_dim, w - pad * 2);
    text_draw_max(x + pad, vy, value ? value : "", 1,
                  value_color ? value_color : t->text, w - pad * 2);
    if (sub && sub[0])
        text_draw_max(x + pad, vy + text_line_height(1), sub, 1,
                      t->text_faint, w - pad * 2);
}

void ui_sparkline(const Theme *t, int x, int y, int w, int h,
                  const uint32_t *values, int count, int head,
                  unsigned max_value, uint16_t color)
{
    int i, n, oldest;
    unsigned peak = max_value;
    if (!values || count <= 0 || w <= 0 || h <= 4) return;
    n = count;
    if (n > w / 2) n = w / 2;
    if (n <= 0) return;
    if (!peak) {
        for (i = 0; i < count; i++)
            if (values[i] > peak) peak = values[i];
    }
    if (!peak) peak = 1;
    oldest = (head - n + count * 2) % count;
    ui_round_rect(x, y, w, h, 2, t->bar_bg);
    for (i = 0; i < n; i++) {
        int idx = (oldest + i) % count;
        unsigned v = values[idx];
        int bh = (int)((unsigned long long)v * (unsigned)(h - 4) / peak);
        int bx = x + i * w / n;
        int bw = w / n;
        if (bw < 1) bw = 1;
        if (bh < 1 && v) bh = 1;
        if (bh > 0) port_rect(bx, y + h - 2 - bh, bw, bh, color);
    }
    port_rect(x, y + h - 1, w, 1, t->bar_fg);
}

void ui_dim(const Theme *t)
{
    (void)t;
    port_rect_alpha(0, 0, PORT_SCREEN_W, PORT_SCREEN_H, 0x0000, 150);
}

void ui_key_hint(const Theme *t, int x, int y, const char *key, const char *label)
{
    int kw = text_width(key, 1) + 8;
    port_rect(x, y, kw, 14, t->panel_hi);
    text_draw(x + 4, y + 1, key, 1, t->text_dim);
    text_draw(x + kw + 5, y + 1, label, 1, t->text_faint);
}
