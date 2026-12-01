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

static uint32_t g_page_enter_ms;

void ui_page_enter(void)
{
    g_page_enter_ms = port_now_ms();
}

void ui_background(const Theme *t, int frame)
{
    (void)frame;
    ui_gradient_v(0, 0, PORT_SCREEN_W, PORT_SCREEN_H,
                  ui_mix(t->bg_alt, 0xFFFF, 1, 12), t->bg);
    port_rect_alpha(0, 0, PORT_SCREEN_W, 72, t->accent, 6);
    port_rect_alpha(0, PORT_SCREEN_H - 76, PORT_SCREEN_W, 76, t->shadow, 42);
}

void ui_fill(const Theme *t, int x, int y, int w, int h, uint16_t color)
{
    (void)t;
    port_rect(x, y, w, h, color);
}

void ui_panel(const Theme *t, int x, int y, int w, int h, uint16_t fill,
              uint16_t border)
{
    int r = w < 8 || h < 8 ? 2 : 3;
    if (border) ui_round_rect(x, y, w, h, r, border);
    if (w > 2 && h > 2) ui_round_rect(x + 1, y + 1, w - 2, h - 2, r - 1, fill);
    if (w > 6 && h > 4) {
        port_rect(x + 3, y + 1, w - 6, 1, ui_mix(fill, 0xFFFF, 1, 12));
        port_rect(x + 3, y + h - 2, w - 6, 1, ui_mix(fill, t->shadow, 1, 8));
    }
}

static int g_status_vpn;

void ui_status_vpn(int state)
{
    g_status_vpn = state;
}

void ui_header(const Theme *t, const char *title, const char *right)
{
    char tbuf[96];
    int pct = ui_ease(ui_anim_pct(g_page_enter_ms, 180));
    int line = PORT_SCREEN_W * pct / 100;
    int vpn_w = g_status_vpn ? 36 : 0;
    int ty = (UI_HEADER_H - text_line_height(1)) / 2;
    ui_gradient_v(0, 0, PORT_SCREEN_W, UI_HEADER_H,
                  ui_mix(t->bg_alt, 0xFFFF, 1, 16), t->bg_alt);
    port_rect(0, UI_HEADER_H - 1, PORT_SCREEN_W, 1, t->panel);
    if (line > 0) {
        port_rect_alpha(0, UI_HEADER_H - 4, line, 3, t->accent, 26);
        port_rect(0, UI_HEADER_H - 2, line, 2, t->accent);
        if (line > 18 && pct < 100)
            port_rect(line - 18, UI_HEADER_H - 2, 18, 2, t->selection);
    }
    if (!title) title = "";
    text_ellipsize(tbuf, sizeof(tbuf), title, PORT_SCREEN_W - 190 - vpn_w, 1);
    text_draw_shadow(UI_MARGIN, ty, tbuf, 1, t->text, t->shadow);
    if (g_status_vpn) {
        int cw = 32;
        int mem = g_status_vpn == 2 ? t->good :
                  (g_status_vpn == 3 ? t->bad : t->warn);
        int cx = PORT_SCREEN_W - UI_MARGIN - cw;
        int ch = text_line_height(1) + 6;
        int cy = (UI_HEADER_H - ch) / 2;
        ui_round_rect(cx, cy, cw, ch, 3, t->panel);
        port_rect(cx + 5, cy + (ch - 4) / 2, 4, 4, mem);
        text_draw(cx + 12, cy + 3, "VPN", 1, t->text_dim);
    }
    if (right && right[0]) {
        char rbuf[64];
        int w;
        text_ellipsize(rbuf, sizeof(rbuf), right, 170 - vpn_w, 1);
        w = text_width(rbuf, 1);
        text_draw(PORT_SCREEN_W - UI_MARGIN - w - vpn_w, ty, rbuf, 1,
                  t->text_dim);
    }
}

void ui_footer(const Theme *t, const char *hints)
{
    int y = PORT_SCREEN_H - UI_FOOTER_H;
    ui_gradient_v(0, y, PORT_SCREEN_W, UI_FOOTER_H, t->bg_alt, t->bg);
    port_rect(0, y, PORT_SCREEN_W, 1, ui_mix(t->panel_hi, t->accent, 1, 8));
    if (hints && hints[0]) {
        char buf[200];
        text_ellipsize(buf, sizeof(buf), hints, PORT_SCREEN_W - 20, 1);
        text_draw(UI_MARGIN, y + (UI_FOOTER_H - text_line_height(1)) / 2, buf, 1, t->text_dim);
    }
}

void ui_footer2(const Theme *t, const char *left, const char *right)
{
    int y = PORT_SCREEN_H - UI_FOOTER_H;
    ui_gradient_v(0, y, PORT_SCREEN_W, UI_FOOTER_H, t->bg_alt, t->bg);
    port_rect(0, y, PORT_SCREEN_W, 1, ui_mix(t->panel_hi, t->accent, 1, 8));
    if (left && left[0]) {
        char buf[220];
        text_ellipsize(buf, sizeof(buf), left, 230, 1);
        text_draw(UI_MARGIN, y + (UI_FOOTER_H - text_line_height(1)) / 2, buf, 1, t->accent);
    }
    if (right && right[0]) {
        char buf[200];
        int w;
        text_ellipsize(buf, sizeof(buf), right, (left && left[0]) ? 220 : 460, 1);
        w = text_width(buf, 1);
        text_draw(PORT_SCREEN_W - UI_MARGIN - w,
                  y + (UI_FOOTER_H - text_line_height(1)) / 2, buf, 1,
                  t->text_dim);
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
    uint16_t top = focused ? ui_mix(t->accent, 0xFFFF, 1, 5)
                           : ui_mix(t->panel_hi, 0xFFFF, 1, 10);
    uint16_t bottom = focused ? t->accent : t->panel;
    uint16_t fg = focused ? t->on_accent : (enabled ? t->text : t->text_faint);
    char buf[80];
    int tw;
    int pulse = ui_focus_pulse(40, 36);
    if (focused) {
        port_rect_alpha(x - 2, y - 2, w + 4, h + 4, t->accent, pulse);
        port_rect_alpha(x - 1, y - 1, w + 2, h + 2, 0xFFFF, pulse / 3);
    }
    ui_round_rect(x, y, w, h, 3, focused ? t->selection : t->panel);
    ui_gradient_round(x + 1, y + 1, w - 2, h - 2, 2, top, bottom);
    port_rect(x + 3, y + 1, w - 6, 1, focused ? 0xFFFF : t->panel_hi);
    text_ellipsize(buf, sizeof(buf), label ? label : "", w - 12, 1);
    tw = text_width(buf, 1);
    text_draw(x + (w - tw) / 2, y + (h - text_line_height(1)) / 2 + 1,
              buf, 1, fg);
    (void)enabled;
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
        q.u1 = 65535;
        q.v1 = (uint16_t)(192 * 65536 / 256 - 1);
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
        int pulse = ui_focus_pulse(24, 34);
        /* The glow is a frame around the card, so the artwork itself never
         * gets washed out while the focus pulses. */
        port_rect_alpha(x - 6, y - 6, w + 12, 3, t->accent, pulse);
        port_rect_alpha(x - 6, y + h + 3, w + 12, 3, t->accent, pulse);
        port_rect_alpha(x - 6, y - 6, 3, h + 12, t->accent, pulse);
        port_rect_alpha(x + w + 3, y - 6, 3, h + 12, t->accent, pulse);
        port_rect(x - 2, y - 2, w + 4, 2, t->accent);
        port_rect(x - 2, y + h, w + 4, 2, t->accent);
        port_rect(x - 2, y, 2, h, t->accent);
        port_rect(x + w, y, 2, h, t->accent);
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
    int bar_h;
    if (total <= visible || h <= 4) return;
    bar_h = PF_MAXV(16, h * visible / total);
    if (bar_h > h) bar_h = h;
    ui_round_rect(x, y, 3, h, 1, t->bar_bg);
    ui_round_rect(x, y + (h - bar_h) * offset / (total - visible), 3, bar_h, 1,
                  t->bar_fg);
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

void ui_offline(const Theme *t)
{
    int y = PORT_SCREEN_H - UI_FOOTER_H - 20;
    port_rect(0, y, PORT_SCREEN_W, 18, t->warn);
    text_draw_center(0, y + 1, PORT_SCREEN_W,
                     "Wi-Fi disconnected", 1, 0x0000);
}

/* Corner badge for a dropped link while the picture owns the screen: a small
 * Wi-Fi symbol under a red slash, so nothing covers the video. */
void ui_link_lost(const Theme *t)
{
    int s = 16;
    int x = PORT_SCREEN_W - UI_MARGIN - s;
    int y = UI_MARGIN;
    int i;
    ui_round_rect(x, y, s, s, 3, 0x0000);
    port_rect(x + 3, y + 4, 10, 2, t->text);
    port_rect(x + 4, y + 7, 8, 2, t->text);
    port_rect(x + 5, y + 10, 6, 2, t->text);
    for (i = 0; i < 12; i++)
        port_rect(x + 2 + i, y + 13 - i, 3, 1, t->bad);
}

void ui_tabs(const Theme *t, int x, int y, int w, int h,
             const char *const *labels, int count, int active)
{
    int i;
    int tw;
    if (count <= 0) return;
    ui_round_rect(x, y, w, h, 3, t->panel);
    tw = w / count;
    for (i = 0; i < count; i++) {
        int tx = x + i * tw;
        int ty = y + (h - text_line_height(1)) / 2;
        if (i == active) {
            ui_gradient_round(tx + 1, y + 1, tw - 2, h - 2, 2,
                              ui_mix(t->panel_hi, t->accent, 1, 22), t->panel_hi);
            port_rect(tx + 8, y + h - 2, tw - 16, 2, t->accent);
        }
        text_draw_center(tx, ty, tw, labels[i] ? labels[i] : "", 1,
                         i == active ? t->text : t->text_dim);
    }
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
