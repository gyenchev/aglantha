/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "page/page.h"
#include "view/widget.h"
#include "view/list.h"
#include "view/buttons.h"
#include "view/font.h"
#include "port/port.h"

enum {
    DA_PLAY = 0,
    DA_START,
    DA_AUDIO,
    DA_SUB,
    DA_WATCHED,
    DA_FAV,
    DA_SHUFFLE,
    DA_MIX,
    DA_MAX
};

#define TRACK_MENU_VISIBLE 6

/* Season row on a series page: small 2:3 posters with the name underneath. */
#define SEASON_CARD_W 48
#define SEASON_CARD_H 72
#define SEASON_CARD_GAP 8

/* Episode list on a season page. */
#define EPISODE_ROW_H 22
#define EPISODE_TOP   136

static int episode_rows_visible(void)
{
    int rows = (UI_BODY_Y + UI_BODY_H - EPISODE_TOP) / EPISODE_ROW_H;
    return rows > 0 ? rows : 1;
}

/* The episode list and the season row are both one-column views of the shared
 * model: the page keeps its own fields, so map them in and copy them back. */
static void detail_list_ensure(int *focus, int *scroll, int total, int visible)
{
    UiList l;
    l.focus = *focus;
    l.scroll = *scroll;
    l.total = total;
    l.visible = visible;
    l.cols = 1;
    ui_list_ensure(&l);
    *focus = l.focus;
    *scroll = l.scroll;
}

static void action_grid(int act, int *col, int *row)
{
    switch (act) {
    case DA_PLAY:
        *col = 0; *row = 0;
        break;
    case DA_START:
        *col = 1; *row = 0;
        break;
    case DA_WATCHED:
        *col = 2; *row = 0;
        break;
    case DA_FAV:
        *col = 3; *row = 0;
        break;
    case DA_AUDIO:
        *col = 0; *row = 1;
        break;
    case DA_SUB:
        *col = 2; *row = 1;
        break;
    case DA_SHUFFLE:
        *col = 1; *row = 1;
        break;
    case DA_MIX:
        *col = 3; *row = 1;
        break;
    default:
        *col = 0; *row = 0;
        break;
    }
}

/* Arrow keys move through the action grid; unavailable tiles are skipped. */
static void detail_move_focus(const int *acts, int nacts, int *focus, PfKey key)
{
    int cur = acts[*focus];
    int c0, r0, best = -1, best_score = 0x7fffffff;
    int i;
    action_grid(cur, &c0, &r0);
    for (i = 0; i < nacts; i++) {
        int col, row, score;
        if (i == *focus) continue;
        action_grid(acts[i], &col, &row);
        if (key == PFK_LEFT || key == PFK_RIGHT) {
            int d = col - c0;
            if (row != r0) continue;
            if (key == PFK_LEFT ? d >= 0 : d <= 0) continue;
            score = d < 0 ? -d : d;
        } else {
            int dr = row - r0;
            int dc = col - c0;
            if (key == PFK_UP ? dr >= 0 : dr <= 0) continue;
            score = (dr < 0 ? -dr : dr) * 100 + (dc < 0 ? -dc : dc) * 4;
        }
        if (score < best_score) {
            best_score = score;
            best = i;
        }
    }
    if (best >= 0) *focus = best;
}

static int track_menu_count(const ItemDetail *d, int kind)
{
    /* Subtitles include an Off row. */
    return track_count_of(d->tracks, d->track_count, kind == 1 ? 0 : 1) +
           (kind == 2 ? 1 : 0);
}

static int track_menu_index(const ItemDetail *d, int kind, int pos)
{
    if (kind == 2) {
        if (pos <= 0) return -1;
        pos--;
    }
    return track_nth(d->tracks, d->track_count, kind == 1 ? 0 : 1, pos);
}

static int track_menu_pos(const ItemDetail *d, int kind, int track_index)
{
    int pos;
    if (kind == 2 && track_index < 0) return 0;
    pos = track_position(d->tracks, d->track_count, kind == 1 ? 0 : 1,
                         track_index);
    if (pos < 0) return 0;
    return pos + (kind == 2 ? 1 : 0);
}

static void draw_track_menu(App *a, const Theme *t, Page *p)
{
    const ItemDetail *d = &a->detail;
    int count = track_menu_count(d, p->menu);
    int visible = count < TRACK_MENU_VISIBLE ? count : TRACK_MENU_VISIBLE;
    int ui = a->cfg.ui_size;
    int row_h = ui >= 2 ? 18 : (ui == 1 ? 20 : 22);
    int w = ui >= 2 ? 230 : (ui == 1 ? 260 : 300);
    int x = (PORT_SCREEN_W - w) / 2;
    int h = 26 + visible * row_h + (ui >= 2 ? 18 : 22);
    int y = (PORT_SCREEN_H - h) / 2;
    int pct = ui_ease(ui_anim_pct(p->menu_at, 140));
    int first, i;
    char footer[96];

    if (count <= 0) return;
    if (y < UI_BODY_Y) y = UI_BODY_Y;
    y -= (100 - pct) * 10 / 100;
    first = p->menu_focus - 2;
    if (first > count - visible) first = count - visible;
    if (first < 0) first = 0;

    port_rect_alpha(0, UI_HEADER_H, PORT_SCREEN_W,
                    PORT_SCREEN_H - UI_HEADER_H, 0x0000,
                    (uint8_t)(150 * pct / 100));
    ui_shadow(x, y, w, h);
    ui_panel(t, x, y, w, h, t->panel, t->accent);
    text_draw(x + 10, y + 5, p->menu == 1 ? "Audio track" : "Subtitles",
              1, t->accent);
    for (i = 0; i < visible; i++) {
        int pos = first + i;
        int track = track_menu_index(d, p->menu, pos);
        int ry = y + 24 + i * row_h;
        int focused = pos == p->menu_focus;
        char label[96];
        if (p->menu == 2 && pos == 0) pf_strlcpy(label, "Off", sizeof(label));
        else detail_track_label(d, p->menu == 1 ? 0 : 1, track, label,
                                sizeof(label));
        if (focused) {
            ui_gradient_round(x + 5, ry, w - 10, row_h - 2, 3,
                              ui_mix(t->accent, 0xFFFF, 1, 6), t->accent);
        }
        text_draw(x + 12, ry + (row_h - text_line_height(1)) / 2, label, 1,
                  focused ? t->on_accent : t->text);
        if ((p->menu == 1 && track == p->audio_index) ||
            (p->menu == 2 && track == p->sub_index))
            text_draw(x + w - 20, ry + (row_h - text_line_height(1)) / 2,
                      "\xE2\x9C\x93", 1,
                      focused ? t->on_accent : t->good);
    }
    snprintf(footer, sizeof(footer), "%s Apply  %s Close",
             UI_BTN_CROSS, UI_BTN_CIRCLE);
    text_draw(x + 10, y + h - text_line_height(1) - 4, footer, 1,
              t->text_faint);
}

/* "Start over" is only useful when the item Play/Play Next would open has a
 * saved position.  On a series or season that is the next-up episode, which
 * arrives asynchronously. */
static int detail_can_start_over(const App *a, const ItemDetail *d)
{
    if (d->item.type == PF_ITEM_SERIES || d->item.type == PF_ITEM_SEASON)
        return a->play_next_ok && a->play_next.position_ticks > 0;
    return d->item.position_ticks > 0;
}

/* The position Play would resume from, for any playable item type. */
static long long detail_play_position(const App *a, const ItemDetail *d)
{
    if (d->item.type == PF_ITEM_SERIES || d->item.type == PF_ITEM_SEASON)
        return a->play_next_ok ? a->play_next.position_ticks : 0;
    return d->item.position_ticks;
}

static void detail_clock(char *buf, size_t cap, long long ticks)
{
    long long s = ticks / 10000000LL;
    if (s < 0) s = 0;
    if (s >= 3600)
        snprintf(buf, cap, "%lld:%02lld:%02lld", s / 3600, (s / 60) % 60,
                 s % 60);
    else
        snprintf(buf, cap, "%02lld:%02lld", (s / 60) % 60, s % 60);
}

static void detail_open_play(App *a, Page *p, int start_over)
{
    ItemDetail *d = &a->detail;
    p->resume_prompt = 0;
    if (d->item.type == PF_ITEM_SERIES || d->item.type == PF_ITEM_SEASON) {
        if (!a->play_next_ok) {
            app_play_next(a);
            return;
        }
        if (start_over) app_open_player_from_start(a, &a->play_next);
        else app_open_player(a, &a->play_next);
        return;
    }
    if (start_over) app_open_player_from_start(a, &d->item);
    else app_open_player(a, &d->item);
}

static void draw_resume_popup(App *a, const Theme *t, Page *p)
{
    char when[32], line[96];
    int w = 320, h = 108;
    int x = (PORT_SCREEN_W - w) / 2;
    int y = 92;
    int i;

    port_rect_alpha(0, UI_HEADER_H, PORT_SCREEN_W,
                    PORT_SCREEN_H - UI_HEADER_H, 0x0000, 140);
    ui_panel(t, x, y, w, h, t->panel, t->accent);
    text_draw(x + 12, y + 8, "Continue playback", 1, t->accent);
    detail_clock(when, sizeof(when), p->resume_ticks);
    snprintf(line, sizeof(line), "Continue from %s", when);
    for (i = 0; i < 2; i++) {
        int ry = y + 34 + i * 24;
        const char *label = i == 0 ? line : "Start over";
        int on = p->resume_focus == i;
        if (on) {
            ui_gradient_round(x + 6, ry, w - 12, 22, 3,
                              ui_mix(t->panel_hi, t->accent, 1, 8),
                              t->panel_hi);
            port_rect(x + 7, ry + 2, 3, 18, t->accent);
        }
        if (i == 1)
            text_draw_max(x + 30, ry + 4, label, 1,
                          on ? t->text : t->text_dim, w - 50);
        else
            text_draw_max(x + 14, ry + 4, label, 1,
                          on ? t->text : t->text_dim, w - 28);
    }
    text_draw(x + 12, y + h - 18, UI_BTN_CROSS " Play  " UI_BTN_CIRCLE
              " Cancel", 1, t->text_faint);
}

static int detail_actions(const App *a, const Page *p, const ItemDetail *d, int *acts)
{
    int n = 0;
    int audio = track_count_of(d->tracks, d->track_count, 0);
    int has_audio = audio > 0;
    int has_sub = d->track_count > audio;
    if (d->item.type == PF_ITEM_ARTIST || d->item.type == PF_ITEM_ALBUM) {
        acts[n++] = DA_PLAY;
        acts[n++] = DA_SHUFFLE;
        acts[n++] = DA_MIX;
        acts[n++] = DA_FAV;
        (void)p;
        return n;
    }
    if (d->item.type == PF_ITEM_SERIES || d->item.type == PF_ITEM_SEASON ||
        item_is_playable(&d->item))
        acts[n++] = DA_PLAY;
    if (d->item.type == PF_ITEM_AUDIO) {
        acts[n++] = DA_SHUFFLE;
        acts[n++] = DA_MIX;
        acts[n++] = DA_FAV;
        (void)p;
        return n;
    }
    if (detail_can_start_over(a, d)) acts[n++] = DA_START;
    if (has_audio) acts[n++] = DA_AUDIO;
    if (has_sub) acts[n++] = DA_SUB;
    acts[n++] = DA_WATCHED;
    acts[n++] = DA_FAV;
    (void)p;
    return n;
}

void page_detail_default_tracks(App *a, Page *p, ItemDetail *d)
{
    p->audio_index = detail_audio_index(d, a->cfg.audio_lang);
    p->sub_index = detail_sub_index(d, a->cfg.sub_lang);
}

void page_detail_enter(App *a)
{
    Page *p = app_page(a);
    if (!p) return;
    p->detail_focus = 0;
    p->audio_index = -1;
    p->sub_index = -1;
    if (p->load == LOAD_IDLE) app_load_detail(a);
}

static void track_persist(App *a, Page *p)
{
    if (p->audio_index >= 0 && p->audio_index < a->detail.track_count) {
        const Track *t = &a->detail.tracks[p->audio_index];
        pf_strlcpy(a->cfg.audio_lang, t->language, sizeof(a->cfg.audio_lang));
    } else {
        a->cfg.audio_lang[0] = 0;
    }
    if (p->sub_index < 0) {
        pf_strlcpy(a->cfg.sub_lang, "off", sizeof(a->cfg.sub_lang));
    } else if (p->sub_index < a->detail.track_count) {
        pf_strlcpy(a->cfg.sub_lang, a->detail.tracks[p->sub_index].language,
                   sizeof(a->cfg.sub_lang));
    }
    a->cfg.dirty = 1;
}

static int season_cols(void)
{
    int n = (PORT_SCREEN_W - UI_MARGIN * 2) / (SEASON_CARD_W + SEASON_CARD_GAP);
    return n > 0 ? n : 1;
}

static void draw_desc_marker(const Theme *t, int x, int y, int w, int lines)
{
    int lh = text_wrap_line_height(1);
    if (lines <= 0) return;
    port_rect_alpha(x - 4, y - 3, w + 8, lines * lh + 6, t->accent, 40);
    port_rect(x - 4, y - 1, 3, lines * lh + 2, t->accent);
}

static void draw_desc_popup(App *a, const Theme *t, Page *p)
{
    const ItemDetail *d = &a->detail;
    int x = UI_MARGIN;
    int w = PORT_SCREEN_W - UI_MARGIN * 2;
    int y = UI_BODY_Y + 2;
    int h = PORT_SCREEN_H - y - 2;
    int pct = ui_ease(ui_anim_pct(p->desc_at, 140));
    int lh = text_wrap_line_height(1);
    int rows = (h - 24 - lh - 8) / lh;
    int total = text_wrap_count(w - 20, 1, d->item.overview);
    char hint[96];

    if (rows < 1) rows = 1;
    if (p->desc_scroll > total - rows) p->desc_scroll = total - rows;
    if (p->desc_scroll < 0) p->desc_scroll = 0;

    port_rect_alpha(0, UI_HEADER_H, PORT_SCREEN_W,
                    PORT_SCREEN_H - UI_HEADER_H, 0x0000,
                    (uint8_t)(140 * pct / 100));
    y -= (100 - pct) * 8 / 100;
    ui_shadow(x, y, w, h);
    ui_panel(t, x, y, w, h, t->panel, t->accent);
    text_draw(x + 10, y + 6, "Description", 1, t->accent);
    if (d->item.overview[0])
        text_draw_wrapped_from(x + 10, y + 24, w - 20, 1, t->text,
                               d->item.overview, p->desc_scroll, rows);
    else
        text_draw(x + 10, y + 24, "No description.", 1, t->text_faint);
    if (total > rows)
        snprintf(hint, sizeof(hint), "%s%s Scroll   %s Close", UI_BTN_UP,
                 UI_BTN_DOWN, UI_BTN_CIRCLE);
    else
        snprintf(hint, sizeof(hint), "%s Close", UI_BTN_CIRCLE);
    text_draw(x + 10, y + h - lh - 4, hint, 1, t->text_faint);
}

/* Series header: compact poster and text, Play Next plus Watched/Favourite, and
 * the season posters underneath.  Down moves from the buttons to the row. */
static void detail_draw_series(App *a, const Theme *t, Page *p, ItemDetail *d)
{
    int acts[DA_MAX];
    int nacts, i, focus = p->detail_focus;
    int zone = p->detail_zone;
    int can_start = detail_can_start_over(a, d);
    char buf[256];

    ui_poster(t, app_poster_slot(a, &d->item, (int)a->frame_no), 14, 42, 72, 108,
              d->item.name, 0, d->item.played, d->item.favorite, 0);
    {
        int title_scale = text_width(d->item.name, 2) <= 370 ? 2 : 1;
        text_draw_max(96, title_scale == 2 ? 36 : 42, d->item.name, title_scale,
                      t->text, 372);
    }
    {
        char sub[160];
        item_subtitle(&d->item, sub, sizeof(sub));
        if (sub[0]) text_draw_max(96, 64, sub, 1, t->text_dim, 372);
        item_meta_line(&d->item, buf, sizeof(buf));
        if (buf[0]) text_draw_max(96, 80, buf, 1, t->text_dim, 372);
        if (p->desc_focus && d->item.overview[0])
            draw_desc_marker(t, 96, 96, 372, 1);
        text_draw_wrapped(96, 96, 372, 1, t->text, d->item.overview, 1);
    }

    nacts = detail_actions(a, p, d, acts);
    if (focus >= nacts) focus = nacts - 1;
    if (focus < 0) focus = 0;
    p->detail_focus = focus;
    for (i = 0; i < nacts; i++) {
        int act = acts[i];
        int f = zone == 0 && i == focus && !p->desc_focus;
        if (act == DA_PLAY) {
            ui_action(t, 96, 118, can_start ? 78 : 150, 26, "Play Next", f,
                      1, 0, a->play_next_ok ? t->accent : t->panel_hi);
        } else if (act == DA_START) {
            ui_action(t, 180, 118, 84, 26, "Start over", f, 1, 0, t->accent);
        } else if (act == DA_WATCHED) {
            char label[40];
            snprintf(label, sizeof(label), "%s Watched",
                     d->item.played ? "\xE2\x9C\x93" : "");
            ui_action(t, can_start ? 270 : 254, 118, can_start ? 92 : 100, 26,
                      label, f, 1, d->item.played, t->good);
        } else if (act == DA_FAV) {
            ui_action(t, can_start ? 368 : 362, 118, can_start ? 100 : 106, 26,
                      "\xE2\x98\x85 Favourite", f, 1, d->item.favorite, t->warn);
        }
    }

    text_draw(96, 148, "Seasons", 1, zone == 1 ? t->accent : t->text_dim);
    if (a->season_state == LOADING && a->season_count == 0) {
        text_draw(96, 164, "Loading seasons...", 1, t->text_faint);
    } else if (a->season_count == 0) {
        text_draw(96, 164, a->season_state == ERROR ? "Seasons unavailable"
                                                    : "No seasons",
                  1, t->text_faint);
    } else {
        int cols = season_cols();
        detail_list_ensure(&p->season_focus, &p->season_scroll,
                           a->season_count, cols);
        for (i = 0; i < cols; i++) {
            int idx = p->season_scroll + i;
            int x;
            if (idx >= a->season_count) break;
            x = UI_MARGIN + i * (SEASON_CARD_W + SEASON_CARD_GAP);
            const char *label = a->seasons[idx].name;
            char short_label[16];
            if (text_width(label, 1) > SEASON_CARD_W + SEASON_CARD_GAP &&
                a->seasons[idx].episode_number > 0) {
                snprintf(short_label, sizeof(short_label), "S%d",
                         a->seasons[idx].episode_number);
                label = short_label;
            }
            ui_poster(t, app_poster_slot(a, &a->seasons[idx], (int)a->frame_no),
                      x, 162, SEASON_CARD_W, SEASON_CARD_H, a->seasons[idx].name,
                      zone == 1 && idx == p->season_focus,
                      a->seasons[idx].played, 0, 0);
            text_draw_max(x, 162 + SEASON_CARD_H + 2, label, 1,
                          zone == 1 && idx == p->season_focus ? t->accent
                                                              : t->text_dim,
                          SEASON_CARD_W + SEASON_CARD_GAP);
        }
    }

    if (p->desc_focus)
        ui_footer(t, UI_BTN_CROSS " Expand  " UI_BTN_CIRCLE " Back");
    else if (zone == 1)
        ui_footer(t, UI_BTN_CROSS " Episodes  " UI_BTN_SQUARE " Watched  "
                  UI_BTN_TRIANGLE " Fav  " UI_BTN_CIRCLE " Back");
    else
        ui_footer(t, UI_BTN_CROSS " Select  " UI_BTN_SQUARE " Watched  "
                  UI_BTN_TRIANGLE " Fav  " UI_BTN_CIRCLE " Back");
}

static void detail_draw_episode_list(App *a, const Theme *t, Page *p)
{
    int rows = episode_rows_visible();
    int i;
    detail_list_ensure(&p->episode_focus, &p->episode_scroll,
                       a->episode_count, rows);
    for (i = 0; i < rows; i++) {
        int idx = p->episode_scroll + i;
        int y = EPISODE_TOP + i * EPISODE_ROW_H;
        const Item *ep;
        int focused;
        char num[16];
        if (idx >= a->episode_count) break;
        ep = &a->episodes[idx];
        focused = p->detail_zone == 1 && idx == p->episode_focus;
        if (focused) {
            ui_gradient_round(UI_MARGIN, y, PORT_SCREEN_W - UI_MARGIN * 2,
                              EPISODE_ROW_H - 2, 3,
                              ui_mix(t->panel_hi, t->accent, 1, 10), t->panel_hi);
            ui_round_rect(UI_MARGIN + 1, y + 2, 3, EPISODE_ROW_H - 6, 2, t->accent);
        }
        if (ep->season_number > 0 && ep->episode_number > 0)
            snprintf(num, sizeof(num), "S%dE%d", ep->season_number,
                     ep->episode_number);
        else if (ep->episode_number > 0)
            snprintf(num, sizeof(num), "E%d", ep->episode_number);
        else
            snprintf(num, sizeof(num), "%d", idx + 1);
        text_draw(UI_MARGIN + 6, y + 3, num, 1, t->accent);
        text_draw_max(UI_MARGIN + 56, y + 3, ep->name, 1, t->text, 350);
        if (ep->played)
            text_draw(PORT_SCREEN_W - UI_MARGIN - 14, y + 3, "\xE2\x9C\x93", 1,
                      t->good);
        if (ep->position_ticks > 0)
            ui_progress(t, UI_MARGIN + 56, y + EPISODE_ROW_H - 5, 140, 2,
                        item_progress_pct(ep));
    }
}

/* Season header: same idea as the series page, with the episode list below. */
static void detail_draw_season(App *a, const Theme *t, Page *p, ItemDetail *d)
{
    int acts[DA_MAX];
    int nacts, i, focus = p->detail_focus;
    int zone = p->detail_zone;
    int can_start = detail_can_start_over(a, d);
    char buf[256];

    ui_poster(t, app_poster_slot(a, &d->item, (int)a->frame_no), 14, 34, 56, 84,
              d->item.name, 0, d->item.played, d->item.favorite, 0);
    {
        int title_scale = text_width(d->item.name, 2) <= 388 ? 2 : 1;
        text_draw_max(80, title_scale == 2 ? 28 : 34, d->item.name, title_scale,
                      t->text, 388);
    }
    {
        char sub[160];
        item_subtitle(&d->item, sub, sizeof(sub));
        if (sub[0]) text_draw_max(80, 54, sub, 1, t->text_dim, 388);
        item_meta_line(&d->item, buf, sizeof(buf));
        if (buf[0]) text_draw_max(80, 70, buf, 1, t->text_dim, 388);
        if (p->desc_focus && d->item.overview[0])
            draw_desc_marker(t, 80, 84, 388, 1);
        text_draw_wrapped(80, 84, 388, 1, t->text, d->item.overview, 1);
    }

    nacts = detail_actions(a, p, d, acts);
    if (focus >= nacts) focus = nacts - 1;
    if (focus < 0) focus = 0;
    p->detail_focus = focus;
    for (i = 0; i < nacts; i++) {
        int act = acts[i];
        int f = zone == 0 && i == focus && !p->desc_focus;
        if (act == DA_PLAY) {
            ui_action(t, 80, 98, can_start ? 84 : 150, 22, "Play Next", f, 1,
                      0, a->play_next_ok ? t->accent : t->panel_hi);
        } else if (act == DA_START) {
            ui_action(t, 170, 98, 88, 22, "Start over", f, 1, 0, t->accent);
        } else if (act == DA_WATCHED) {
            char label[40];
            snprintf(label, sizeof(label), "%s Watched",
                     d->item.played ? "\xE2\x9C\x93" : "");
            ui_action(t, can_start ? 264 : 238, 98, can_start ? 96 : 100, 22,
                      label, f, 1, d->item.played, t->good);
        } else if (act == DA_FAV) {
            ui_action(t, can_start ? 366 : 346, 98, can_start ? 102 : 106, 22,
                      "\xE2\x98\x85 Favourite", f, 1, d->item.favorite, t->warn);
        }
    }

    text_draw(UI_MARGIN, 124, "Episodes", 1,
              zone == 1 ? t->accent : t->text_dim);
    if (a->episode_state == LOADING && a->episode_count == 0) {
        text_draw(UI_MARGIN, 140, "Loading episodes...", 1, t->text_faint);
    } else if (a->episode_count == 0) {
        text_draw(UI_MARGIN, 140, a->episode_state == ERROR
                                     ? "Episodes unavailable" : "No episodes",
                  1, t->text_faint);
    } else {
        char count[32];
        snprintf(count, sizeof(count), "%d episodes", a->episode_count);
        text_draw(PORT_SCREEN_W - UI_MARGIN - text_width(count, 1), 124, count, 1,
                  t->text_faint);
        detail_draw_episode_list(a, t, p);
    }

    if (p->desc_focus)
        ui_footer(t, UI_BTN_CROSS " Expand  " UI_BTN_CIRCLE " Back");
    else if (zone == 1)
        ui_footer(t, UI_BTN_CROSS " Open  " UI_BTN_SQUARE " Watched  "
                  UI_BTN_TRIANGLE " Fav  " UI_BTN_CIRCLE " Back");
    else
        ui_footer(t, UI_BTN_CROSS " Select  " UI_BTN_DOWN " Episodes  "
                  UI_BTN_CIRCLE " Back");
}

static int music_track_rows(void)
{
    int rows = (UI_BODY_Y + UI_BODY_H - 150) / 22;
    return rows > 0 ? rows : 1;
}

static void draw_music_track_row(App *a, const Theme *t, Page *p, int idx,
                                 int y)
{
    const Item *it = &a->music_tracks[idx];
    int focused = (p->detail_zone == 1 || p->detail_zone == 2) &&
                  idx == p->episode_focus;
    char num[24], dur[24], plays[24];
    if (focused) {
        ui_gradient_round(UI_MARGIN, y, PORT_SCREEN_W - UI_MARGIN * 2, 20, 3,
                          ui_mix(t->panel_hi, t->accent, 1, 10), t->panel_hi);
        ui_round_rect(UI_MARGIN + 1, y + 2, 3, 16, 2, t->accent);
    }
    if (it->disc_number > 1)
        snprintf(num, sizeof(num), "%d-%02d", it->disc_number, it->track_number);
    else
        snprintf(num, sizeof(num), "%02d", it->track_number > 0
                                              ? it->track_number : idx + 1);
    text_draw(UI_MARGIN + 6, y + 3, num, 1, t->accent);
    text_draw_max(UI_MARGIN + 42, y + 3, it->name, 1,
                  focused ? t->accent : t->text, 300);
    if (it->runtime_ticks > 0) {
        pf_format_ticks(dur, sizeof(dur), it->runtime_ticks);
        text_draw(PORT_SCREEN_W - UI_MARGIN - text_width(dur, 1) - 46,
                  y + 3, dur, 1, t->text_dim);
    }
    if (it->play_count > 0) {
        snprintf(plays, sizeof(plays), "%d", it->play_count);
        text_draw(PORT_SCREEN_W - UI_MARGIN - text_width(plays, 1) - 20,
                  y + 3, plays, 1, t->text_faint);
    }
    if (it->favorite)
        text_draw(PORT_SCREEN_W - UI_MARGIN - 10, y + 3, "\xE2\x98\x85", 1,
                  t->warn);
}

static void draw_music_actions(App *a, const Theme *t, Page *p)
{
    int acts[DA_MAX];
    int nacts = detail_actions(a, p, &a->detail, acts);
    int i, focus = p->detail_focus, can_start = 0;
    if (focus >= nacts) focus = nacts - 1;
    if (focus < 0) focus = 0;
    p->detail_focus = focus;
    for (i = 0; i < nacts; i++) {
        int act = acts[i];
        int f = p->detail_zone == 0 && i == focus;
        if (act == DA_PLAY) {
            ui_action(t, 96, 118, 86, 24,
                      a->detail.item.type == PF_ITEM_AUDIO ? "Play" : "Play all",
                      f, 1, 0, t->accent);
            can_start = 1;
        } else if (act == DA_SHUFFLE) {
            ui_action(t, 188, 118, 78, 24, "Shuffle", f, 1,
                      a->music_shuffle, t->accent);
        } else if (act == DA_MIX) {
            ui_action(t, 272, 118, 90, 24, "Instant mix", f, 1, 0, t->panel_hi);
        } else if (act == DA_FAV) {
            ui_action(t, 368, 118, 98, 24, "\xE2\x98\x85 Favourite", f, 1,
                      a->detail.item.favorite, t->warn);
        }
    }
    (void)can_start;
}

static void detail_draw_artist(App *a, const Theme *t, Page *p, ItemDetail *d)
{
    char buf[256];
    ui_poster(t, app_poster_slot(a, &d->item, (int)a->frame_no), 14, 34, 72, 108,
              d->item.name, 0, 0, d->item.favorite, 0);
    text_draw_max(96, 34, d->item.name, 2, t->text, 372);
    item_meta_line(&d->item, buf, sizeof(buf));
    if (buf[0]) text_draw_max(96, 60, buf, 1, t->text_dim, 372);
    text_draw_wrapped(96, 78, 372, 1, t->text, d->item.overview, 2);
    draw_music_actions(a, t, p);

    text_draw(96, 148, "Albums", 1,
              p->detail_zone == 1 ? t->accent : t->text_dim);
    text_draw(166, 148, "Top tracks", 1,
              p->detail_zone == 2 ? t->accent : t->text_dim);
    if (p->detail_zone == 1) {
        int cols = (PORT_SCREEN_W - UI_MARGIN * 2) / 66;
        int i, cw = 58, ch = 87;
        if (cols < 1) cols = 1;
        if (a->music_album_state == LOADING && a->music_album_count == 0) {
            text_draw(UI_MARGIN, 168, "Loading albums...", 1, t->text_faint);
        } else if (a->music_album_count == 0) {
            text_draw(UI_MARGIN, 168, "No albums", 1, t->text_faint);
        } else {
            if (p->season_focus >= a->music_album_count)
                p->season_focus = a->music_album_count - 1;
            for (i = 0; i < cols; i++) {
                int idx = p->season_scroll + i;
                int x;
                if (idx >= a->music_album_count) break;
                x = UI_MARGIN + i * 66;
                ui_poster(t, app_poster_slot(a, &a->music_albums[idx],
                                             (int)a->frame_no),
                          x, 166, cw, ch, a->music_albums[idx].name,
                          idx == p->season_focus, 0,
                          a->music_albums[idx].favorite, 0);
                text_draw_max(x, 166 + ch + 1, a->music_albums[idx].name, 1,
                              idx == p->season_focus ? t->accent : t->text_dim,
                              62);
            }
        }
    } else if (p->detail_zone == 2) {
        int rows = music_track_rows();
        int i;
        if (a->music_track_state == LOADING && a->music_track_count == 0) {
            text_draw(UI_MARGIN, 168, "Loading tracks...", 1, t->text_faint);
        } else if (a->music_track_count == 0) {
            text_draw(UI_MARGIN, 168, "No tracks", 1, t->text_faint);
        } else {
            detail_list_ensure(&p->episode_focus, &p->episode_scroll,
                               a->music_track_count, rows);
            for (i = 0; i < rows; i++) {
                int idx = p->episode_scroll + i;
                if (idx >= a->music_track_count) break;
                draw_music_track_row(a, t, p, idx, 164 + i * 22);
            }
        }
    }
    if (p->detail_zone == 1)
        ui_footer(t, UI_BTN_CROSS " Open  " UI_BTN_DOWN " Tracks  "
                  UI_BTN_CIRCLE " Back");
    else if (p->detail_zone == 2)
        ui_footer(t, UI_BTN_CROSS " Play  " UI_BTN_UP " Albums  "
                  UI_BTN_SQUARE " Watched  " UI_BTN_TRIANGLE " Fav");
    else
        ui_footer(t, UI_BTN_CROSS " Select  " UI_BTN_DOWN " Browse  "
                  UI_BTN_CIRCLE " Back");
}

static void detail_draw_album(App *a, const Theme *t, Page *p, ItemDetail *d)
{
    char buf[256];
    char sub[140];
    ui_poster(t, app_poster_slot(a, &d->item, (int)a->frame_no), 14, 34, 72, 108,
              d->item.name, 0, 0, d->item.favorite, 0);
    text_draw_max(96, 34, d->item.name, 2, t->text, 372);
    item_subtitle(&d->item, sub, sizeof(sub));
    if (sub[0]) text_draw_max(96, 60, sub, 1, t->text_dim, 372);
    item_meta_line(&d->item, buf, sizeof(buf));
    if (buf[0]) text_draw_max(96, 76, buf, 1, t->text_dim, 372);
    draw_music_actions(a, t, p);
    text_draw(96, 148, "Tracks", 1,
              p->detail_zone == 1 ? t->accent : t->text_dim);
    {
        int rows = music_track_rows();
        int i;
        if (a->music_track_state == LOADING && a->music_track_count == 0) {
            text_draw(96, 166, "Loading tracks...", 1, t->text_faint);
        } else if (a->music_track_count == 0) {
            text_draw(96, 166, "No tracks", 1, t->text_faint);
        } else {
            detail_list_ensure(&p->episode_focus, &p->episode_scroll,
                               a->music_track_count, rows);
            for (i = 0; i < rows; i++) {
                int idx = p->episode_scroll + i;
                if (idx >= a->music_track_count) break;
                draw_music_track_row(a, t, p, idx, 164 + i * 22);
            }
        }
    }
    ui_footer(t, UI_BTN_CROSS " Play  " UI_BTN_DOWN " Tracks  "
              UI_BTN_SQUARE " Watched  " UI_BTN_TRIANGLE " Fav");
}

void page_detail_draw(App *a)
{
    const Theme *t = app_theme(a);
    Page *p = app_page(a);
    ItemDetail *d = &a->detail;
    int acts[DA_MAX];
    int nacts, i;
    int focus;
    char buf[256];
    int bslot;

    if (!p) return;
    ui_header(t, p->title, d->item.type ? item_type_name(d->item.type) : "");
    if (p->load == ERROR) {
        ui_error(t, UI_MARGIN, UI_BODY_Y, PORT_SCREEN_W - 20, UI_BODY_H,
                 "Could not load this item", p->err,
                 UI_BTN_CROSS " Retry   " UI_BTN_CIRCLE " Back");
        ui_footer2(t, UI_BTN_CROSS " Retry", UI_BTN_CIRCLE " Back");
        return;
    }
    if (p->load == LOADING && !d->item.id[0]) {
        ui_loading(t, UI_MARGIN, UI_BODY_Y, PORT_SCREEN_W - 20, UI_BODY_H,
                   "Loading details...", (int)a->frame_no);
        ui_footer2(t, "", UI_BTN_CIRCLE " Back");
        return;
    }

    bslot = app_backdrop_slot(a, d, (int)a->frame_no);
    if (bslot >= 0) {
        PortQuad q;
        q.x = 0;
        q.y = UI_HEADER_H;
        q.w = PORT_SCREEN_W;
        q.h = 140;
        q.u0 = 0;
        q.v0 = 0;
        /* The artwork fills 480x256 of a 512x256 texture.  Stop half a texel
         * short of the last artwork column/row so linear filtering never
         * blends the zero padding into the edge. */
        q.u1 = (uint16_t)(480 * 65536 / 512 - 65536 / (512 * 2));
        q.v1 = (uint16_t)(65536 - 65536 / (256 * 2));
        q.color = 0xFFFF;
        q.alpha = 255;
        port_draw_quads(PORT_TEX_BACKDROP, &q, 1);
        port_rect_alpha(0, UI_HEADER_H, PORT_SCREEN_W, 140, 0x0000, 150);
    } else {
        port_rect(0, UI_HEADER_H, PORT_SCREEN_W, 140, t->bg_alt);
    }

    if (d->item.type == PF_ITEM_ARTIST) {
        detail_draw_artist(a, t, p, d);
        if (p->desc_open) draw_desc_popup(a, t, p);
        return;
    }
    if (d->item.type == PF_ITEM_ALBUM) {
        detail_draw_album(a, t, p, d);
        if (p->desc_open) draw_desc_popup(a, t, p);
        return;
    }
    if (d->item.type == PF_ITEM_SERIES) {
        detail_draw_series(a, t, p, d);
        if (p->desc_open) draw_desc_popup(a, t, p);
        if (p->resume_prompt) draw_resume_popup(a, t, p);
        return;
    }
    if (d->item.type == PF_ITEM_SEASON) {
        detail_draw_season(a, t, p, d);
        if (p->desc_open) draw_desc_popup(a, t, p);
        if (p->resume_prompt) draw_resume_popup(a, t, p);
        return;
    }

    {
        int slot = app_poster_slot(a, &d->item, (int)a->frame_no);
        ui_poster(t, slot, 14, 42, 92, 138, d->item.name, 0, d->item.played,
                  d->item.favorite, 0);
    }

    {
        int title_scale = text_width(d->item.name, 2) <= 340 ? 2 : 1;
        int ty = title_scale == 2 ? 38 : 44;
        text_draw_max(116, ty, d->item.name, title_scale, t->text, 350);
    }
    {
        char sub[160];
        item_subtitle(&d->item, sub, sizeof(sub));
        if (sub[0]) text_draw_max(116, 68, sub, 1, t->text_dim, 350);
        item_meta_line(&d->item, buf, sizeof(buf));
        if (buf[0]) text_draw_max(116, 86, buf, 1, t->text_dim, 350);
        if (d->item.position_ticks > 0) {
            item_progress_label(&d->item, buf, sizeof(buf));
            text_draw_max(116, 104, buf, 1, t->accent, 350);
        }
    }
    {
        int oy = d->item.position_ticks > 0 ? 122 : 106;
        int lines = 2;
        if (p->desc_focus) {
            int n = text_wrap_count(350, 1, d->item.overview);
            draw_desc_marker(t, 116, oy, 350, n > lines ? lines : n);
        }
        text_draw_wrapped(116, oy, 350, 1, t->text, d->item.overview, lines);
    }

    nacts = detail_actions(a, p, d, acts);
    if (p->detail_focus >= nacts) p->detail_focus = nacts - 1;
    if (p->detail_focus < 0) p->detail_focus = 0;
    focus = p->detail_focus;

    {
    int row1_h = a->cfg.ui_size >= 2 ? 20 : (a->cfg.ui_size == 1 ? 23 : 26);
    int row2_h = a->cfg.ui_size >= 2 ? 18 : (a->cfg.ui_size == 1 ? 20 : 22);
    int row2_y = 176 + row1_h + 4;
    int can_start = detail_can_start_over(a, d);
    for (i = 0; i < nacts; i++) {
        int act = acts[i];
        int f = i == focus && !p->desc_focus;
        if (act == DA_PLAY) {
            ui_action(t, 116, 176, can_start ? 72 : 150, row1_h,
                      d->item.position_ticks > 0 ? "Resume" : "Play", f, 1, 0,
                      t->accent);
        } else if (act == DA_START) {
            ui_action(t, 192, 176, 80, row1_h, "Start over", f, 1, 0, t->accent);
        } else if (act == DA_WATCHED) {
            char label[40];
            snprintf(label, sizeof(label), "%s Watched", d->item.played ? "\xE2\x9C\x93" : "");
            ui_action(t, can_start ? 276 : 274, 176, 92, row1_h, label, f, 1,
                      d->item.played, t->good);
        } else if (act == DA_FAV) {
            char label[40];
            snprintf(label, sizeof(label), "\xE2\x98\x85 Favourite");
            ui_action(t, 372, 176, 96, row1_h, label, f, 1, d->item.favorite,
                      t->warn);
        } else if (act == DA_AUDIO) {
            char label[96], val[48];
            detail_track_label(d, 0, p->audio_index, val, sizeof(val));
            snprintf(label, sizeof(label), "Audio  %s", val);
            ui_action(t, 116, row2_y, 150, row2_h, label, f, 1, 0, t->panel_hi);
        } else if (act == DA_SUB) {
            char label[96], val[48];
            detail_track_label(d, 1, p->sub_index, val, sizeof(val));
            snprintf(label, sizeof(label), "Subtitles  %s", val);
            ui_action(t, 274, row2_y, 194, row2_h, label, f, 1,
                      p->sub_index >= 0, t->panel_hi);
        }
    }
    if (p->sub_index >= 0) {
        text_draw(274, row2_y + row2_h + 4,
                  a->cfg.sub_render == PF_SUB_RENDER_LOCAL
                      ? "Subtitles render locally during playback"
                      : "Text subs are burned in during playback",
                  1, t->text_faint);
    }
    }
    if (p->desc_focus)
        ui_footer(t, UI_BTN_CROSS " Expand  " UI_BTN_CIRCLE " Back");
    else
        ui_footer(t, UI_BTN_CROSS " Select  " UI_BTN_L " " UI_BTN_R " Track  " UI_BTN_SQUARE " Watched  " UI_BTN_TRIANGLE " Fav  " UI_BTN_CIRCLE " Back");
    if (p->menu) draw_track_menu(a, t, p);
    if (p->desc_open) draw_desc_popup(a, t, p);
    if (p->resume_prompt) draw_resume_popup(a, t, p);
}

/* Watched/Favourite act on what is focused: an episode in the season list, a
 * season in the show's row, or the page's own item.  The Watched button still
 * marks the whole show/season. */
static const Item *detail_focus_item(const App *a, const Page *p)
{
    if (p->detail_zone == 1) {
        if (a->detail.item.type == PF_ITEM_SERIES && p->season_focus >= 0 &&
            p->season_focus < a->season_count)
            return &a->seasons[p->season_focus];
        if (a->detail.item.type == PF_ITEM_SEASON && p->episode_focus >= 0 &&
            p->episode_focus < a->episode_count)
            return &a->episodes[p->episode_focus];
    }
    return &a->detail.item;
}

/* Description selected: Cross expands it, Down returns to the buttons. */
static int desc_input(Page *p, PfKey key)
{
    if (key == PFK_CROSS) {
        p->desc_open = 1;
        p->desc_scroll = 0;
        p->desc_at = port_now_ms();
        return 1;
    }
    if (key == PFK_DOWN) {
        p->desc_focus = 0;
        return 1;
    }
    if (key == PFK_LEFT || key == PFK_RIGHT || key == PFK_UP) return 1;
    return 0;
}

static void music_play_tracks(App *a, int start, int shuffle)
{
    if (a->music_track_count <= 0) {
        app_toast(a, "No tracks to play", 1);
        return;
    }
    if (shuffle) a->music_shuffle = 1;
    app_music_play_list(a, a->music_tracks, a->music_track_count, start);
}

static void music_activate(App *a, Page *p, int act, int start)
{
    ItemDetail *d = &a->detail;
    switch (act) {
    case DA_PLAY:
        music_play_tracks(a, start, 0);
        break;
    case DA_SHUFFLE:
        music_play_tracks(a, 0, 1);
        break;
    case DA_MIX:
        app_music_instant_mix(a, &d->item, 0);
        break;
    case DA_FAV:
        app_mark(a, &d->item, 1, !d->item.favorite);
        break;
    default:
        (void)p;
        break;
    }
}

static void artist_input(App *a, Page *p, PfKey key)
{
    ItemDetail *d = &a->detail;
    int acts[DA_MAX];
    int nacts = detail_actions(a, p, d, acts);
    if (p->detail_zone == 0) {
        if (key == PFK_DOWN) {
            p->detail_zone = 1;
            return;
        }
        if (key == PFK_UP) {
            if (d->item.overview[0]) p->desc_focus = 1;
            return;
        }
        if (key == PFK_LEFT || key == PFK_RIGHT || key == PFK_UP ||
            key == PFK_DOWN) {
            detail_move_focus(acts, nacts, &p->detail_focus, key);
            return;
        }
        if (key == PFK_CROSS) {
            music_activate(a, p, acts[p->detail_focus], 0);
            return;
        }
        return;
    }
    if (p->detail_zone == 1) {
        int cols = (PORT_SCREEN_W - UI_MARGIN * 2) / 66;
        if (cols < 1) cols = 1;
        if (key == PFK_UP) { p->detail_zone = 0; return; }
        if (key == PFK_DOWN) { p->detail_zone = 2; return; }
        if (key == PFK_LEFT && p->season_focus > 0) p->season_focus--;
        if (key == PFK_RIGHT && p->season_focus + 1 < a->music_album_count)
            p->season_focus++;
        if (p->season_focus < p->season_scroll) p->season_scroll = p->season_focus;
        if (p->season_focus >= p->season_scroll + cols)
            p->season_scroll = p->season_focus - cols + 1;
        if (key == PFK_CROSS && p->season_focus < a->music_album_count)
            app_open_detail(a, &a->music_albums[p->season_focus]);
        if (key == PFK_SQUARE && p->season_focus < a->music_album_count)
            app_mark(a, &a->music_albums[p->season_focus], 0,
                     !a->music_albums[p->season_focus].played);
        if (key == PFK_TRIANGLE && p->season_focus < a->music_album_count)
            app_mark(a, &a->music_albums[p->season_focus], 1,
                     !a->music_albums[p->season_focus].favorite);
        return;
    }
    /* Track list. */
    if (key == PFK_UP) {
        if (p->episode_focus > 0) p->episode_focus--;
        else p->detail_zone = 1;
        return;
    }
    if (key == PFK_DOWN) {
        if (p->episode_focus + 1 < a->music_track_count) p->episode_focus++;
        return;
    }
    if (key == PFK_CROSS && p->episode_focus < a->music_track_count) {
        music_play_tracks(a, p->episode_focus, 0);
        return;
    }
    if (key == PFK_SQUARE && p->episode_focus < a->music_track_count)
        app_mark(a, &a->music_tracks[p->episode_focus], 0,
                 !a->music_tracks[p->episode_focus].played);
    if (key == PFK_TRIANGLE && p->episode_focus < a->music_track_count)
        app_mark(a, &a->music_tracks[p->episode_focus], 1,
                 !a->music_tracks[p->episode_focus].favorite);
}

static void album_input(App *a, Page *p, PfKey key)
{
    ItemDetail *d = &a->detail;
    int acts[DA_MAX];
    int nacts = detail_actions(a, p, d, acts);
    if (p->detail_zone == 0) {
        if (key == PFK_DOWN) {
            p->detail_zone = 1;
            return;
        }
        if (key == PFK_UP) {
            if (d->item.overview[0]) p->desc_focus = 1;
            return;
        }
        if (key == PFK_LEFT || key == PFK_RIGHT || key == PFK_UP ||
            key == PFK_DOWN) {
            detail_move_focus(acts, nacts, &p->detail_focus, key);
            return;
        }
        if (key == PFK_CROSS) {
            music_activate(a, p, acts[p->detail_focus], 0);
            return;
        }
        return;
    }
    if (key == PFK_UP) {
        if (p->episode_focus > 0) p->episode_focus--;
        else p->detail_zone = 0;
        return;
    }
    if (key == PFK_DOWN) {
        if (p->episode_focus + 1 < a->music_track_count) p->episode_focus++;
        return;
    }
    if (key == PFK_CROSS && p->episode_focus < a->music_track_count) {
        music_play_tracks(a, p->episode_focus, 0);
        return;
    }
    if (key == PFK_SQUARE && p->episode_focus < a->music_track_count)
        app_mark(a, &a->music_tracks[p->episode_focus], 0,
                 !a->music_tracks[p->episode_focus].played);
    if (key == PFK_TRIANGLE && p->episode_focus < a->music_track_count)
        app_mark(a, &a->music_tracks[p->episode_focus], 1,
                 !a->music_tracks[p->episode_focus].favorite);
}

void page_detail_input(App *a, PfKey key)
{
    Page *p = app_page(a);
    ItemDetail *d = &a->detail;
    int acts[DA_MAX];
    int nacts;
    if (!p) return;
    if (p->resume_prompt) {
        if (key == PFK_UP || key == PFK_DOWN || key == PFK_LEFT ||
            key == PFK_RIGHT)
            p->resume_focus = p->resume_focus ? 0 : 1;
        else if (key == PFK_CIRCLE)
            p->resume_prompt = 0;
        else if (key == PFK_CROSS)
            detail_open_play(a, p, p->resume_focus == 1);
        return;
    }
    if (p->desc_open) {
        if (key == PFK_UP) {
            if (p->desc_scroll > 0) p->desc_scroll--;
        } else if (key == PFK_DOWN) {
            p->desc_scroll++;
        } else if (key == PFK_CROSS) {
            p->desc_open = 0;
        }
        return;
    }
    if (p->menu) {
        int count = track_menu_count(d, p->menu);
        if (key == PFK_UP) {
            if (p->menu_focus > 0) p->menu_focus--;
        } else if (key == PFK_DOWN) {
            if (p->menu_focus + 1 < count) p->menu_focus++;
        } else if (key == PFK_CROSS) {
            int track = track_menu_index(d, p->menu, p->menu_focus);
            if (p->menu == 1) p->audio_index = track;
            else p->sub_index = track;
            track_persist(a, p);
            p->menu = 0;
        } else if (key == PFK_CIRCLE) {
            p->menu = 0;
        }
        return;
    }
    if (p->load == ERROR) {
        if (key == PFK_CROSS) { p->load = LOAD_IDLE; app_load_detail(a); }
        return;
    }
    if (!d->item.id[0]) return;
    if (key == PFK_R && a->music_theme_state == LOADED &&
        a->music_theme.id[0]) {
        app_music_play_theme(a);
        return;
    }
    if (d->item.type == PF_ITEM_ARTIST) {
        if (p->desc_focus) {
            if (desc_input(p, key)) return;
        }
        artist_input(a, p, key);
        return;
    }
    if (d->item.type == PF_ITEM_ALBUM) {
        if (p->desc_focus) {
            if (desc_input(p, key)) return;
        }
        album_input(a, p, key);
        return;
    }
    if (d->item.type == PF_ITEM_SEASON) {
        int list = a->episode_count > 0 && a->episode_state == LOADED;
        if (p->desc_focus) {
            if (desc_input(p, key)) return;
        } else if (key == PFK_UP && p->detail_zone == 0 && d->item.overview[0]) {
            p->desc_focus = 1;
            return;
        }
        if (key == PFK_DOWN && p->detail_zone == 0 && list) {
            p->detail_zone = 1;
            return;
        }
        if (p->detail_zone == 1) {
            if (key == PFK_UP) {
                if (p->episode_focus > 0) {
                    p->episode_focus--;
                    return;
                }
                p->detail_zone = 0;
                return;
            }
            if (key == PFK_DOWN) {
                if (p->episode_focus + 1 < a->episode_count) p->episode_focus++;
                return;
            }
            if (key == PFK_CROSS) {
                app_open_detail(a, &a->episodes[p->episode_focus]);
                return;
            }
            if (key != PFK_SQUARE && key != PFK_TRIANGLE) return;
        }
    }
    if (d->item.type == PF_ITEM_SERIES) {
        int rows = a->season_count > 0 && a->season_state == LOADED;
        if (p->desc_focus) {
            if (desc_input(p, key)) return;
        } else if (key == PFK_UP && p->detail_zone == 0 && d->item.overview[0]) {
            p->desc_focus = 1;
            return;
        }
        if (key == PFK_DOWN && p->detail_zone == 0 && rows) {
            p->detail_zone = 1;
            return;
        }
        if (key == PFK_UP && p->detail_zone == 1) {
            p->detail_zone = 0;
            return;
        }
        if (p->detail_zone == 1) {
            if (key == PFK_LEFT) {
                if (p->season_focus > 0) p->season_focus--;
                return;
            }
            if (key == PFK_RIGHT) {
                if (p->season_focus + 1 < a->season_count) p->season_focus++;
                return;
            }
            if (key == PFK_CROSS) {
                app_open_detail(a, &a->seasons[p->season_focus]);
                return;
            }
            if (key != PFK_SQUARE && key != PFK_TRIANGLE) return;
        }
    }
    nacts = detail_actions(a, p, d, acts);
    if (p->detail_focus >= nacts) p->detail_focus = nacts - 1;
    if (p->detail_focus < 0) p->detail_focus = 0;

    if (p->desc_focus) {
        if (desc_input(p, key)) return;
    } else if (key == PFK_UP && d->item.overview[0]) {
        int col, row;
        action_grid(acts[p->detail_focus], &col, &row);
        if (row == 0) {
            p->desc_focus = 1;
            return;
        }
    }
    if (key == PFK_UP || key == PFK_DOWN || key == PFK_LEFT ||
        key == PFK_RIGHT) {
        detail_move_focus(acts, nacts, &p->detail_focus, key);
        return;
    }
    if (key == PFK_L || key == PFK_R) {
        int act = acts[p->detail_focus];
        int dir = key == PFK_R ? 1 : -1;
        if (act == DA_AUDIO) {
            detail_cycle_audio(d, &p->audio_index, dir);
            track_persist(a, p);
        } else if (act == DA_SUB) {
            detail_cycle_sub(d, &p->sub_index, dir);
            track_persist(a, p);
        }
        return;
    }
    if (key == PFK_SQUARE) {
        const Item *it = detail_focus_item(a, p);
        app_mark(a, it, 0, !it->played);
        return;
    }
    if (key == PFK_TRIANGLE) {
        const Item *it = detail_focus_item(a, p);
        app_mark(a, it, 1, !it->favorite);
        return;
    }
    if (key != PFK_CROSS) return;
    switch (acts[p->detail_focus]) {
    case DA_PLAY: {
        long long pos = detail_play_position(a, d);
        if (pos > 0) {
            p->resume_prompt = 1;
            p->resume_focus = 0;
            p->resume_ticks = pos;
        } else {
            detail_open_play(a, p, 0);
        }
        break;
    }
    case DA_START:
        if (d->item.type == PF_ITEM_SERIES || d->item.type == PF_ITEM_SEASON)
            app_open_player_from_start(a, &a->play_next);
        else
            app_open_player_from_start(a, &d->item);
        break;
    case DA_AUDIO:
        p->menu = 1;
        p->menu_at = port_now_ms();
        p->menu_focus = track_menu_pos(d, 1, p->audio_index);
        break;
    case DA_SUB:
        p->menu = 2;
        p->menu_at = port_now_ms();
        p->menu_focus = track_menu_pos(d, 2, p->sub_index);
        break;
    case DA_WATCHED:
        app_mark(a, &d->item, 0, !d->item.played);
        break;
    case DA_FAV:
        app_mark(a, &d->item, 1, !d->item.favorite);
        break;
    default:
        break;
    }
}
