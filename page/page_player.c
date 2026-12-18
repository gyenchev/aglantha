/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "page/page.h"
#include "base/log.h"
#include "view/widget.h"
#include "view/buttons.h"
#include "view/font.h"
#include "view/text.h"
#include "port/port.h"

/* The PSP-style control panel overlays the film; the bottom status strip keeps
 * subtitles clear while the overlay is visible.  Geometry follows the UI size;
 * the glass pictograms keep their pixel size so they stay legible. */
static int osd_px(const App *a, int v)
{
    if (!a || a->cfg.ui_size <= 0) return v;
    if (a->cfg.ui_size >= 2) return (v * 2 + 1) / 3;
    return (v * 4 + 2) / 5;
}

/* Keep a little air below descenders on the smallest UI size. */
static int osd_row_h(const App *a)
{
    int h = osd_px(a, 20);
    int min = text_line_height(1) + 2;
    return h < min ? min : h;
}

#define OSD_H(a)        osd_px(a, 88)
#define OSD_Y(a)        (PORT_SCREEN_H - OSD_H(a))

#define PANEL_X     36
#define PANEL_W     (PORT_SCREEN_W - 72)
#define PANEL_H(a)      osd_px(a, 224)
#define PANEL_ROW_H(a)  osd_row_h(a)

#define OSD_HIDE_MS 4000
#define BOOST_HINT_MS 2000

enum {
    SROW_TRACK = 0,
    SROW_RENDER,
    SROW_SIZE,
    SROW_POS,
    SROW_OUTLINE,
    SROW_BG,
    SROW_DELAY,
    SROW_RESET,
    SROW_COUNT
};

enum {
    VROW_QUALITY = 0,
    VROW_AUDIO,
    VROW_CHAPTERS,
    VROW_BUFFER,
    VROW_CACHE,
    VROW_INFO,
    VROW_COUNT
};

/* ------------------------------------------------------- osd icon helpers */
static void osd_text_shadow(const Theme *t, int x, int y, const char *s,
                            uint16_t color)
{
    text_draw(x + 1, y + 2, s, 1, t->shadow);
    text_draw(x, y, s, 1, color);
}

static void osd_text_shadow_right(const Theme *t, int right, int y,
                                  const char *s, uint16_t color)
{
    osd_text_shadow(t, right - text_width(s, 1), y, s, color);
}

static void osd_text_shadow_center(const Theme *t, int x, int y, int w,
                                   const char *s, uint16_t color)
{
    osd_text_shadow(t, x + (w - text_width(s, 1)) / 2, y, s, color);
}

/* Controller glyphs carry their own colour, so they are omitted from the
 * shadow copy instead of being drawn twice. */
static void osd_hint_shadow_center(const Theme *t, int y, const char *s,
                                   uint16_t color)
{
    char shadow[160];
    size_t si = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p && si + 4 < sizeof(shadow)) {
        if (p[0] == 0xEE && p[1] == 0x80 && p[2] >= 0x80 && p[2] <= 0x8B) {
            shadow[si++] = ' ';
            shadow[si++] = ' ';
            shadow[si++] = ' ';
            p += 3;
        } else {
            shadow[si++] = (char)*p++;
        }
    }
    shadow[si] = 0;
    text_draw(1 + (PORT_SCREEN_W - text_width(s, 1)) / 2,
              y + 2, shadow, 1, t->shadow);
    text_draw((PORT_SCREEN_W - text_width(s, 1)) / 2, y, s, 1, color);
}

static int osd_chapter_target(const App *a, int dir, long long *target)
{
    long long pos = app_video_position_ticks(a);
    return pf_chapter_step(a->chapters, a->chapter_count, pos, dir,
                           10 * 10000000LL, target) == 0;
}

/* Filled triangle with the soft drop shadow used by the glass icons. */
static void osd_triangle(int x, int y, int w, int h, int dir, uint16_t color)
{
    int i, half = (h + 1) / 2;
    for (i = 0; i < h; i++) {
        int t = i < half ? i : h - 1 - i;
        int span = (t + 1) * w / half;
        if (span < 1) span = 1;
        if (dir > 0) {
            port_rect_alpha(x + 1, y + i + 2, span, 1, 0x0000, 125);
            port_rect(x, y + i, span, 1, color);
        } else {
            port_rect_alpha(x + w - span + 1, y + i + 2, span, 1, 0x0000, 125);
            port_rect(x + w - span, y + i, span, 1, color);
        }
    }
}

static void osd_icon_rect(int x, int y, int w, int h, uint16_t color)
{
    port_rect_alpha(x + 1, y + 2, w, h, 0x0000, 120);
    port_rect(x, y, w, h, color);
}

static void osd_icon_round(int x, int y, int w, int h, int r, uint16_t color)
{
    ui_round_alpha(x + 1, y + 2, w, h, r, 0x0000, 120);
    ui_round_rect(x, y, w, h, r, color);
}

static void osd_icon_subs(int cx, int cy, uint16_t color)
{
    int x = cx - 14, y = cy - 11;
    ui_ring_alpha(x + 1, y + 2, 28, 21, 5, 2, 0x0000, 125);
    osd_icon_rect(x + 5, y + 21, 8, 2, color);
    osd_icon_rect(x + 5, y + 23, 4, 2, color);
    ui_ring_alpha(x, y, 28, 21, 5, 2, color, 255);
    port_rect(x + 6, y + 7, 16, 2, color);
    port_rect(x + 6, y + 12, 10, 2, color);
    port_rect(x + 18, y + 12, 4, 2, color);
}

static void osd_icon_video(int cx, int cy, uint16_t color)
{
    int i;
    for (i = 0; i < 3; i++) {
        int yy = cy - 8 + i * 8;
        osd_icon_rect(cx - 14, yy, 28, 2, color);
        osd_icon_round(cx - 8 + i * 7, yy - 4, 5, 10, 1, color);
    }
}

static void osd_icon_ch_prev(int cx, int cy, uint16_t color)
{
    osd_icon_round(cx - 9, cy - 11, 3, 22, 1, color);
    osd_triangle(cx - 4, cy - 11, 12, 22, -1, color);
}

static void osd_icon_ch_next(int cx, int cy, uint16_t color)
{
    osd_triangle(cx - 8, cy - 11, 12, 22, 1, color);
    osd_icon_round(cx + 6, cy - 11, 3, 22, 1, color);
}

/* sel: PF_OSD_REW30 .. PF_OSD_FWD30. */
static void osd_transport_icon(int sel, int cx, int cy, int paused,
                               uint16_t color, int chapter)
{
    int h = 22, i;
    switch (sel) {
    case PF_OSD_REW30:
        if (chapter) osd_icon_ch_prev(cx, cy, color);
        else for (i = 0; i < 2; i++)
            osd_triangle(cx - 13 + i * 14, cy - h / 2, 12, h, -1, color);
        break;
    case PF_OSD_FWD30:
        if (chapter) osd_icon_ch_next(cx, cy, color);
        else for (i = 0; i < 2; i++)
            osd_triangle(cx - 13 + i * 14, cy - h / 2, 12, h, 1, color);
        break;
    case PF_OSD_REW10:
        osd_triangle(cx - 6, cy - h / 2, 13, h, -1, color);
        break;
    case PF_OSD_FWD10:
        osd_triangle(cx - 6, cy - h / 2, 13, h, 1, color);
        break;
    default:
        if (paused) {
            osd_triangle(cx - 6, cy - h / 2, 14, h, 1, color);
        } else {
            osd_icon_round(cx - 10, cy - h / 2, 7, h, 2, color);
            osd_icon_round(cx + 3, cy - h / 2, 7, h, 2, color);
        }
        break;
    }
}

static void osd_status_icon(int cx, int cy, int h, int paused,
                            uint16_t color)
{
    if (paused) {
        osd_triangle(cx - h / 4, cy - h / 4, h / 2 + 1, h / 2, 1, color);
    } else {
        int bw = h / 6 > 0 ? h / 6 : 2;
        int bh = h / 2;
        ui_round_rect(cx - bw - 1, cy - bh / 2, bw, bh, 1, color);
        ui_round_rect(cx + 1, cy - bh / 2, bw, bh, 1, color);
    }
}

static void clock_text(char *buf, size_t cap, long long ticks)
{
    long long s = ticks / 10000000LL;
    int h, m, sec;
    if (s < 0) s = 0;
    h = (int)(s / 3600);
    m = (int)((s / 60) % 60);
    sec = (int)(s % 60);
    if (h > 0) snprintf(buf, cap, "%d:%02d:%02d", h, m, sec);
    else snprintf(buf, cap, "%02d:%02d", m, sec);
}

/* ------------------------------------------------------ track/menu helpers */

static const char *bitrate_name(int kbps)
{
    if (kbps <= 500) return "Low";
    if (kbps <= 1000) return "Medium";
    if (kbps <= 2000) return "High";
    return "Max";
}

static void sub_choice_label(const App *a, int index, char *buf, size_t cap)
{
    const Track *t;
    if (index == -1) {
        snprintf(buf, cap, "Off");
        return;
    }
    if (index == -2) {
        snprintf(buf, cap, "Auto (server)");
        return;
    }
    t = app_player_track(a, 1, index);
    if (!t) {
        snprintf(buf, cap, "Track %d", index);
        return;
    }
    track_label(t, 1, buf, cap);
    if (t->codec[0]) {
        size_t n = strlen(buf);
        snprintf(buf + n, cap - n, " · %s%s", t->codec,
                 track_is_text_subtitle(t) ? "" : " (image)");
    } else if (!track_is_text_subtitle(t)) {
        size_t n = strlen(buf);
        snprintf(buf + n, cap - n, " (image)");
    }
}

static void audio_choice_label(const App *a, int index, char *buf, size_t cap)
{
    const Track *t;
    if (index == -2) {
        snprintf(buf, cap, "Auto (server)");
        return;
    }
    t = app_player_track(a, 0, index);
    if (!t) {
        snprintf(buf, cap, "Track %d", index);
        return;
    }
    track_label(t, 0, buf, cap);
    if (t->codec[0]) {
        size_t n = strlen(buf);
        snprintf(buf + n, cap - n, " · %s", t->codec);
    }
}

static int sub_choices(const App *a, int *out, int cap)
{
    const Track *tracks;
    int n = 0, count = 0, i;
    tracks = app_player_tracks(a, &count);
    if (n < cap) out[n++] = -1;
    for (i = 0; i < count && n < cap; i++)
        if (tracks[i].type == 1) out[n++] = tracks[i].index;
    return n;
}

static int audio_choices(const App *a, int *out, int cap)
{
    const Track *tracks;
    int n = 0, count = 0, i;
    tracks = app_player_tracks(a, &count);
    if (n < cap) out[n++] = -2;
    for (i = 0; i < count && n < cap; i++)
        if (tracks[i].type == 0) out[n++] = tracks[i].index;
    return n;
}

static int choice_pos(const int *values, int count, int value)
{
    int i;
    for (i = 0; i < count; i++)
        if (values[i] == value) return i;
    return -1;
}

static void cycle_index(int *value, int count, int dir)
{
    if (count <= 0) return;
    *value = (*value + dir + count) % count;
}

static const char *option_label(const SettingsOptions *options, int value)
{
    return settings_option_label(options,
                                 settings_find_index(options, value));
}

static void player_title(const App *a, char *buf, size_t cap)
{
    const Item *it = &a->player_item;
    if (it->type == PF_ITEM_EPISODE && it->series_name[0])
        snprintf(buf, cap, "%s · S%dE%d%s%s", it->series_name,
                 it->season_number, it->episode_number,
                 it->name[0] ? " · " : "", it->name);
    else
        snprintf(buf, cap, "%s", it->name[0] ? it->name : "Playback");
}

static void osd_label(const App *a, char *buf, size_t cap)
{
    int sub;
    long long target;
    switch (a->video_osd_sel) {
    case PF_OSD_REW30:
        snprintf(buf, cap, "%s",
                 osd_chapter_target(a, -1, &target) ? "Previous chapter"
                                                    : "Back 30 seconds");
        break;
    case PF_OSD_REW10: snprintf(buf, cap, "Back 10 seconds"); break;
    case PF_OSD_PLAY:
        snprintf(buf, cap, "%s", a->video_paused ? "Resume" : "Pause");
        break;
    case PF_OSD_FWD10: snprintf(buf, cap, "Forward 10 seconds"); break;
    case PF_OSD_FWD30:
        snprintf(buf, cap, "%s",
                 osd_chapter_target(a, 1, &target) ? "Next chapter"
                                                   : "Forward 30 seconds");
        break;
    case PF_OSD_SUBS:
        sub = app_player_active_sub(a);
        {
            char val[64];
            sub_choice_label(a, sub, val, sizeof(val));
            snprintf(buf, cap, "Subtitles: %s", val);
        }
        break;
    case PF_OSD_VIDEO:
        snprintf(buf, cap, "Video: %d kbps", a->cfg.bitrate_kbps);
        break;
    default: buf[0] = 0; break;
    }
}

/* ----------------------------------------------------------- osd drawing */

/* ----------------------------------------------------------- osd drawing */

static void draw_seek_rail_at(const App *a, const Theme *t, long long pos,
                              long long total, int rail_x, int rail_y,
                              int rail_w)
{
    int pct = total > 0 ? (int)(pos * 100 / total) : 0;
    int i;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    ui_round_alpha(rail_x - 1, rail_y - 1, rail_w + 2, 6, 3, 0x0000, 150);
    ui_round_alpha(rail_x, rail_y, rail_w, 4, 2,
                   ui_mix(t->panel, t->bar_bg, 1, 2), 220);
    if (a->buffer_valid && total > 0) {
        long long b0 = a->buffer_start_ticks;
        long long b1 = a->buffer_end_ticks;
        if (b0 < 0) b0 = 0;
        if (b1 > total) b1 = total;
        if (b1 > b0) {
            int bx = rail_x + (int)((long long)rail_w * b0 / total);
            int bw = (int)((long long)rail_w * (b1 - b0) / total);
            if (bw < 1) bw = 1;
            port_rect(bx, rail_y, bw, 4, ui_mix(t->accent, t->text, 2, 5));
        }
    }
    if (pct > 0) {
        int fw = rail_w * pct / 100;
        if (fw < 1) fw = 1;
        ui_round_rect(rail_x, rail_y, fw, 4, 2, t->accent);
    }
    if (total > 0) {
        for (i = 0; i < a->chapter_count; i++) {
            long long start_ticks = a->chapters[i].start_ticks;
            int x;
            if (start_ticks <= 0 || start_ticks >= total) continue;
            x = rail_x + (int)((long long)rail_w * start_ticks / total);
            if (x < rail_x + 1 || x >= rail_x + rail_w - 1) continue;
            port_rect_alpha(x, rail_y - 2, 1, 2, t->text, 210);
            port_rect_alpha(x, rail_y + 4, 1, 2, t->accent, 190);
        }
    }
    {
        int px = rail_x + rail_w * pct / 100;
        if (px < rail_x + 2) px = rail_x + 2;
        if (px > rail_x + rail_w - 2) px = rail_x + rail_w - 2;
        ui_round_alpha(px - 3, rail_y - 1, 8, 8, 4, 0x0000, 70);
        ui_round_rect(px - 4, rail_y - 2, 8, 8, 4, t->text);
        ui_round_rect(px - 2, rail_y, 4, 4, 2, t->accent);
    }
}

#define BATTERY_TTL_MS    10000
#define BATTERY_RESUME_MS 3000

/* Battery glyph plus percentage for the deck's title row.  Returns the left
 * edge it used, or 0 when the console has no reading.
 * scePowerGetBatteryLifePercent has been reported to crash consoles right after
 * standby, so a reading lives for ten seconds and is not refreshed for a moment
 * after a resume. */
static int draw_battery(const App *a, const Theme *t, int right, int y)
{
    static int pct = -1;        /* -1 unread, -2 unavailable, else 0..100 */
    static int charging;
    static uint32_t read_at;
    uint32_t now = port_now_ms();
    char value[8];
    uint16_t color;
    int p, c, x, tx, icon_y, fw, bx, by;
    const int inner = 14;

    if ((pct == -1 || (int32_t)(now - read_at) >= BATTERY_TTL_MS) &&
        !(a->resumed_at &&
          (int32_t)(now - a->resumed_at) < BATTERY_RESUME_MS)) {
        read_at = now;
        if (port_battery(&p, &c)) {
            pct = p;
            charging = c;
        } else {
            pct = -2;
        }
    }
    if (pct < 0) return 0;

    snprintf(value, sizeof(value), "%d%%", pct);
    color = pct <= 20 ? t->warn : t->text_dim;
    x = right - 18 - 4 - text_width(value, 1) - (charging ? 10 : 0);
    icon_y = y + (text_line_height(1) - 9) / 2;

    port_rect(x, icon_y, 18, 1, color);
    port_rect(x, icon_y + 8, 18, 1, color);
    port_rect(x, icon_y, 1, 9, color);
    port_rect(x + 17, icon_y, 1, 9, color);
    port_rect(x + 18, icon_y + 3, 2, 3, color);
    fw = inner * pct / 100;
    if (pct > 0 && fw < 1) fw = 1;
    if (fw > 0) port_rect(x + 2, icon_y + 2, fw, 5, color);

    tx = x + 18 + 4;
    text_draw(tx, y, value, 1, color);
    if (charging) {
        /* A plug after the percentage reads better than a bolt squeezed in
         * next to the battery nub at this size. */
        bx = tx + text_width(value, 1) + 4;
        by = icon_y;
        port_rect(bx + 1, by, 1, 2, t->good);
        port_rect(bx + 4, by, 1, 2, t->good);
        port_rect(bx, by + 2, 6, 4, t->good);
        port_rect(bx + 2, by + 6, 2, 2, t->good);
    }
    return x;
}

static int osd_control_cx(const App *a, int sel, int bstep, int tstep)
{
    (void)a;
    switch (sel) {
    case PF_OSD_SUBS: return PORT_SCREEN_W / 2 - tstep / 2;
    case PF_OSD_VIDEO: return PORT_SCREEN_W / 2 + tstep / 2;
    case PF_OSD_REW30: return PORT_SCREEN_W / 2 - 2 * bstep;
    case PF_OSD_REW10: return PORT_SCREEN_W / 2 - bstep;
    case PF_OSD_PLAY: return PORT_SCREEN_W / 2;
    case PF_OSD_FWD10: return PORT_SCREEN_W / 2 + bstep;
    case PF_OSD_FWD30: return PORT_SCREEN_W / 2 + 2 * bstep;
    default: return PORT_SCREEN_W / 2;
    }
}

static void draw_status_overlay(App *a, const Theme *t)
{
    char title[220], tbuf[220], cur[24], tot[24], timebuf[64], chap[32];
    long long pos = app_video_position_ticks(a);
    long long total = a->player_item.runtime_ticks;
    int margin = osd_px(a, 14);
    int top_h = osd_px(a, 40);
    int grad_start = PORT_SCREEN_H - osd_px(a, 66);
    int y, battery_x, title_max;
    int ph = osd_px(a, 24);
    int rail_y = PORT_SCREEN_H - osd_px(a, 9);
    int pill_y, sw, idx, ty;

    if (ph < 16) ph = 16;
    if (top_h < 24) top_h = 24;
    for (y = 0; y < top_h; y++) {
        int alpha = 152 * (top_h - y) / top_h;
        port_rect_alpha(0, y, PORT_SCREEN_W, 1, 0x0000, (uint8_t)alpha);
    }
    port_rect_alpha(0, 0, PORT_SCREEN_W, 1, t->text, 24);

    player_title(a, title, sizeof(title));
    battery_x = draw_battery(a, t, PORT_SCREEN_W - margin, osd_px(a, 5));
    title_max = (battery_x ? battery_x : PORT_SCREEN_W - margin) - margin -
                osd_px(a, 8);
    if (title_max < 40) title_max = 40;
    text_ellipsize(tbuf, sizeof(tbuf), title, title_max, 1);
    osd_text_shadow(t, margin, osd_px(a, 5), tbuf, t->text);

    for (y = grad_start; y < PORT_SCREEN_H; y++) {
        int alpha = 186 * (y - (grad_start - 1)) /
                    (PORT_SCREEN_H - grad_start + 1);
        if (alpha > 190) alpha = 190;
        port_rect_alpha(0, y, PORT_SCREEN_W, 1, 0x0000, (uint8_t)alpha);
    }
    pill_y = rail_y - osd_px(a, 7) - ph;
    sw = osd_px(a, 46);
    if (sw < 30) sw = 30;
    ui_glass_pill(t, margin, pill_y, sw, ph);
    osd_status_icon(margin + sw / 2, pill_y + ph / 2, ph, a->video_paused,
                    t->text);

    idx = a->chapter_count > 0
        ? pf_chapter_index_at(a->chapters, a->chapter_count, pos) : -1;
    if (idx >= 0) {
        int cw, cx;
        snprintf(chap, sizeof(chap), "Chapter %d", idx + 1);
        cw = text_width(chap, 1) + osd_px(a, 22);
        cx = margin + sw + osd_px(a, 8);
        ui_glass_pill(t, cx, pill_y, cw, ph);
        text_draw(cx + osd_px(a, 11),
                  pill_y + (ph - text_line_height(1)) / 2, chap, 1, t->text);
    }
    clock_text(cur, sizeof(cur), pos);
    clock_text(tot, sizeof(tot), total);
    if (total > 0)
        snprintf(timebuf, sizeof(timebuf), "%s / %s", cur, tot);
    else
        snprintf(timebuf, sizeof(timebuf), "%s", cur);
    ty = pill_y + (ph - text_line_height(1)) / 2;
    osd_text_shadow_right(t, PORT_SCREEN_W - margin, ty, timebuf, t->text);
    draw_seek_rail_at(a, t, pos, total, margin, rail_y,
                      PORT_SCREEN_W - margin * 2);
}

static void draw_deck(App *a, const Theme *t)
{
    int center_y = PORT_SCREEN_H / 2 + osd_px(a, 2);
    int top_cy = center_y - osd_px(a, 49);
    int bot_cy = center_y + osd_px(a, 2);
    int caption_y = center_y + osd_px(a, 28);
    int hints_y = center_y + osd_px(a, 52);
    int tile_w = osd_px(a, 44), tile_h = osd_px(a, 36);
    int bstep = osd_px(a, 46), tstep = osd_px(a, 60);
    int sel = a->video_osd_sel;
    int sel_cx, sel_cy;
    int fx, fy, r, thick, i;
    int back_ch = osd_chapter_target(a, -1, NULL);
    int fwd_ch = osd_chapter_target(a, 1, NULL);
    char label[96], clipped[128];
    const char *hints = UI_BTN_CROSS " Select   L/R Seek   "
                        UI_BTN_CIRCLE " Close";

    if (tile_w < 32) tile_w = 32;
    if (tile_h < 28) tile_h = 28;
    if (bstep < tile_w + 4) bstep = tile_w + 4;
    if (tstep < tile_w + 6) tstep = tile_w + 6;

    sel_cx = osd_control_cx(a, sel, bstep, tstep);
    sel_cy = (sel == PF_OSD_SUBS || sel == PF_OSD_VIDEO) ? top_cy : bot_cy;
    r = osd_px(a, 9);
    if (r < 6) r = 6;
    thick = osd_px(a, 2);
    if (thick < 1) thick = 1;
    fx = sel_cx - tile_w / 2;
    fy = sel_cy - tile_h / 2;
    for (i = osd_px(a, 4); i >= 1; i--)
        ui_round_alpha(fx - i, fy - i, tile_w + i * 2, tile_h + i * 2,
                       r + i, t->accent, (uint8_t)(14 + (4 - i) * 6));
    ui_round_alpha(fx, fy, tile_w, tile_h, r,
                   ui_mix(t->bg, t->accent_dim, 2, 3), 165);
    ui_ring_alpha(fx, fy, tile_w, tile_h, r, thick,
                  ui_mix(t->accent, t->text, 1, 3), 235);
    ui_round_alpha(fx + 2, fy + 2, tile_w - 4, tile_h / 2, r - 2,
                   t->accent, 32);
    port_rect_alpha(fx + 8, fy, tile_w - 16, 1, t->text, 120);

    osd_icon_subs(osd_control_cx(a, PF_OSD_SUBS, bstep, tstep), top_cy,
                  t->text);
    osd_icon_video(osd_control_cx(a, PF_OSD_VIDEO, bstep, tstep), top_cy,
                   t->text);
    osd_transport_icon(PF_OSD_REW30,
                       osd_control_cx(a, PF_OSD_REW30, bstep, tstep), bot_cy,
                       a->video_paused, t->text, back_ch);
    osd_transport_icon(PF_OSD_REW10,
                       osd_control_cx(a, PF_OSD_REW10, bstep, tstep), bot_cy,
                       a->video_paused, t->text, 0);
    if (a->video_paused)
        osd_triangle(osd_control_cx(a, PF_OSD_PLAY, bstep, tstep) - 6,
                     bot_cy - 11, 14, 22, 1, t->text);
    else
        osd_transport_icon(PF_OSD_PLAY,
                           osd_control_cx(a, PF_OSD_PLAY, bstep, tstep),
                           bot_cy, a->video_paused, t->text, 0);
    osd_transport_icon(PF_OSD_FWD10,
                       osd_control_cx(a, PF_OSD_FWD10, bstep, tstep), bot_cy,
                       a->video_paused, t->text, 0);
    osd_transport_icon(PF_OSD_FWD30,
                       osd_control_cx(a, PF_OSD_FWD30, bstep, tstep), bot_cy,
                       a->video_paused, t->text, fwd_ch);

    if (a->video_boost_at &&
        (int32_t)(port_now_ms() - a->video_boost_at) < BOOST_HINT_MS)
        snprintf(label, sizeof(label), "Volume %s  (Up/Down)",
                 settings_boost_name(a->cfg.audio_boost_db));
    else
        osd_label(a, label, sizeof(label));
    text_ellipsize(clipped, sizeof(clipped), label,
                   PORT_SCREEN_W - osd_px(a, 28), 1);
    osd_text_shadow_center(t, 0, caption_y, PORT_SCREEN_W, clipped, t->text);
    osd_hint_shadow_center(t, hints_y, hints, t->text_dim);
}

static void draw_preview(App *a, const Theme *t)
{
    int w = PF_TRICK_PREVIEW_W, h = PF_TRICK_PREVIEW_H;
    int x, y, thumb;
    PortQuad q;

    if (!a->trick_ok || a->playback.tp_interval_ms <= 0 ||
        a->playback.tp_thumb_count <= 0)
        return;
    thumb = pf_trick_thumb_index(
        a->video_seek_pending ? a->video_seek_ticks
                              : app_video_position_ticks(a),
        a->playback.tp_interval_ms, a->playback.tp_thumb_count);
    if (thumb != a->trick_thumb) return;
    x = (PORT_SCREEN_W - w) / 2;
    y = osd_px(a, 44);
    if (y < 4) y = 4;
    ui_round_alpha(x - 4, y - 4, w + 8, h + 8, 6, 0x0000, 70);
    ui_round_alpha(x - 2, y - 2, w + 4, h + 4, 4, 0x0000, 130);
    q.x = (int16_t)x;
    q.y = (int16_t)y;
    q.w = (int16_t)w;
    q.h = (int16_t)h;
    q.u0 = 0;
    q.v0 = 0;
    q.u1 = 65535;
    q.v1 = 65535;
    q.color = 0xFFFF;
    q.alpha = 255;
    port_draw_quads(PORT_TEX_PREVIEW, &q, 1);
    ui_ring_alpha(x - 2, y - 2, w + 4, h + 4, 4, 2,
                  ui_mix(t->accent, t->text, 1, 3), 230);
    port_rect_alpha(x, y - 2, w, 1, t->text, 150);
}

static void draw_seeking_pill(App *a, const Theme *t)
{
    const char *text = "Seeking...";
    int line = text_line_height(1);
    int h = osd_px(a, 26);
    int w, x, y;
    if (h < line + 8) h = line + 8;
    w = text_width(text, 1) + osd_px(a, 34);
    if (w < 110) w = 110;
    x = (PORT_SCREEN_W - w) / 2;
    y = osd_px(a, 44) + PF_TRICK_PREVIEW_H + osd_px(a, 32);
    ui_glass_pill(t, x, y, w, h);
    text_draw_center(x, y + (h - line) / 2, w, text, 1, t->text);
}

static void draw_osd(App *a, const Theme *t)
{
    int seeking = a->video_seek_pending || a->video_seeking;
    draw_status_overlay(a, t);
    if (seeking) draw_preview(a, t);
    if (a->video_seeking) draw_seeking_pill(a, t);
    if (a->video_osd && !seeking) draw_deck(a, t);
}

/* ---------------------------------------------------------- panel drawing */

/* Options that depend on another setting are left out of the panel, so the
 * cursor only ever walks over what is on screen. */
static int panel_row_visible(const App *a, int row)
{
    if (a->video_osd_panel == PF_OSD_PANEL_SUBS) {
        switch (row) {
        case SROW_SIZE:
        case SROW_POS:
        case SROW_OUTLINE:
        case SROW_BG:
        case SROW_DELAY:
        case SROW_RESET:
            return settings_sub_style_shown(&a->cfg);
        default: /* Track and Render are always available */
            return 1;
        }
    }
    if (a->video_osd_panel == PF_OSD_PANEL_VIDEO) {
        if (row == VROW_CACHE) return a->cfg.video_buffer == PF_BUFFER_SD;
        if (row == VROW_CHAPTERS) return a->chapter_count > 0;
        return 1;
    }
    return 0;
}

static int panel_total_rows(const App *a)
{
    if (a->video_osd_panel == PF_OSD_PANEL_SUBS) return SROW_COUNT;
    if (a->video_osd_panel == PF_OSD_PANEL_VIDEO) return VROW_COUNT;
    return 0;
}

static int panel_row_count(const App *a)
{
    int i, count = 0, total = panel_total_rows(a);
    for (i = 0; i < total; i++)
        if (panel_row_visible(a, i)) count++;
    return count;
}

static int panel_row_at(const App *a, int index)
{
    int i, total = panel_total_rows(a);
    for (i = 0; i < total; i++) {
        if (!panel_row_visible(a, i)) continue;
        if (index-- == 0) return i;
    }
    return 0;
}

/* Move the cursor by one visible row, wrapping at the ends. */
static int panel_step(const App *a, int dir)
{
    int i, pos = 0, count = panel_row_count(a);
    int total = panel_total_rows(a);
    if (count <= 0) return panel_row_at(a, 0);
    for (i = 0; i < total; i++) {
        if (!panel_row_visible(a, i)) continue;
        if (i == a->video_panel_focus) break;
        pos++;
    }
    if (i == total) pos = 0;
    pos = (pos + dir + count) % count;
    return panel_row_at(a, pos);
}

/* Keep the cursor on an option that is actually shown. */
static void panel_focus_fix(App *a)
{
    int focus = a->video_panel_focus;
    int total = panel_total_rows(a);
    if (focus >= 0 && focus < total && panel_row_visible(a, focus)) return;
    a->video_panel_focus = panel_row_at(a, 0);
}

static const char *panel_title(const App *a)
{
    if (a->video_osd_panel == PF_OSD_PANEL_SUBS) return "Subtitles";
    if (a->video_osd_panel == PF_OSD_PANEL_VIDEO) return "Video & audio";
    if (a->video_osd_panel == PF_OSD_PANEL_CHAPTERS) return "Chapters";
    return "Playback info";
}

static void panel_row(const App *a, int row, char *label, size_t lcap,
                      char *value, size_t vcap, int *kind, int *pending,
                      int *enabled)
{
    *kind = 0;
    *pending = 0;
    *enabled = 1;

    if (a->video_osd_panel == PF_OSD_PANEL_SUBS) {
        switch (row) {
        case SROW_TRACK: {
            int cur = a->video_pending_sub_set
                    ? a->video_pending_sub : app_player_active_sub(a);
            pf_strlcpy(label, "Track", lcap);
            sub_choice_label(a, cur, value, vcap);
            *pending = a->video_pending_sub_set;
            break;
        }
        case SROW_RENDER:
            pf_strlcpy(label, "Render", lcap);
            pf_strlcpy(value, settings_sub_render_name(a->cfg.sub_render), vcap);
            *pending = a->cfg.sub_render != a->video_start_sub_render;
            break;
        case SROW_SIZE:
            pf_strlcpy(label, "Size", lcap);
            pf_strlcpy(value, settings_sub_size_name(a->cfg.sub_size), vcap);
            break;
        case SROW_POS:
            pf_strlcpy(label, "Position", lcap);
            pf_strlcpy(value, settings_sub_pos_name(a->cfg.sub_position), vcap);
            break;
        case SROW_OUTLINE:
            pf_strlcpy(label, "Outline", lcap);
            pf_strlcpy(value, a->cfg.sub_outline ? "On" : "Off", vcap);
            break;
        case SROW_BG:
            pf_strlcpy(label, "Background", lcap);
            pf_strlcpy(value, a->cfg.sub_background ? "On" : "Off", vcap);
            break;
        case SROW_DELAY:
            pf_strlcpy(label, "Delay", lcap);
            pf_strlcpy(value, option_label(&settings_sub_delays,
                                           a->cfg.sub_delay_ms), vcap);
            break;
        default:
            pf_strlcpy(label, "Reset subtitle style", lcap);
            value[0] = 0;
            *kind = 1;
            break;
        }
        return;
    }

    switch (row) {
    case VROW_QUALITY:
        pf_strlcpy(label, "Stream quality", lcap);
        snprintf(value, vcap, "%s · %s",
                 bitrate_name(a->cfg.bitrate_kbps),
                 option_label(&settings_bitrates, a->cfg.bitrate_kbps));
        *pending = a->cfg.bitrate_kbps != a->video_start_bitrate;
        break;
    case VROW_AUDIO: {
        int cur = a->video_pending_audio_set
                ? a->video_pending_audio : app_player_active_audio(a);
        pf_strlcpy(label, "Audio track", lcap);
        audio_choice_label(a, cur, value, vcap);
        *pending = a->video_pending_audio_set;
        break;
    }
    case VROW_CHAPTERS:
        pf_strlcpy(label, "Chapters", lcap);
        snprintf(value, vcap, "%d", a->chapter_count);
        *kind = 1;
        break;
    case VROW_BUFFER:
        pf_strlcpy(label, "Buffer", lcap);
        pf_strlcpy(value, settings_buffer_name(a->cfg.video_buffer), vcap);
        *pending = a->cfg.video_buffer != a->video_start_buffer;
        break;
    case VROW_CACHE:
        pf_strlcpy(label, "SD cache", lcap);
        pf_strlcpy(value, option_label(&settings_video_caches,
                                       a->cfg.video_cache_mb), vcap);
        *pending = a->cfg.video_cache_mb != a->video_start_cache;
        break;
    case VROW_INFO:
        pf_strlcpy(label, "Playback info", lcap);
        value[0] = 0;
        *kind = 1;
        break;
    }
}

static void panel_line(const App *a, const Theme *t, int x, int y, int w,
                       const char *label, const char *value,
                       uint16_t value_color, int focused)
{
    int off = (PANEL_ROW_H(a) - text_line_height(1)) / 2;
    int ty = y + (off > 0 ? off : 0);
    text_draw_max(x + 14, ty, label, 1,
                  focused ? t->text : t->text_dim, 138);
    text_draw_max(x + 160, ty, value, 1, value_color, w - 202);
}

static void info_cell(const App *a, const Theme *t, int x, int y, int w,
                      const char *label, const char *value,
                      uint16_t value_color)
{
    text_draw_max(x, y, label, 1, t->text_faint, 88);
    text_draw_max(x + 88, y, value, 1, value_color, w - 88);
}

static const char *reason_short(const char *reason)
{
    if (!reason) return "";
    if (!strcmp(reason, "VideoCodecNotSupported")) return "Video codec";
    if (!strcmp(reason, "AudioCodecNotSupported")) return "Audio codec";
    if (!strcmp(reason, "ContainerNotSupported")) return "Container";
    if (!strcmp(reason, "VideoProfileNotSupported")) return "Video profile";
    if (!strcmp(reason, "AudioProfileNotSupported")) return "Audio profile";
    if (!strcmp(reason, "VideoResolutionNotSupported")) return "Resolution";
    return reason;
}

static void draw_info(App *a, const Theme *t, int x, int y, int w)
{
    char value[160];
    long long pos = app_video_position_ticks(a);
    long long ahead = 0;
    /* Two columns inside the panel's content margin.  The left column gets
     * the extra width because its values are the longer ones. */
    int row_h = osd_px(a, 18);
    int grid_w = w - 28;
    int right_w = 176;
    int left_w = grid_w - 8 - right_w;
    int cx = x + 14 + left_w + 8;
    int rx = x + 14;
    int ry = y;
    int line;

    for (line = 0; line < 9; line++)
        port_rect_alpha(x + 14, y + line * row_h + row_h - 1, w - 28, 1,
                        t->text, 16);

    if (a->buffer_valid && a->buffer_end_ticks > pos)
        ahead = (a->buffer_end_ticks - pos) / 10000000LL;

    snprintf(value, sizeof(value), "%s",
             a->playback.direct ? "Direct play" : "Transcode");
    info_cell(a, t, rx, ry, left_w, "Stream", value, t->text);

    snprintf(value, sizeof(value), "%s · %d.%dM",
             a->playback.container[0] ? a->playback.container : "?",
             a->playback.source_bitrate / 1000000,
             (a->playback.source_bitrate % 1000000) / 100000);
    info_cell(a, t, cx, ry, right_w, "Source", value, t->text_dim);
    ry += row_h;

    snprintf(value, sizeof(value), "%s%s%s",
             a->playback.video_codec[0] ? a->playback.video_codec : "?",
             a->playback.video_profile[0] ? " · " : "",
             a->playback.video_profile);
    info_cell(a, t, rx, ry, left_w, "Video", value, t->text_dim);
    if (a->playback.video_bitrate > 0)
        snprintf(value, sizeof(value), "%dp · %d.%dM", a->playback.height,
                 a->playback.video_bitrate / 1000000,
                 (a->playback.video_bitrate % 1000000) / 100000);
    else
        snprintf(value, sizeof(value), "%dp", a->playback.height);
    info_cell(a, t, cx, ry, right_w, "Video rate", value, t->text_dim);
    ry += row_h;

    snprintf(value, sizeof(value), "%s %dch %dk",
             a->playback.audio_codec[0] ? a->playback.audio_codec : "?",
             a->playback.audio_channels, a->playback.audio_rate / 1000);
    info_cell(a, t, rx, ry, left_w, "Audio", value, t->text_dim);
    {
        int cur = a->video_pending_audio_set
                ? a->video_pending_audio : app_player_active_audio(a);
        audio_choice_label(a, cur, value, sizeof(value));
        info_cell(a, t, cx, ry, right_w, "Track", value, t->text_dim);
    }
    ry += row_h;

    {
        int cur = a->video_pending_sub_set
                ? a->video_pending_sub : app_player_active_sub(a);
        size_t n;
        sub_choice_label(a, cur, value, sizeof(value));
        n = strlen(value);
        if (cur >= 0)
            snprintf(value + n, sizeof(value) - n, " · %s",
                     a->sub_local_active ? "device" : "burn");
        info_cell(a, t, rx, ry, left_w, "Subtitles", value,
                  cur == -1 ? t->text_dim : t->text);
    }
    if (a->player_item.type == PF_ITEM_EPISODE)
        snprintf(value, sizeof(value), "S%dE%d", a->player_item.season_number,
                 a->player_item.episode_number);
    else
        snprintf(value, sizeof(value), "%s",
                 item_type_name(a->player_item.type));
    info_cell(a, t, cx, ry, right_w, "Item", value, t->text_dim);
    ry += row_h;

    if (a->ram_buffer_ms > 0)
        snprintf(value, sizeof(value), "%d s",
                 (a->ram_buffer_ms + 999) / 1000);
    else
        snprintf(value, sizeof(value), "Buffering...");
    info_cell(a, t, rx, ry, left_w, "RAM buffer", value, t->text);

    if (a->cache_cap_bytes > 0) {
        unsigned used_mb = (a->cache_used_bytes + 1048575u) / 1048576u;
        unsigned cap_mb = (a->cache_cap_bytes + 1048575u) / 1048576u;
        if (a->cache_used_bytes == 0)
            snprintf(value, sizeof(value), "Starting...");
        else if (ahead >= 120)
            snprintf(value, sizeof(value), "%lld min · %u/%u MB",
                     ahead / 60, used_mb, cap_mb);
        else
            snprintf(value, sizeof(value), "%lld s · %u/%u MB",
                     ahead, used_mb, cap_mb);
        info_cell(a, t, cx, ry, right_w, "SD buffer", value,
                  a->cache_used_bytes ? t->accent : t->text_dim);
    } else {
        info_cell(a, t, cx, ry, right_w, "SD buffer", "Off",
                  t->text_faint);
    }
    ry += row_h;

    snprintf(value, sizeof(value), "%s",
             a->net_down ? "Wi-Fi lost"
                         : (a->vpn_enabled
                            ? (a->vpn_up ? "Wi-Fi · VPN up" : "Wi-Fi · VPN down")
                            : "Wi-Fi"));
    info_cell(a, t, rx, ry, left_w, "Network", value,
              a->net_down ? t->bad : t->text);

    snprintf(value, sizeof(value), "%d ch · %d seg",
             a->chapter_count, a->segment_count);
    info_cell(a, t, cx, ry, right_w, "Extras", value, t->text_dim);
    ry += row_h;

    if (a->playback.reason[0]) {
        info_cell(a, t, rx, ry, grid_w, "Transcode",
                  reason_short(a->playback.reason), t->warn);
        ry += row_h;
    }
    snprintf(value, sizeof(value), "%d kbps · %.16s", a->cfg.bitrate_kbps,
             a->playback.play_session_id);
    info_cell(a, t, rx, ry, grid_w, "Session", value, t->text_dim);
    ry += row_h;

    snprintf(value, sizeof(value), "%d fps · %d frames%s", a->fps,
             a->video_frames,
             a->adapt_steps ? " · auto quality" : "");
    info_cell(a, t, rx, ry, grid_w, "Player", value, t->text_dim);
    (void)ry;
}

/* ------------------------------------------------------ chapters panel */

#define CHAPTER_ROWS 8

static int chapter_target(const App *a, int dir, long long *target)
{
    return osd_chapter_target(a, dir, target);
}

/* Outer transport skip: jump to the next/previous chapter when one exists,
 * otherwise fall back to half a minute. */
static void player_skip_chapter_or(App *a, int dir, long long fallback_ticks)
{
    long long target;
    if (chapter_target(a, dir, &target)) {
        app_seek_playback(a, target);
        return;
    }
    app_seek_playback(a, app_video_position_ticks(a) +
                          (long long)dir * fallback_ticks);
}

static void chapter_jump(App *a, long long ticks)
{
    app_seek_playback(a, ticks);
    a->video_osd_panel = PF_OSD_PANEL_NONE;
    a->video_osd = 0;
    a->video_panel_focus = VROW_CHAPTERS;
    a->video_osd_at = port_now_ms();
}

static void panel_focus_bg(const App *a, const Theme *t, int x, int y,
                           int w, int row_h)
{
    int r = osd_px(a, 5);
    int i;
    if (r < 4) r = 4;
    for (i = 2; i >= 1; i--)
        ui_round_alpha(x + 4 - i, y - i, w - 8 + i * 2,
                       row_h - 2 + i * 2, r + i, t->accent, 18);
    ui_round_alpha(x + 4, y, w - 8, row_h - 2, r, t->accent_dim, 175);
    ui_round_alpha(x + 5, y + 1, w - 10, (row_h - 2) / 2, r - 1,
                   t->accent, 28);
    ui_round_rect(x + 7, y + 4, 2, row_h - 10 > 2 ? row_h - 10 : 2, 1,
                  t->accent);
    port_rect_alpha(x + 5, y + 1, w - 10, 1, t->text, 70);
}

static void draw_chapters(App *a, const Theme *t, int x, int y, int w)
{
    int total = a->chapter_count + 2;
    int focus = a->chapter_focus;
    int first = a->chapter_scroll;
    int current = pf_chapter_index_at(a->chapters, a->chapter_count,
                                      app_video_position_ticks(a));
    int row_h = PANEL_ROW_H(a);
    int rows_y = y + osd_px(a, 30);
    int ty_off = (row_h - text_line_height(1)) / 2;
    int i;

    if (ty_off < 0) ty_off = 0;

    if (focus >= total) focus = total - 1;
    if (focus < 0) focus = 0;
    a->chapter_focus = focus;
    if (focus < first) first = focus;
    if (focus >= first + CHAPTER_ROWS) first = focus - CHAPTER_ROWS + 1;
    if (first > total - CHAPTER_ROWS) first = total - CHAPTER_ROWS;
    if (first < 0) first = 0;
    a->chapter_scroll = first;

    for (i = 0; i < CHAPTER_ROWS && first + i < total; i++) {
        int idx = first + i;
        int ry = rows_y + i * row_h;
        int on = idx == focus;
        char label[96] = "";
        char when[24] = "";
        long long target = -1;

        if (idx == 0) {
            pf_strlcpy(label, "Previous chapter", sizeof(label));
            if (chapter_target(a, -1, &target)) clock_text(when, sizeof(when), target);
            else pf_strlcpy(when, "—", sizeof(when));
        } else if (idx == 1) {
            pf_strlcpy(label, "Next chapter", sizeof(label));
            if (chapter_target(a, 1, &target)) clock_text(when, sizeof(when), target);
            else pf_strlcpy(when, "—", sizeof(when));
        } else {
            int c = idx - 2;
            if (a->chapters[c].name[0])
                snprintf(label, sizeof(label), "%s", a->chapters[c].name);
            else
                snprintf(label, sizeof(label), "Chapter %d", c + 1);
            clock_text(when, sizeof(when), a->chapters[c].start_ticks);
        }
        if (on) panel_focus_bg(a, t, x, ry, w, row_h);
        if (idx >= 2 && idx - 2 == current)
            text_draw(x + 14, ry + ty_off, "\xE2\x96\xB6", 1, t->accent);
        text_draw_max(x + 30, ry + ty_off, label, 1,
                      on ? t->text : (idx >= 2 && idx - 2 == current
                                      ? t->accent : t->text_dim), 260);
        text_draw(x + w - 14 - text_width(when, 1), ry + ty_off, when, 1,
                  on ? t->accent : t->text_dim);
        port_rect_alpha(x + 12, ry + row_h - 1, w - 24, 1, t->text, 24);
    }
    text_draw(x + 14, y + PANEL_H(a) - text_line_height(1), UI_BTN_CROSS
              " Jump  " UI_BTN_LEFT UI_BTN_RIGHT " Step  " UI_BTN_CIRCLE
              " Back", 1, t->text_dim);
}

static void chapter_input(App *a, PfKey key)
{
    int total = a->chapter_count + 2;
    long long target = 0;

    if (key == PFK_CIRCLE) {
        a->video_osd_panel = PF_OSD_PANEL_VIDEO;
        a->video_panel_focus = VROW_CHAPTERS;
        return;
    }
    if (key == PFK_TRIANGLE || key == PFK_START || key == PFK_SELECT) {
        a->video_osd_panel = PF_OSD_PANEL_NONE;
        a->video_osd = 0;
        return;
    }
    if (key == PFK_UP) {
        a->chapter_focus = (a->chapter_focus + total - 1) % total;
        return;
    }
    if (key == PFK_DOWN) {
        a->chapter_focus = (a->chapter_focus + 1) % total;
        return;
    }
    if (key == PFK_LEFT || key == PFK_RIGHT) {
        if (chapter_target(a, key == PFK_RIGHT ? 1 : -1, &target))
            chapter_jump(a, target);
        else
            app_toast(a, key == PFK_RIGHT ? "No next chapter"
                                          : "No previous chapter", 1);
        return;
    }
    if (key != PFK_CROSS) return;
    if (a->chapter_focus == 0) {
        if (chapter_target(a, -1, &target)) chapter_jump(a, target);
        else app_toast(a, "No previous chapter", 1);
    } else if (a->chapter_focus == 1) {
        if (chapter_target(a, 1, &target)) chapter_jump(a, target);
        else app_toast(a, "No next chapter", 1);
    } else if (a->chapter_focus - 2 < a->chapter_count) {
        chapter_jump(a, a->chapters[a->chapter_focus - 2].start_ticks);
    }
}

static void draw_panel(App *a, const Theme *t)
{
    int x = PANEL_X, w = PANEL_W, h = PANEL_H(a);
    int y = (PORT_SCREEN_H - h) / 2;
    int row_h = PANEL_ROW_H(a);
    int rows_y = y + osd_px(a, 30);
    int ty_off = (row_h - text_line_height(1)) / 2;
    int count = panel_row_count(a);
    int focus = a->video_panel_focus;
    int i;

    port_rect_alpha(0, 0, PORT_SCREEN_W, PORT_SCREEN_H, 0x0000, 132);
    {
        int r = osd_px(a, 8);
        if (r < 5) r = 5;
        ui_glass_panel(t, x, y, w, h, r);
    }
    text_draw(x + 14, y + osd_px(a, 8), panel_title(a), 1, t->text);
    text_draw(PORT_SCREEN_W - x - 14 - text_width("Settings", 1),
              y + osd_px(a, 8), "Settings", 1, t->text_dim);
    port_rect_alpha(x + 12, y + osd_px(a, 28), w - 24, 1, t->text, 34);

    if (a->video_osd_panel == PF_OSD_PANEL_INFO) {
        draw_info(a, t, x, rows_y, w);
        text_draw(x + 14, y + h - text_line_height(1), UI_BTN_CIRCLE " Back",
                  1, t->text_dim);
        return;
    }
    if (a->video_osd_panel == PF_OSD_PANEL_CHAPTERS) {
        draw_chapters(a, t, x, y, w);
        return;
    }

    panel_focus_fix(a);
    count = panel_row_count(a);
    focus = a->video_panel_focus;
    for (i = 0; i < count; i++) {
        char label[96], value[160];
        int kind, pending, enabled;
        int row = panel_row_at(a, i);
        int ry = rows_y + i * row_h;
        int on = row == focus;
        uint16_t vcol;
        panel_row(a, row, label, sizeof(label), value, sizeof(value),
                  &kind, &pending, &enabled);
        if (on) panel_focus_bg(a, t, x, ry, w, row_h);
        vcol = !enabled ? t->text_faint
                        : (pending ? t->warn : (on ? t->accent : t->text_dim));
        panel_line(a, t, x, ry, w, label, value, vcol, on);
        if (kind == 0)
            text_draw(x + w - osd_px(a, 34), ry + ty_off,
                      "\xE2\x86\x90 \xE2\x86\x92", 1,
                      on ? t->text_dim : t->text_faint);
        else if (enabled)
            text_draw(x + w - osd_px(a, 24), ry + ty_off, "\xE2\x96\xB6", 1,
                      on ? t->accent : t->text_faint);
        port_rect_alpha(x + 12, ry + row_h - 1, w - 24, 1, t->text, 24);
    }
    if (app_player_pending(a)) {
        text_draw(x + 14, y + h - text_line_height(1), UI_BTN_CROSS " Change  "
                  UI_BTN_SQUARE " Discard  " UI_BTN_CIRCLE " Back",
                  1, t->text_dim);
        text_draw(x + w - 14 - text_width("Restart on close", 1),
                  y + h - text_line_height(1),
                  "Restart on close", 1, t->warn);
    } else {
        text_draw(x + 14, y + h - text_line_height(1), UI_BTN_CROSS " Change  "
                  UI_BTN_CIRCLE " Back", 1, t->text_dim);
        text_draw(x + w - 14 - text_width("Live changes apply now", 1),
                  y + h - text_line_height(1), "Live changes apply now", 1,
                  t->text_faint);
    }
}

/* ------------------------------------------------------------ panel input */

static void panel_change(App *a, int row, int dir)
{
    if (a->video_osd_panel == PF_OSD_PANEL_SUBS) {
        switch (row) {
        case SROW_TRACK: {
            int choices[1 + PF_TRACK_MAX];
            int n = sub_choices(a, choices, (int)PF_ARRAY_LEN(choices));
            int cur = a->video_pending_sub_set
                    ? a->video_pending_sub : app_player_active_sub(a);
            int pos = choice_pos(choices, n, cur);
            if (n > 0) {
                pos = pos < 0 ? 0 : (pos + dir + n) % n;
                app_player_pick_sub(a, choices[pos]);
            }
            break;
        }
        case SROW_RENDER:
            cycle_index(&a->cfg.sub_render, PF_SUB_RENDER_COUNT, dir);
            a->cfg.dirty = 1;
            break;
        case SROW_SIZE:
            cycle_index(&a->cfg.sub_size, PF_SUB_SIZE_COUNT, dir);
            a->cfg.dirty = 1;
            app_player_remember_sub_profile(a);
            break;
        case SROW_POS:
            cycle_index(&a->cfg.sub_position, PF_SUB_POS_COUNT, dir);
            a->cfg.dirty = 1;
            break;
        case SROW_OUTLINE:
            a->cfg.sub_outline = !a->cfg.sub_outline;
            a->cfg.dirty = 1;
            break;
        case SROW_BG:
            a->cfg.sub_background = !a->cfg.sub_background;
            a->cfg.dirty = 1;
            break;
        case SROW_DELAY: {
            int count = settings_option_count(&settings_sub_delays);
            int pos = settings_find_index(&settings_sub_delays,
                                          a->cfg.sub_delay_ms);
            pos += dir;
            if (pos < 0) pos = 0;
            if (pos >= count) pos = count - 1;
            if (count > 0)
                a->cfg.sub_delay_ms = settings_option_value(&settings_sub_delays,
                                                            pos);
            a->cfg.dirty = 1;
            app_player_remember_sub_profile(a);
            break;
        }
        default:
            break;
        }
        app_player_prune_pending(a);
        panel_focus_fix(a);
        return;
    }

    switch (row) {
    case VROW_QUALITY:
        a->cfg.bitrate_kbps = settings_option_cycle(&settings_bitrates,
                                                    a->cfg.bitrate_kbps, dir);
        a->cfg.dirty = 1;
        break;
    case VROW_AUDIO: {
        int choices[1 + PF_TRACK_MAX];
        int n = audio_choices(a, choices, (int)PF_ARRAY_LEN(choices));
        int cur = a->video_pending_audio_set
                ? a->video_pending_audio : app_player_active_audio(a);
        int pos = choice_pos(choices, n, cur);
        if (n > 0) {
            pos = pos < 0 ? 0 : (pos + dir + n) % n;
            app_player_pick_audio(a, choices[pos]);
        }
        break;
    }
    case VROW_CHAPTERS:
        break;
    case VROW_BUFFER:
        cycle_index(&a->cfg.video_buffer, PF_BUFFER_COUNT, dir);
        a->cfg.dirty = 1;
        break;
    case VROW_CACHE:
        a->cfg.video_cache_mb = settings_option_cycle(&settings_video_caches,
                                                      a->cfg.video_cache_mb,
                                                      dir);
        a->cfg.dirty = 1;
        break;
    case VROW_INFO:
        break;
    default:
        break;
    }
    app_player_prune_pending(a);
    panel_focus_fix(a);
}

static void panel_activate(App *a, int row)
{
    if (a->video_osd_panel == PF_OSD_PANEL_INFO) {
        a->video_osd_panel = PF_OSD_PANEL_VIDEO;
        a->video_panel_focus = VROW_INFO;
        return;
    }
    if (a->video_osd_panel == PF_OSD_PANEL_SUBS) {
        if (row == SROW_RESET) {
            a->cfg.sub_size = PF_SUB_SIZE_MEDIUM;
            a->cfg.sub_position = PF_SUB_POS_BOTTOM;
            a->cfg.sub_outline = 1;
            a->cfg.sub_background = 0;
            a->cfg.sub_delay_ms = 0;
            a->cfg.dirty = 1;
            app_toast(a, "Subtitle defaults restored", 0);
            return;
        }
        panel_change(a, row, 1);
        return;
    }
    if (row == VROW_CHAPTERS) {
        a->video_osd_panel = PF_OSD_PANEL_CHAPTERS;
        a->chapter_focus = 0;
        a->chapter_scroll = 0;
        return;
    }
    if (row == VROW_INFO) {
        a->video_osd_panel = PF_OSD_PANEL_INFO;
        a->video_panel_focus = 0;
        return;
    }
    panel_change(a, row, 1);
}

static void panel_close(App *a, int close_deck)
{
    int applied = 0;
    a->video_osd_panel = PF_OSD_PANEL_NONE;
    if (app_player_pending(a)) {
        /* Apply on the way out: playing stays clean, paused keeps the deck. */
        int reopen = close_deck ? 0 : (a->video_paused ? 1 : 0);
        applied = app_player_apply_pending(a, reopen);
    }
    if (close_deck)
        a->video_osd = 0;
    else if (!applied)
        a->video_osd_at = port_now_ms();
}

static void panel_input(App *a, PfKey key)
{
    int count = panel_row_count(a);
    int focus = a->video_panel_focus;

    if (a->video_osd_panel == PF_OSD_PANEL_CHAPTERS) {
        chapter_input(a, key);
        return;
    }
    if (a->video_osd_panel == PF_OSD_PANEL_INFO) {
        if (key == PFK_CIRCLE || key == PFK_CROSS || key == PFK_START ||
            key == PFK_SELECT) {
            a->video_osd_panel = PF_OSD_PANEL_VIDEO;
            a->video_panel_focus = VROW_INFO;
        } else if (key == PFK_TRIANGLE) {
            a->video_osd_panel = PF_OSD_PANEL_NONE;
            a->video_osd = 0;
        }
        return;
    }

    panel_focus_fix(a);
    focus = a->video_panel_focus;
    count = panel_row_count(a);

    if (key == PFK_CIRCLE) {
        panel_close(a, 0);
        return;
    }
    if (key == PFK_TRIANGLE || key == PFK_START || key == PFK_SELECT) {
        panel_close(a, 1);
        return;
    }
    if (key == PFK_SQUARE) {
        if (app_player_pending(a)) {
            app_player_discard_pending(a);
            app_toast(a, "Pending changes discarded", 0);
        }
        return;
    }
    if (count <= 0) return;
    if (key == PFK_UP) {
        a->video_panel_focus = panel_step(a, -1);
        return;
    }
    if (key == PFK_DOWN) {
        a->video_panel_focus = panel_step(a, 1);
        return;
    }
    if (key == PFK_LEFT || key == PFK_RIGHT) {
        panel_change(a, focus, key == PFK_RIGHT ? 1 : -1);
        return;
    }
    if (key == PFK_CROSS) {
        panel_activate(a, focus);
        return;
    }
}

/* ------------------------------------------------------------- video page */

static void draw_subtitles(App *a, const Theme *t)
{
    const char *text;
    const uint8_t *style = NULL;
    int un, ud, num = 1, den = 1;
    int maxw, line_h, lines, bh, y, bw, thick, lift;
    long long pos_ms;
    int cue_align;

    if (!a->subtitle_loaded || !a->sub_local_active)
        return;
    if (a->video_seek_pending || a->video_seeking) return;
    pos_ms = app_video_position_ticks(a) / 10000;
    text = pf_subtitle_active(&a->subtitle, pos_ms, a->cfg.sub_delay_ms);
    if (!text || !text[0]) return;
    cue_align = pf_subtitle_active_align(&a->subtitle, pos_ms,
                                         a->cfg.sub_delay_ms);
    if (a->subtitle.style && text >= a->subtitle.text)
        style = a->subtitle.style + (text - a->subtitle.text);

    switch (a->cfg.sub_size) {
    case PF_SUB_SIZE_SMALL: num = 3; den = 4; break;
    case PF_SUB_SIZE_LARGE: num = 5; den = 4; break;
    case PF_SUB_SIZE_HUGE:  num = 3; den = 2; break;
    default: break;
    }
    text_get_scale(&un, &ud);
    text_set_scale(num, den);

    maxw = PORT_SCREEN_W - 24;
    line_h = text_wrap_line_height(1);
    lines = text_wrap_count(maxw, 1, text);
    if (lines < 1) lines = 1;
    if (lines > 4) lines = 4;
    bh = lines * line_h;

    y = PORT_SCREEN_H - 12 - bh;
    if (a->video_osd) y -= OSD_H(a);
    if (cue_align == PF_SUB_ALIGN_MIDDLE) {
        y = (PORT_SCREEN_H - bh) / 2;
    } else if (cue_align == PF_SUB_ALIGN_TOP) {
        y = 14;
    } else if (cue_align == PF_SUB_ALIGN_BOTTOM) {
        /* The cue asked for the bottom; ignore the user position. */
    } else if (a->cfg.sub_position == PF_SUB_POS_MIDDLE) {
        y = (PORT_SCREEN_H - bh) / 2;
    } else if (a->cfg.sub_position == PF_SUB_POS_TOP) {
        y = 14;
    }

    if (a->cfg.sub_background) {
        bw = 0;
        {
            const char *p = text;
            while (p && *p) {
                const char *e = strchr(p, '\n');
                int w = text_width_n(p, e ? (size_t)(e - p) : strlen(p), 1);
                if (w > bw) bw = w;
                if (!e) break;
                p = e + 1;
            }
        }
        if (bw > maxw) bw = maxw;
        port_rect_alpha(PORT_SCREEN_W / 2 - bw / 2 - 6, y - 3, bw + 12,
                        bh + 6, 0x0000, 140);
    }
    /* The font ascent sits above the glyphs, so drawing from the line top
     * leaves the text hugging the bottom of its background box.  Lift it by
     * that leading to keep the box symmetric around the ink. */
    lift = text_top_leading(1);
    if (a->cfg.sub_outline) {
        thick = num >= den + den / 2 ? 2 : 1;
        text_draw_wrapped_outline_styled(0, y - lift, PORT_SCREEN_W, 1,
                                         t->text, text, style,
                                         a->subtitle.palette, 0x0000,
                                         thick, 4);
    } else {
        text_draw_wrapped_center_styled(0, y - lift, PORT_SCREEN_W, 1,
                                        t->text, text, style,
                                        a->subtitle.palette, 4);
    }
    text_set_scale(un, ud);
}

static void draw_skip_chip(App *a, const Theme *t)
{
    const PfSegment *seg;
    char label[64];
    int line = text_line_height(1);
    int h = osd_px(a, 26);
    int w, x, y;
    if (a->video_segment < 0 || a->video_segment >= a->segment_count) return;
    seg = &a->segments[a->video_segment];
    snprintf(label, sizeof(label), "%s Skip %s", UI_BTN_SQUARE,
             pf_segment_type_name(seg->type));
    if (h < line + 6) h = line + 6;
    w = text_width(label, 1) + osd_px(a, 34);
    if (w < osd_px(a, 150)) w = osd_px(a, 150);
    x = PORT_SCREEN_W - w - 12;
    y = PORT_SCREEN_H - (a->video_osd ? OSD_H(a) : 0) - h - 12;
    ui_glass_pill(t, x, y, w, h);
    text_draw_center(x, y + (h - line) / 2, w, label, 1, t->text);
}

static void draw_autoplay(App *a, const Theme *t)
{
    int pad = osd_px(a, 12);
    int line = text_line_height(1);
    int gap = osd_px(a, 8);
    int pill_h = osd_px(a, 26);
    int w = osd_px(a, 312);
    int h, x, y;
    char title[96];
    if (pad < 8) pad = 8;
    if (w < 240) w = 240;
    if (pill_h < line + 8) pill_h = line + 8;
    x = (PORT_SCREEN_W - w) / 2;

    if (a->autoplay_state == 2) {
        char head[48];
        const char *hints = UI_BTN_CROSS " Play now   "
                            UI_BTN_CIRCLE " Cancel";
        int hint_gap = osd_px(a, 10);
        int hw;
        h = pad * 2 + line * 2 + gap + hint_gap + pill_h;
        y = osd_px(a, 80);
        ui_glass_panel(t, x, y, w, h, 10);
        port_rect_alpha(x + 12, y, w - 24, 2, t->accent, 220);
        snprintf(head, sizeof(head), "Next episode in %d",
                 app_autoplay_remaining(a));
        text_draw_center(x, y + pad, w, head, 1, t->accent);
        text_ellipsize(title, sizeof(title),
                       a->autoplay_item.name[0] ? a->autoplay_item.name
                                                : "Next episode",
                       w - pad * 2, 1);
        text_draw_center(x, y + pad + line + gap, w, title, 1, t->text);
        hw = text_width(hints, 1);
        {
            int pw = hw + osd_px(a, 24);
            int px, py = y + h - pad - pill_h;
            if (pw > w - pad * 2) pw = w - pad * 2;
            px = x + (w - pw) / 2;
            ui_glass_panel(t, px, py, pw, pill_h, pill_h / 2);
            text_draw_center(px, py + (pill_h - line) / 2, pw, hints, 1,
                             t->text);
        }
    } else {
        h = pad * 2 + line * 3 + gap * 2;
        y = (PORT_SCREEN_H - h) / 2;
        ui_glass_panel(t, x, y, w, h, 10);
        port_rect_alpha(x + 12, y, w - 24, 2, t->accent, 220);
        text_draw_center(x, y + pad, w, "Looking for the next episode...", 1,
                         t->accent);
        text_draw_center(x, y + pad + line + gap, w,
                         "Playback has finished.", 1, t->text_dim);
        text_draw_center(x, y + pad + (line + gap) * 2, w,
                         UI_BTN_CIRCLE " Cancel", 1, t->text_faint);
    }
}

static void draw_video(App *a, const Theme *t)
{
    const void *frame;
    int vw = 0, vh = 0, dw = 480, dh = 272, x, y;

    port_rect(0, 0, PORT_SCREEN_W, PORT_SCREEN_H, 0x0000);
    frame = port_video_frame(&vw, &vh);
    if (frame && vw > 0 && vh > 0) {
        dh = (int)((long)PORT_SCREEN_W * vh / vw);
        if (dh > PORT_SCREEN_H) {
            dh = PORT_SCREEN_H;
            dw = (int)((long)PORT_SCREEN_H * vw / vh);
        }
        x = (PORT_SCREEN_W - dw) / 2;
        y = (PORT_SCREEN_H - dh) / 2;
        port_video_draw(x, y, dw, dh);
    }

    if (a->video_state == 2) draw_subtitles(a, t);

    if (a->video_state == 2 && a->video_osd_panel == PF_OSD_PANEL_NONE &&
        !a->video_osd && !a->video_seek_pending && !a->video_seeking)
        draw_skip_chip(a, t);

    if (a->video_state == 3 && (a->autoplay_state == 1 ||
                                a->autoplay_state == 2)) {
        draw_autoplay(a, t);
    } else if (a->video_state == 3) {
        int pad = osd_px(a, 12), line = text_line_height(1);
        int gap = osd_px(a, 8), w = osd_px(a, 280);
        int h, px, py;
        if (pad < 8) pad = 8;
        if (w < 230) w = 230;
        h = pad * 2 + line * 2 + gap;
        px = (PORT_SCREEN_W - w) / 2;
        py = (PORT_SCREEN_H - h) / 2;
        ui_glass_panel(t, px, py, w, h, 10);
        port_rect_alpha(px + 12, py, w - 24, 2, t->accent, 220);
        text_draw_center(px, py + pad, w, "Playback finished", 1, t->text);
        text_draw_center(px, py + pad + line + gap, w,
                         "Press X to play again", 1, t->text_dim);
    } else if (a->video_state == 4 && a->video_frames > 0) {
        int pad = osd_px(a, 12), line = text_line_height(1);
        int gap = osd_px(a, 8), w = osd_px(a, 340);
        int h, px, py;
        char why[64];
        if (pad < 8) pad = 8;
        if (w < 250) w = 250;
        h = pad * 2 + line * 3 + gap * 2;
        px = (PORT_SCREEN_W - w) / 2;
        py = (PORT_SCREEN_H - h) / 2;
        text_ellipsize(why, sizeof(why),
                       a->video_err[0] ? a->video_err : "The network was lost",
                       w - pad * 2, 1);
        ui_glass_panel(t, px, py, w, h, 10);
        port_rect_alpha(px + 12, py, w - 24, 2, t->bad, 200);
        text_draw_center(px, py + pad, w, "Playback interrupted", 1, t->bad);
        text_draw_center(px, py + pad + line + gap, w, why, 1, t->text_dim);
        text_draw_center(px, py + pad + (line + gap) * 2, w,
                         "Press X to resume", 1, t->text);
    }

    if (a->video_state == 2 && a->video_osd_panel != PF_OSD_PANEL_NONE)
        draw_panel(a, t);
    else if (a->video_state == 2 &&
             (a->video_osd || a->video_seek_pending || a->video_seeking))
        draw_osd(a, t);
    /* No page chrome while a film is running: the picture owns the screen. */
}

/* ------------------------------------------------------------- page hooks */

void page_player_enter(App *a)
{
    Page *p = app_page(a);
    if (p) p->load = LOADED;
    pf_logf("player: opened (stream preparation)");
}

void page_player_tick(App *a)
{
    if (!a || a->video_state != 2) return;
    if (!a->video_osd || a->video_osd_panel != PF_OSD_PANEL_NONE ||
        a->video_paused || a->video_seeking || a->video_seek_pending)
        return;
    if ((int32_t)(port_now_ms() - a->video_osd_at) >= OSD_HIDE_MS)
        a->video_osd = 0;
}

void page_player_draw(App *a)
{
    const Theme *t = app_theme(a);
    Page *p = app_page(a);
    const Item *it = a->player_item.id[0] ? &a->player_item : &a->detail.item;
    char buf[200];
    char sub[160];
    char line[220];
    int slot;
    int lh = text_line_height(1);
    int panel_h = lh * 3 + 14;

    if (!p) return;
    if (a->video_state == 2 || a->video_state == 3 ||
        (a->video_state == 4 && a->video_frames > 0)) {
        draw_video(a, t);
        return;
    }

    port_rect(0, 0, PORT_SCREEN_W, PORT_SCREEN_H, t->bg);
    ui_header(t, a->video_restart_pending ? "Applying settings" : "Playback",
              it->type ? item_type_name(it->type) : "");

    slot = app_poster_slot(a, it, (int)a->frame_no);
    ui_poster(t, slot, 18, 42, 86, 129, it->name, 0, it->played, it->favorite, 0);

    text_draw_max(118, 40, it->name[0] ? it->name : p->title, 2, t->text, 348);
    item_subtitle(it, sub, sizeof(sub));
    if (sub[0]) text_draw_max(118, 68, sub, 1, t->text_dim, 348);
    item_meta_line(it, buf, sizeof(buf));
    if (buf[0]) text_draw_max(118, 84, buf, 1, t->text_dim, 348);

    if (a->playback_state == LOADING) {
        ui_panel(t, 118, 106, 348, panel_h, t->panel, t->accent);
        if (a->video_restart_pending) {
            text_draw(130, 112, "Applying video settings...", 1, t->accent);
            clock_text(line, sizeof(line), a->video_restart_ticks);
            snprintf(buf, sizeof(buf), "Resuming at %s with the new stream.",
                     line);
            text_draw_max(130, 112 + lh, buf, 1, t->text_dim, 324);
            text_draw(130, 112 + lh * 2,
                      "The film continues from the same point.", 1,
                      t->text_dim);
        } else {
            text_draw(130, 112, "Preparing the stream...", 1, t->accent);
            text_draw(130, 112 + lh,
                      "Asking Jellyfin for a PSP-compatible", 1, t->text_dim);
            text_draw(130, 112 + lh * 2, "H.264/AAC copy at 480x272.", 1,
                      t->text_dim);
        }
    } else if (a->video_state == 1) {
        if (a->subtitle_pending) {
            ui_panel(t, 118, 106, 348, panel_h, t->panel, t->accent);
            text_draw(130, 112, "Loading subtitles...", 1, t->accent);
            text_draw(130, 112 + lh, "Fetching the selected text track.", 1,
                      t->text_dim);
            text_draw(130, 112 + lh * 2, "Playback starts next.", 1,
                      t->text_dim);
        } else {
            ui_panel(t, 118, 106, 348, panel_h, t->panel, t->accent);
            text_draw(130, 112, "Buffering video...", 1, t->accent);
            text_draw(130, 112 + lh,
                      "Fetching the first stream segments.", 1, t->text_dim);
            text_draw(130, 112 + lh * 2,
                      "Playback starts as soon as they arrive.", 1,
                      t->text_dim);
        }
    } else if (a->playback_state == LOADED && a->video_state == 0) {
        ui_panel(t, 118, 106, 348, 54, t->panel, t->accent);
        text_draw(130, 112, "Ready.", 1, t->accent);
    } else if (a->video_state == 4 || a->playback_state == ERROR) {
        ui_panel(t, 118, 106, 348, lh * 3 + 20, t->panel, t->warn);
        text_draw(130, 112, "Could not start playback", 1, t->warn);
        text_draw_max(130, 112 + lh,
                      a->video_err[0] ? a->video_err
                                      : (a->status[0] ? a->status : "Unknown error"),
                      1, t->text_dim, 324);
        text_draw(130, 112 + lh * 2, "Check the server log, then retry.", 1,
                  t->text_dim);
    } else {
        ui_panel(t, 118, 106, 348, 54, t->panel, t->panel_hi);
        text_draw(130, 112, "No stream prepared.", 1, t->text_dim);
    }

    {
        int lines = 2;
        text_draw_wrapped(118, 190, 348, 1, t->text, it->overview, lines);
    }

    if (a->video_state == 4 || a->playback_state == ERROR)
        ui_footer2(t, UI_BTN_CROSS " Retry", UI_BTN_CIRCLE " Back");
    else
        ui_footer2(t, UI_BTN_CIRCLE " Back", UI_BTN_SELECT " Settings");
}

static int osd_top_row(int sel)
{
    return sel == PF_OSD_SUBS || sel == PF_OSD_VIDEO;
}

/* Left/Right stay on the current row: the two function icons, or the five
 * transport controls, wrapping at the row ends. */
static int osd_move_col(int sel, int dir)
{
    if (osd_top_row(sel))
        return sel == PF_OSD_SUBS ? PF_OSD_VIDEO : PF_OSD_SUBS;
    if (dir < 0) {
        switch (sel) {
        case PF_OSD_REW30: return PF_OSD_FWD30;
        case PF_OSD_REW10: return PF_OSD_REW30;
        case PF_OSD_PLAY: return PF_OSD_REW10;
        case PF_OSD_FWD10: return PF_OSD_PLAY;
        case PF_OSD_FWD30: return PF_OSD_FWD10;
        default: return sel;
        }
    }
    switch (sel) {
    case PF_OSD_REW30: return PF_OSD_REW10;
    case PF_OSD_REW10: return PF_OSD_PLAY;
    case PF_OSD_PLAY: return PF_OSD_FWD10;
    case PF_OSD_FWD10: return PF_OSD_FWD30;
    case PF_OSD_FWD30: return PF_OSD_REW30;
    default: return sel;
    }
}

/* Up/Down switch between the transport row and the function row at the
 * nearest column: Rew10/Rew30/Play sit left of centre under Subtitles, while
 * Fwd10/Fwd30 sit under Video & audio. */
static int osd_move_row(int sel, int dir)
{
    if (dir < 0) {
        if (osd_top_row(sel)) return sel;
        return (sel == PF_OSD_FWD10 || sel == PF_OSD_FWD30)
                   ? PF_OSD_VIDEO : PF_OSD_SUBS;
    }
    if (!osd_top_row(sel)) return sel;
    return sel == PF_OSD_SUBS ? PF_OSD_REW10 : PF_OSD_FWD10;
}

/* Fallback for firmware without the console volume API: Up/Down adjust the
 * PCM boost and show a toast.  Do not open the control panel here; opening it
 * would turn the next Up/Down into panel navigation instead of volume. */
static void player_adjust_boost(App *a, int dir)
{
    char msg[48];
    int db = a->cfg.audio_boost_db + (dir > 0 ? 3 : -3);
    if (db < 0) db = 0;
    if (db > 18) db = 18;
    a->cfg.audio_boost_db = db;
    a->cfg.dirty = 1;
    port_audio_set_boost_db(db);
    a->video_boost_at = port_now_ms();
    if (db > 0) snprintf(msg, sizeof(msg), "Volume boost +%d dB", db);
    else pf_strlcpy(msg, "Volume boost off", sizeof(msg));
    app_toast(a, msg, 0);
}

void page_player_input(App *a, PfKey key)
{
    if (!a) return;
    if (a->video_state == 2) {
        long long cur = app_video_position_ticks(a);
        a->video_osd_at = port_now_ms();

        /* The shoulder buttons keep seeking even while the deck or a panel
         * has focus; Left/Right belong to the focused control. */
        if (key == PFK_L) {
            app_seek_playback(a, cur - 30 * 10000000LL);
            return;
        }
        if (key == PFK_R) {
            app_seek_playback(a, cur + 30 * 10000000LL);
            return;
        }

        if (a->video_osd_panel != PF_OSD_PANEL_NONE) {
            panel_input(a, key);
            return;
        }
        /* Square acts on an intro/credits range while one is on screen; the
         * subtitle toggle keeps the same button the rest of the time. */
        if (key == PFK_SQUARE && a->video_segment >= 0 &&
            app_player_skip_segment(a))
            return;
        if ((key == PFK_UP || key == PFK_DOWN) && !a->video_osd) {
            /* With the panel down, Up/Down is the console volume (the same
             * control as the hardware keys; the old boost-only path remains
             * for firmware without it). */
            if (a->vol_ratchet.ok)
                app_volume_step(a, key == PFK_UP ? 1 : -1);
            else
                player_adjust_boost(a, key == PFK_UP ? 1 : -1);
            return;
        }
        if (key == PFK_TRIANGLE) {
            a->video_osd = !a->video_osd;
            if (a->video_osd) a->video_osd_sel = PF_OSD_PLAY;
            return;
        }
        if (a->video_osd) {
            if (key == PFK_UP || key == PFK_DOWN) {
                a->video_boost_at = 0;
                a->video_osd_sel = osd_move_row(a->video_osd_sel,
                                                key == PFK_UP ? -1 : 1);
                return;
            }
            if (key == PFK_LEFT || key == PFK_RIGHT) {
                a->video_boost_at = 0;
                a->video_osd_sel = osd_move_col(a->video_osd_sel,
                                                key == PFK_LEFT ? -1 : 1);
                return;
            }
            if (key == PFK_CIRCLE) {
                a->video_osd = 0;
                return;
            }
            if (key == PFK_START || key == PFK_SELECT) {
                a->video_osd = 0;
                return;
            }
            if (key == PFK_SQUARE) {
                app_player_toggle_subtitles(a);
                return;
            }
            if (key == PFK_CROSS) {
                a->video_boost_at = 0;
                switch (a->video_osd_sel) {
                case PF_OSD_PLAY:
                    a->video_paused = !a->video_paused;
                    port_video_pause(a->video_paused);
                    app_report_progress(a);
                    a->video_osd_at = port_now_ms();
                    break;
                case PF_OSD_REW30:
                    player_skip_chapter_or(a, -1, 30 * 10000000LL);
                    break;
                case PF_OSD_REW10:
                    app_seek_playback(a, cur - 10 * 10000000LL);
                    break;
                case PF_OSD_FWD10:
                    app_seek_playback(a, cur + 10 * 10000000LL);
                    break;
                case PF_OSD_FWD30:
                    player_skip_chapter_or(a, 1, 30 * 10000000LL);
                    break;
                case PF_OSD_SUBS:
                    a->video_osd_panel = PF_OSD_PANEL_SUBS;
                    a->video_panel_focus = panel_row_at(a, 0);
                    break;
                case PF_OSD_VIDEO:
                    a->video_osd_panel = PF_OSD_PANEL_VIDEO;
                    a->video_panel_focus = panel_row_at(a, 0);
                    break;
                default:
                    break;
                }
                return;
            }
            return;
        }

        if (key == PFK_CROSS) {
            a->video_paused = !a->video_paused;
            port_video_pause(a->video_paused);
            app_report_progress(a);
            a->video_osd = 1;
            a->video_osd_sel = PF_OSD_PLAY;
            return;
        }
        if (key == PFK_START || key == PFK_SELECT) {
            a->video_osd = 1;
            a->video_osd_sel = PF_OSD_PLAY;
            return;
        }
        if (key == PFK_SQUARE) {
            app_player_toggle_subtitles(a);
            return;
        }
        if (key == PFK_LEFT) {
            app_seek_playback(a, cur - 10 * 10000000LL);
            return;
        }
        if (key == PFK_RIGHT) {
            app_seek_playback(a, cur + 10 * 10000000LL);
            return;
        }
        if (key == PFK_L) {
            app_seek_playback(a, cur - 30 * 10000000LL);
            return;
        }
        if (key == PFK_R) {
            app_seek_playback(a, cur + 30 * 10000000LL);
            return;
        }
        return;
    }
    if (a->video_state == 3) {
        if (key == PFK_CIRCLE && a->autoplay_state == 2) {
            app_autoplay_cancel(a);
            app_toast(a, "Autoplay cancelled", 0);
            return;
        }
        if (key == PFK_CROSS && a->autoplay_state == 2) {
            app_autoplay_start_now(a);
            return;
        }
    }
    if (key == PFK_CROSS &&
        (a->video_state == 4 || a->playback_state == ERROR ||
         a->video_state == 3)) {
        if (a->video_state == 3) a->player_item.position_ticks = 0;
        app_start_playback(a);
        return;
    }
}
