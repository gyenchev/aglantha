/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Full-screen now playing: transport, queue editing, lyrics and repeat/shuffle.
 * The queue itself lives in App so this page can be closed without stopping
 * the music. */
#include "page/page.h"
#include "view/buttons.h"
#include "view/font.h"
#include "view/widget.h"
#include "port/port.h"

static int now_chapter_current(const App *a)
{
    int i, cur = -1;
    for (i = 0; i < a->music_chapter_count; i++) {
        if (a->music_chapters[i].start_ticks <= a->music_pos_ticks) cur = i;
        else break;
    }
    return cur;
}

static int now_lyric_current(const App *a)
{
    int i, cur = -1;
    if (!a->lyrics.timed) return -1;
    for (i = 0; i < a->lyrics.count; i++) {
        if (a->lyrics.lines[i].start_ticks <= a->music_pos_ticks) cur = i;
        else break;
    }
    return cur;
}

static void now_draw_lyrics(App *a, const Theme *t, Page *p)
{
    int x = 20, y = 42, w = PORT_SCREEN_W - 40, h = PORT_SCREEN_H - 76;
    int lh = text_line_height(1);
    int rows = (h - 24) / lh;
    int total = a->lyrics.count;
    int first = 0, i;
    int cur = now_lyric_current(a);

    ui_shadow(x, y, w, h);
    ui_panel(t, x, y, w, h, t->panel, t->accent);
    text_draw(x + 10, y + 6, a->lyrics.timed ? "Lyrics (timed)" : "Lyrics",
              1, t->accent);
    if (a->music_lyrics_state == LOADING) {
        text_draw(x + 10, y + 28, "Loading lyrics...", 1, t->text_faint);
        return;
    }
    if (total <= 0) {
        text_draw(x + 10, y + 28, "No lyrics for this track", 1, t->text_faint);
        return;
    }
    if (a->lyrics.timed && cur >= 0) {
        first = cur - rows / 2;
        if (first > total - rows) first = total - rows;
    } else {
        first = p->lyrics_scroll;
    }
    if (first < 0) first = 0;
    for (i = 0; i < rows && first + i < total; i++) {
        int idx = first + i;
        uint16_t color = t->text_dim;
        if (a->lyrics.timed && idx == cur) color = t->accent;
        text_draw_max(x + 12, y + 26 + i * lh, a->lyrics.lines[idx].text, 1,
                      color, w - 24);
    }
    text_draw(x + 10, y + h - lh - 4,
              a->lyrics.timed ? UI_BTN_CIRCLE " Close"
                              : UI_BTN_UP " " UI_BTN_DOWN " Scroll   "
                                UI_BTN_CIRCLE " Close",
              1, t->text_faint);
}

static void now_draw_queue(App *a, const Theme *t, Page *p)
{
    int x = 40, y = 40, w = PORT_SCREEN_W - 80, h = PORT_SCREEN_H - 72;
    int rows = (h - 40) / 22;
    int first = p->music_scroll;
    int i;
    if (first > a->music_queue_count - rows) first = a->music_queue_count - rows;
    if (first < 0) first = 0;
    ui_shadow(x, y, w, h);
    ui_panel(t, x, y, w, h, t->panel, t->accent);
    text_draw(x + 10, y + 6, "Queue", 1, t->accent);
    for (i = 0; i < rows && first + i < a->music_queue_count; i++) {
        int idx = first + i;
        const Item *it = &a->music_queue[idx];
        int ry = y + 26 + i * 22;
        if (idx == p->music_focus) {
            ui_gradient_round(x + 5, ry, w - 10, 20, 3,
                              ui_mix(t->accent, 0xFFFF, 1, 8), t->accent);
        }
        text_draw_max(x + 10, ry + 2, it->name, 1,
                      idx == p->music_focus ? t->on_accent :
                      idx == a->music_queue_index ? t->accent : t->text,
                      w - 110);
        if (it->artist_name[0])
            text_draw_max(x + w - 100, ry + 2, it->artist_name, 1,
                          idx == p->music_focus ? t->on_accent : t->text_dim,
                          84);
    }
    text_draw(x + 10, y + h - 18,
              UI_BTN_CROSS " Play  " UI_BTN_SQUARE " Remove  "
              UI_BTN_LEFT " " UI_BTN_RIGHT " Move  " UI_BTN_CIRCLE " Close",
              1, t->text_faint);
}

void page_now_playing_enter(App *a)
{
    Page *p = app_page(a);
    if (p) {
        p->music_focus = a->music_queue_index;
        p->music_scroll = 0;
        p->menu = 0;
        p->lyrics_open = 0;
    }
    if (a->music_lyrics_state == 0) app_music_load_lyrics(a);
}

void page_now_playing_draw(App *a)
{
    const Theme *t = app_theme(a);
    Page *p = app_page(a);
    const Item *it = app_music_current(a);
    char line[192], time[32], total[32];
    int pct = 0;
    int pos_ms = 0;

    ui_header(t, "Now playing", a->music_shuffle ? "Shuffle" :
              (a->music_repeat == MUSIC_REPEAT_ONE ? "Repeat one" :
               a->music_repeat == MUSIC_REPEAT_ALL ? "Repeat all" : ""));
    if (!it) {
        ui_empty(t, UI_MARGIN, UI_BODY_Y, PORT_SCREEN_W - 20, UI_BODY_H,
                 "Nothing is playing", "Pick a track from a music library.");
        ui_footer2(t, "", UI_BTN_CIRCLE " Back");
        return;
    }
    if (p->lyrics_open) {
        now_draw_lyrics(a, t, p);
        return;
    }
    if (p->menu == 3) {
        now_draw_queue(a, t, p);
        return;
    }

    ui_poster(t, app_poster_slot(a, it, (int)a->frame_no), 20, 40, 104, 156,
              it->name, 0, it->played, it->favorite, 0);
    text_draw_max(140, 42, it->name, 2, t->text, 320);
    if (it->artist_name[0])
        text_draw_max(140, 68, it->artist_name, 1, t->text_dim, 320);
    if (it->album_name[0]) {
        snprintf(line, sizeof(line), "%s%s%s", it->album_name,
                 it->year > 0 ? "  ·  " : "", it->year > 0 ? "" : "");
        if (it->year > 0) snprintf(line, sizeof(line), "%s  ·  %d", it->album_name, it->year);
        text_draw_max(140, 84, line, 1, t->text_dim, 320);
    }
    if (it->runtime_ticks > 0)
        pct = (int)(a->music_pos_ticks * 100 / it->runtime_ticks);
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    pos_ms = (int)((a->music_pos_ticks - a->music_base_ticks) / 10000);
    if (pos_ms < 0) pos_ms = 0;
    pf_format_ticks(time, sizeof(time), a->music_pos_ticks);
    pf_format_ticks(total, sizeof(total), it->runtime_ticks);
    snprintf(line, sizeof(line), "%s / %s", time, total);
    text_draw(140, 108, line, 1, t->accent);
    ui_progress(t, 140, 126, 300, 4, pct);

    snprintf(line, sizeof(line), "%s  ·  %s%s",
             a->music_audio_state == 1 ? "Buffering" :
             a->music_paused ? "Paused" : "Playing",
             a->music_shuffle ? "Shuffle on" : "Shuffle off",
             a->music_repeat == MUSIC_REPEAT_ONE ? "  ·  Repeat one" :
             a->music_repeat == MUSIC_REPEAT_ALL ? "  ·  Repeat all" : "");
    text_draw_max(140, 140, line, 1, t->text_dim, 320);
    {
        int lyric_y = 158;
        if (a->music_chapter_count > 0) {
            int ch = now_chapter_current(a);
            if (ch >= 0)
                snprintf(line, sizeof(line), "Chapter %d: %s", ch + 1,
                         a->music_chapters[ch].name);
            else
                snprintf(line, sizeof(line), "Chapter 1: %s",
                         a->music_chapters[0].name);
            text_draw_max(140, 156, line, 1, t->warn, 320);
            lyric_y = 172;
        }
        if (a->music_lyrics_state == LOADED && a->lyrics.count > 0) {
            int cur = now_lyric_current(a);
            if (cur >= 0)
                text_draw_max(140, lyric_y, a->lyrics.lines[cur].text, 1,
                              t->accent, 320);
            else
                text_draw_max(140, lyric_y, a->lyrics.lines[0].text, 1,
                              t->text_dim, 320);
        }
    }

    /* Transport row, focused-looking because the whole page is one control. */
    ui_action(t, 140, 188, 64, 24, UI_BTN_L " Prev", 0, 1, 0, t->panel_hi);
    ui_action(t, 208, 188, 76, 24, a->music_paused ? "Play" : "Pause", 1, 1,
              a->music_paused, t->accent);
    ui_action(t, 288, 188, 64, 24, "Next " UI_BTN_R, 0, 1, 0, t->panel_hi);
    ui_action(t, 356, 188, 84, 24, a->music_shuffle ? "Shuffle on" : "Shuffle",
              0, 1, a->music_shuffle, t->accent);

    ui_footer(t, UI_BTN_CROSS " Pause  " UI_BTN_LEFT " " UI_BTN_RIGHT
              " Seek  " UI_BTN_UP " Lyrics  " UI_BTN_DOWN " Queue  "
              UI_BTN_CIRCLE " Back");
}

void page_now_playing_input(App *a, PfKey key)
{
    Page *p = app_page(a);
    if (!p) return;
    if (p->lyrics_open) {
        if (key == PFK_UP && !a->lyrics.timed) p->lyrics_scroll--;
        else if (key == PFK_DOWN && !a->lyrics.timed) p->lyrics_scroll++;
        return;
    }
    if (p->menu == 3) {
        int rows = (PORT_SCREEN_H - 72 - 40) / 22;
        switch (key) {
        case PFK_UP:
            if (p->music_focus > 0) p->music_focus--;
            break;
        case PFK_DOWN:
            if (p->music_focus + 1 < a->music_queue_count) p->music_focus++;
            break;
        case PFK_LEFT:
            app_music_move_queue(a, p->music_focus, -1);
            if (p->music_focus > 0) p->music_focus--;
            break;
        case PFK_RIGHT:
            app_music_move_queue(a, p->music_focus, 1);
            if (p->music_focus + 1 < a->music_queue_count) p->music_focus++;
            break;
        case PFK_CROSS:
            if (p->music_focus >= 0 && p->music_focus < a->music_queue_count)
                app_music_play_item(a, &a->music_queue[p->music_focus]);
            break;
        case PFK_SQUARE:
            app_music_remove_queue(a, p->music_focus);
            if (p->music_focus >= a->music_queue_count)
                p->music_focus = a->music_queue_count - 1;
            if (p->music_focus < 0) p->music_focus = 0;
            break;
        default:
            break;
        }
        if (p->music_focus < p->music_scroll) p->music_scroll = p->music_focus;
        if (p->music_focus >= p->music_scroll + rows)
            p->music_scroll = p->music_focus - rows + 1;
        return;
    }
    switch (key) {
    case PFK_CROSS:
        app_music_toggle(a);
        break;
    case PFK_LEFT:
        app_music_seek(a, -10LL * 10000000);
        break;
    case PFK_RIGHT:
        app_music_seek(a, 10LL * 10000000);
        break;
    case PFK_L:
        if (a->music_chapter_count > 0) {
            int ch = now_chapter_current(a);
            if (ch > 0)
                app_music_seek(a, a->music_chapters[ch - 1].start_ticks -
                                  a->music_pos_ticks);
            else
                app_music_seek(a, -a->music_pos_ticks);
        } else {
            app_music_prev(a);
        }
        break;
    case PFK_R:
        if (a->music_chapter_count > 0) {
            int ch = now_chapter_current(a) + 1;
            if (ch >= a->music_chapter_count) ch = a->music_chapter_count - 1;
            app_music_seek(a, a->music_chapters[ch].start_ticks -
                              a->music_pos_ticks);
        } else {
            app_music_next(a, 1);
        }
        break;
    case PFK_SQUARE:
        app_music_toggle_shuffle(a);
        break;
    case PFK_TRIANGLE:
        app_music_cycle_repeat(a);
        break;
    case PFK_UP:
        p->lyrics_open = 1;
        p->lyrics_scroll = 0;
        break;
    case PFK_DOWN:
        p->menu = 3;
        p->music_focus = a->music_queue_index;
        break;
    default:
        break;
    }
}
