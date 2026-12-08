/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "page/page.h"
#include "view/metrics.h"
#include "view/list.h"
#include "view/widget.h"
#include "view/buttons.h"
#include "view/font.h"
#include "port/port.h"

#define LIB_ANIM_MS 120

static int lib_is_list(const App *a) { return a->cfg.library_view != 0; }

static int lib_is_music(const Page *p)
{
    return p && (p->collection == PF_COLL_MUSIC ||
                 p->collection == PF_COLL_BOOKS ||
                 p->collection == PF_COLL_PODCASTS);
}

static int lib_playlist_detail(const Page *p)
{
    return p && p->playlist_id[0];
}

static const char *music_tab_name(int tab)
{
    switch (tab) {
    case MUSIC_TAB_ARTISTS: return "Artists";
    case MUSIC_TAB_ALBUMS: return "Albums";
    case MUSIC_TAB_TRACKS: return "Tracks";
    default: return "Playlists";
    }
}

static int lib_top(const App *a)
{
    const Page *p = a && a->depth > 0 ? &a->pages[a->depth - 1] : NULL;
    if (lib_is_music(p) && !lib_playlist_detail(p))
        return (lib_is_list(a) ? 44 : 48);
    if (lib_is_list(a)) return 34;
    if (a->cfg.library_titles)
        return a->cfg.ui_size >= 2 ? 32 : 34;
    return a->cfg.ui_size == 1 ? 38 : 34;
}

static int lib_cols(const App *a)
{
    if (lib_is_list(a)) return 1;
    if (a->cfg.ui_size >= 2) return a->cfg.library_titles ? 8 : 9;
    return a->cfg.ui_size == 1 ? 8 : 6;
}

static int lib_rows(const App *a)
{
    if (lib_is_list(a)) {
        const UiMetrics *m = ui_metrics();
        int avail = m->body_y + m->body_h - lib_top(a);
        int rows = avail / m->list_row_h;
        return rows > 0 ? rows : 1;
    }
    return a->cfg.ui_size >= 2 ? 3 : 2;
}

static int lib_card_w(const App *a)
{
    if (lib_is_list(a)) return PORT_SCREEN_W - 24;
    if (a->cfg.library_titles) {
        if (a->cfg.ui_size >= 2) return 50;
        return a->cfg.ui_size == 1 ? 52 : 68;
    }
    return ui_metrics()->poster_w;
}

static int lib_card_h(const App *a)
{
    if (lib_is_list(a)) return ui_metrics()->list_row_h;
    if (a->cfg.library_titles) {
        if (a->cfg.ui_size >= 2) return 56;
        return a->cfg.ui_size == 1 ? 78 : 84;
    }
    return ui_metrics()->poster_h;
}

static int lib_gap_x(const App *a)
{
    if (lib_is_list(a)) return 0;
    if (a->cfg.library_titles) return 6;
    if (a->cfg.ui_size >= 2) return 5;
    return a->cfg.ui_size == 1 ? 6 : 9;
}

static int lib_gap_y(const App *a)
{
    if (lib_is_list(a)) return 0;
    if (a->cfg.library_titles) {
        if (a->cfg.ui_size >= 2) return text_line_height(1) + 3;
        if (a->cfg.ui_size == 1) return text_line_height(1) + 4;
        return text_line_height(1) + 2;
    }
    if (a->cfg.ui_size >= 2) return 4;
    return a->cfg.ui_size == 1 ? 7 : 8;
}

static int lib_left(const App *a)
{
    if (lib_is_list(a)) return 12;
    if (a->cfg.library_titles) return 13;
    return a->cfg.ui_size == 1 ? 12 : 13;
}

int page_library_page_size(const App *a)
{
    return lib_cols(a) * lib_rows(a);
}

static int library_total(const App *a, const Page *p)
{
    int total = p->total > 0 ? p->total : a->list.total;
    if (total <= 0 && a->list.count > 0)
        total = p->start + a->list.count;
    return total;
}

static void library_range(const App *a, const Page *p, char *buf, size_t cap)
{
    int total = library_total(a, p);
    int first = p->scroll + 1;
    int last = p->scroll + page_library_page_size(a);
    if (p->load == LOADING && a->list.count == 0) {
        snprintf(buf, cap, "Loading...");
        return;
    }
    if (last > total) last = total;
    if (first > last) first = last;
    snprintf(buf, cap, "%d-%d of %d", first, last, total);
}

static void library_reset(App *a, Page *p)
{
    p->start = 0;
    p->scroll = 0;
    p->focus = 0;
    p->title_at = port_now_ms();
    p->scroll_dir = 0;
    p->anim_from = 0;
    p->anim_offset = 0;
    p->focus_from = 0;
    p->focus_at = 0;
    p->view = a->cfg.library_view;
    p->fetch_keep = 0;
    p->load = LOAD_IDLE;
    app_load_list(a);
}

/* Keeps the focused item inside the visible rows, aligning the viewport to a
 * row so a one-row move produces a one-row slide. */
static void library_ensure_visible(const App *a, Page *p)
{
    UiList l;
    l.focus = p->focus;
    l.scroll = p->scroll;
    l.total = library_total(a, p);
    l.visible = page_library_page_size(a);
    l.cols = lib_cols(a);
    ui_list_ensure(&l);
    p->focus = l.focus;
    p->scroll = l.scroll;
}

static void library_anim_step(Page *p)
{
    uint32_t now;
    int elapsed;
    if (!p->anim_from) return;
    now = port_now_ms();
    elapsed = (int)(now - p->anim_at);
    if (elapsed <= 0) {
        p->anim_offset = p->anim_from;
        return;
    }
    if (elapsed >= LIB_ANIM_MS) {
        p->anim_from = 0;
        p->anim_offset = 0;
        return;
    }
    p->anim_offset = p->anim_from - p->anim_from * elapsed / LIB_ANIM_MS;
}

static int lib_can_animate(const App *a)
{
    if (lib_is_list(a)) return 1;
    /* The slide needs one extra row of poster textures.  Extra small uses
     * almost every texture slot already, so it snaps a row instead. */
    return page_library_page_size(a) + lib_cols(a) <= NW_POSTER_SLOTS;
}

static void library_anim_start(const App *a, Page *p, int dir)
{
    int step = lib_is_list(a) ? ui_metrics()->list_row_h
                              : lib_card_h(a) + lib_gap_y(a);
    int base;
    if (step <= 0 || !lib_can_animate(a)) return;
    /* Accumulate with the slide already in progress so a held d-pad keeps
     * moving instead of restarting from a full row on every repeat. */
    base = p->anim_from ? p->anim_offset : 0;
    p->anim_from = base + (dir > 0 ? step : -step);
    if (p->anim_from > step) p->anim_from = step;
    if (p->anim_from < -step) p->anim_from = -step;
    p->anim_offset = p->anim_from;
    p->anim_at = port_now_ms();
}

/* Loads more items before the viewport reaches the end of the current window,
 * choosing a slice that still covers everything on screen. */
static void library_prefetch(App *a, Page *p)
{
    int visible = page_library_page_size(a);
    int count = a->list.count;
    int total = library_total(a, p);
    int start = p->start;
    int next;

    if (p->load == LOADING || count <= 0 || total <= count) return;
    if (p->scroll_dir > 0 &&
        p->scroll + visible >= start + count - visible && start + count < total) {
        next = p->scroll - visible / 2;
        if (next <= start) next = p->scroll;
        if (next <= start) next = start + 1;
        if (next + count > total) next = PF_MAXV(start + 1, total - count);
        if (next > start) app_load_list_window(a, next);
    } else if (p->scroll_dir < 0 &&
               p->scroll <= start + visible * 2 && start > 0) {
        /* Keep one spare row below the viewport for the upward slide. */
        next = p->scroll - (count - visible) + lib_cols(a);
        if (next < 0) next = 0;
        if (next < start) app_load_list_window(a, next);
    }
}

static void library_move_rows(App *a, Page *p, int dir)
{
    int cols = lib_cols(a);
    int total = library_total(a, p);
    int old_scroll;
    int next;

    if (a->list.count <= 0) return;
    next = p->focus + dir * cols;
    if (next < 0 || (total > 0 && next >= total)) return;
    if (next < p->start || next >= p->start + a->list.count) {
        int visible = page_library_page_size(a);
        int start = next - visible / 2;
        if (start < 0) start = 0;
        if (p->load == LOADING) return;
        p->focus_from = p->focus;
        p->focus_at = 0;
        p->focus = next;
        p->title_at = port_now_ms();
        library_ensure_visible(a, p);
        app_load_list_window(a, start);
        return;
    }
    old_scroll = p->scroll;
    p->scroll_dir = dir;
    p->focus_from = p->focus;
    p->focus = next;
    p->title_at = port_now_ms();
    library_ensure_visible(a, p);
    p->focus_at = p->scroll == old_scroll ? port_now_ms() : 0;
    if (p->scroll != old_scroll)
        library_anim_start(a, p, p->scroll > old_scroll ? 1 : -1);
    library_prefetch(a, p);
}

static void library_jump(App *a, Page *p, int dir)
{
    int visible = page_library_page_size(a);
    int cols = lib_cols(a);
    int total = library_total(a, p);
    int target;

    if (total <= 0) return;
    target = p->scroll + dir * visible;
    if (target < 0) target = 0;
    if (target >= total) target = total - 1;
    target -= target % cols;
    if (target == p->scroll) return;
    p->focus_from = p->focus;
    p->focus_at = 0;
    p->focus = target;
    p->title_at = port_now_ms();
    p->scroll = target;
    p->scroll_dir = dir;
    p->anim_from = 0;
    p->anim_offset = 0;
    if (target < p->start || target >= p->start + a->list.count) {
        int next = target - visible / 2;
        if (next < 0) next = 0;
        if (p->load != LOADING) app_load_list_window(a, next);
    } else {
        library_prefetch(a, p);
    }
}

void page_library_search(App *a)
{
    Page *p = app_page(a);
    if (!a) return;
    if (p && (lib_playlist_detail(p) || p->music_tab == MUSIC_TAB_PLAYLISTS)) {
        app_begin_edit(a, APP_EDIT_PLAYLIST);
        return;
    }
    app_begin_edit(a, APP_EDIT_SEARCH);
}

void page_library_start(App *a)
{
    Page *p = app_page(a);
    if (!p) return;
    if (lib_playlist_detail(p)) {
        app_begin_edit(a, APP_EDIT_PLAYLIST_RENAME);
    } else if (p->music_tab == MUSIC_TAB_PLAYLISTS) {
        app_begin_edit(a, APP_EDIT_PLAYLIST);
    } else {
        app_open_search(a);
    }
}

static void library_music_set_tab(App *a, Page *p, int tab)
{
    p->music_tab = tab;
    if (tab == MUSIC_TAB_ARTISTS)
        pf_strlcpy(p->include, "MusicArtist", sizeof(p->include));
    else if (tab == MUSIC_TAB_ALBUMS)
        pf_strlcpy(p->include, "MusicAlbum", sizeof(p->include));
    else if (tab == MUSIC_TAB_TRACKS)
        pf_strlcpy(p->include, "Audio,AudioBook", sizeof(p->include));
    else
        pf_strlcpy(p->include, "Playlist", sizeof(p->include));
    library_reset(a, p);
}

void page_library_enter(App *a)
{
    Page *p = app_page(a);
    int changed;
    if (!p) return;
    changed = p->view != a->cfg.library_view;
    p->title_at = port_now_ms();
    p->menu = 0;
    if (changed || p->load == LOAD_IDLE) {
        library_reset(a, p);
    } else {
        p->focus_from = p->focus;
        p->focus_at = 0;
    }
}

void page_library_apply_sort(App *a)
{
    Page *p = app_page(a);
    if (!p || p->id != PAGE_LIBRARY) return;
    library_reset(a, p);
}

static void draw_menu(App *a, const Theme *t, Page *p)
{
    static const char *sort_names[PF_SORT_COUNT] = { "Name", "Date added", "Rating" };
    static const char *filter_names[PF_FILTER_COUNT] = { "All", "Unwatched", "Favourites" };
    const char **names = p->menu == 1 ? sort_names : filter_names;
    int count = p->menu == 1 ? PF_SORT_COUNT : PF_FILTER_COUNT;
    int rows = count + (p->menu == 2 ? 1 : 0);
    int w = 196, h = 26 + rows * 24 + 20;
    int x = PORT_SCREEN_W - w - 12;
    int y = ui_metrics()->body_y;
    int pct = ui_ease(ui_anim_pct(p->menu_at, 140));
    int i;
    y -= (100 - pct) * 8 / 100;
    ui_shadow(x, y, w, h);
    ui_panel(t, x, y, w, h, t->panel, t->accent);
    text_draw(x + 8, y + 4, p->menu == 1 ? "Sort by" : "Filter", 1, t->accent);
    for (i = 0; i < count; i++) {
        int ry = y + 24 + i * 24;
        int on = (p->menu == 1 ? a->cfg.sort_mode : a->cfg.filter_mode) == i;
        if (i == p->menu_focus) {
            ui_round_rect(x + 4, ry, w - 8, 22, 3, t->accent);
            text_draw(x + 12, ry + 2, names[i], 1, t->on_accent);
        } else {
            text_draw(x + 12, ry + 2, names[i], 1, t->text);
        }
        if (on) text_draw(x + w - 22, ry + 2, "\xE2\x9C\x93", 1,
                          i == p->menu_focus ? t->on_accent : t->good);
    }
    if (p->menu == 2) {
        int ry = y + 24 + count * 24;
        port_rect(x + 8, ry, w - 16, 1, t->panel_hi);
        if (p->menu_focus == count) {
            ui_round_rect(x + 4, ry + 2, w - 8, 22, 3, t->accent);
            text_draw(x + 12, ry + 4, "Search this library", 1, t->on_accent);
        } else {
            text_draw(x + 12, ry + 4, "Search this library", 1, t->text);
        }
    }
    text_draw(x + 8, y + h - 18, UI_BTN_CROSS " Apply  " UI_BTN_CIRCLE " Close", 1, t->text_faint);
}

static void list_column(int right_edge, int y, const char *s, uint16_t color)
{
    int w;
    if (!s || !s[0]) return;
    w = text_width(s, 1);
    if (right_edge - w < 0) return;
    text_draw(right_edge - w, y, s, 1, color);
}

static void library_draw_list_row(App *a, const Theme *t, Page *p, int idx,
                                  int y)
{
    const Item *it = &a->list.items[idx - p->start];
    int row_h = ui_metrics()->list_row_h;
    int x = lib_left(a);
    int line_h = text_line_height(1);
    int th = row_h - 4;
    int tw = th * 2 / 3;
    int tx = x + 6;
    int ty = y + 2;
    int text_y = y + (row_h - line_h) / 2;
    int name_x = tx + tw + 8;
    int name_max;
    int slot;
    int pct = it->position_ticks > 0 ? item_progress_pct(it) : 0;
    char sub[120];

    slot = app_poster_slot(a, it, (int)a->frame_no);
    if (slot >= 0) {
        ui_poster(t, slot, tx, ty, tw, th, it->name, 0, 0, 0, 0);
    } else {
        char letter[2] = { it->name[0], 0 };
        port_rect(tx, ty, tw, th, t->panel);
        if (letter[0])
            text_draw(tx + (tw - text_width(letter, 1)) / 2,
                      ty + (th - line_h) / 2, letter, 1, t->text_faint);
    }
    if (pct > 0) ui_progress(t, tx, ty + th - 2, tw, 2, pct);

    /* Fixed columns so year, certificate, runtime and score line up from row
     * to row.  Right edges, with the marks in their own slots beyond them.
     * The gaps follow the current UI scale so nothing touches. */
    {
        int score_r = 424;
        int time_r = score_r - text_width("0.0", 1) - 10;
        int rating_r = time_r - text_width("00h 00m", 1) - 10;
        int year_r = rating_r - text_width("TV-PG", 1) - 10;
        char year[8] = "";
        char rating[16] = "";
        char runtime[32] = "";
        char score[12] = "";
        if (it->year > 0) snprintf(year, sizeof(year), "%d", it->year);
        if (it->official_rating[0])
            pf_strlcpy(rating, it->official_rating, sizeof(rating));
        if (it->runtime_ticks > 0)
            pf_format_ticks(runtime, sizeof(runtime), it->runtime_ticks);
        if (it->community_rating > 0)
            snprintf(score, sizeof(score), "%d.%d", it->community_rating / 100,
                     (it->community_rating % 100) / 10);
        list_column(year_r, text_y, year, t->text_dim);
        list_column(rating_r, text_y, rating, t->text_dim);
        list_column(time_r, text_y, runtime, t->text_dim);
        list_column(score_r, text_y, score, t->text_dim);
        /* The year is right-aligned, so the title has to stop before its
         * left edge, not at its right edge. */
        name_max = year_r - text_width("0000", 1) - 8 - name_x;
    }
    if (it->favorite) text_draw(438, text_y, "\xE2\x98\x85", 1, t->warn);
    if (it->played) text_draw(452, text_y, "\xE2\x9C\x93", 1, t->good);

    item_subtitle(it, sub, sizeof(sub));
    if (name_max < 20) name_max = 20;
    {
        int nw = text_width(it->name, 1);
        int focused = idx == p->focus;
        if (focused && nw > name_max) {
            /* Scroll a long title back and forth under the selected row. */
            uint32_t now = port_now_ms();
            uint32_t since = p->title_at ? p->title_at : now;
            uint32_t elapsed = now - since;
            int span = nw - name_max + 24;
            int off = 0;
            if (elapsed > 700 && span > 0)
                off = (int)(((elapsed - 700) * 36 / 1000) % (uint32_t)span);
            ui_clip_push(name_x, y, name_max, row_h);
            text_draw(name_x - off, text_y, it->name, 1, t->accent);
            ui_clip_pop();
        } else {
            text_draw_max(name_x, text_y, it->name, 1,
                          focused ? t->accent : t->text, name_max);
        }
        if (sub[0] && nw + 24 < name_max)
            text_draw_max(name_x + nw + 8, text_y, sub, 1, t->text_dim,
                          name_max - nw - 8);
    }
}

static void library_draw_list(App *a, const Theme *t, Page *p)
{
    int rows = lib_rows(a);
    int row_h = ui_metrics()->list_row_h;
    int top = lib_top(a);
    int x = lib_left(a);
    int row_w = PORT_SCREEN_W - x * 2;
    int animate = p->anim_offset != 0;
    int first = p->scroll;
    int last = p->scroll + rows;
    int idx;
    int from = p->focus_from;
    int pct = ui_ease(ui_anim_pct(p->focus_at, 90));
    int y0, y1, y;

    if (from < p->start || from >= p->start + a->list.count ||
        p->focus_at == 0)
        from = p->focus;
    y0 = top + (from - p->scroll) * row_h + p->anim_offset;
    y1 = top + (p->focus - p->scroll) * row_h + p->anim_offset;
    y = y0 + (y1 - y0) * pct / 100;
    ui_row_focus(t, x, y, row_w, row_h, 1);

    if (animate) {
        if (p->anim_from > 0) first--;
        else last++;
    }
    if (first < p->start) first = p->start;
    if (last > p->start + a->list.count) last = p->start + a->list.count;
    for (idx = first; idx < last; idx++) {
        int ry = top + (idx - p->scroll) * row_h + p->anim_offset;
        library_draw_list_row(a, t, p, idx, ry);
    }
}

static void library_draw_grid(App *a, const Theme *t, Page *p)
{
    int cols = lib_cols(a);
    int rows = lib_rows(a);
    int visible = cols * rows;
    int cw = lib_card_w(a);
    int ch = lib_card_h(a);
    int gx = lib_gap_x(a);
    int gy = lib_gap_y(a);
    int left = lib_left(a);
    int top = lib_top(a);
    int animate = p->anim_offset != 0;
    int first = p->scroll;
    int last = p->scroll + visible;
    int idx;

    if (animate) {
        if (p->anim_from > 0) first -= cols;
        else last += cols;
    }
    if (first < p->start) first = p->start;
    if (last > p->start + a->list.count) last = p->start + a->list.count;
    for (idx = first; idx < last; idx++) {
        const Item *it = &a->list.items[idx - p->start];
        int delta = idx - p->scroll;
        int col = delta % cols;
        int row;
        int x;
        int y;
        int slot;
        if (col < 0) col += cols;
        row = (delta - col) / cols;
        x = left + col * (cw + gx);
        y = top + row * (ch + gy) + p->anim_offset;
        slot = app_poster_slot(a, it, (int)a->frame_no);
        ui_poster(t, slot, x, y, cw, ch, it->name, idx == p->focus,
                  it->played, it->favorite,
                  it->position_ticks > 0 ? item_progress_pct(it) : 0);
        if (a->cfg.library_titles)
            text_draw_max(x, y + ch + 2, it->name, 1,
                          idx == p->focus ? t->accent : t->text_dim, cw);
    }
}

void page_library_draw(App *a)
{
    const Theme *t = app_theme(a);
    Page *p = app_page(a);
    const UiMetrics *m = ui_metrics();
    char right[96];
    if (!p) return;
    if (p->load != LOADING && p->view != a->cfg.library_view)
        library_reset(a, p);

    if (p->load == ERROR) {
        ui_header(t, p->title, "");
        ui_error(t, UI_MARGIN, m->body_y, PORT_SCREEN_W - 20, m->body_h,
                 "Could not load this library", p->err,
                 UI_BTN_CROSS " Retry   " UI_BTN_CIRCLE " Back");
        ui_footer2(t, UI_BTN_CROSS " Retry", UI_BTN_CIRCLE " Back");
        return;
    }
    library_range(a, p, right, sizeof(right));
    if (p->query[0]) {
        char title[160];
        snprintf(title, sizeof(title), "%s · %s", p->title, p->query);
        ui_header(t, title, right);
    } else {
        ui_header(t, p->title, right);
    }
    if (lib_is_music(p) && !lib_playlist_detail(p)) {
        int i, tx = UI_MARGIN;
        for (i = 0; i < 4; i++) {
            char label[24];
            int w;
            snprintf(label, sizeof(label), "%s%s", i == p->music_tab ? "> " : "",
                     music_tab_name(i));
            w = text_width(label, 1);
            text_draw(tx, UI_HEADER_H + 3, label, 1,
                      i == p->music_tab ? t->accent : t->text_faint);
            tx += w + 14;
        }
    }

    if (p->load == LOADING && a->list.count == 0) {
        ui_loading(t, UI_MARGIN, m->body_y, PORT_SCREEN_W - 20, m->body_h,
                   "Loading library...", (int)a->frame_no);
        ui_footer2(t, UI_BTN_SELECT " Settings", UI_BTN_CIRCLE " Back");
        return;
    }
    if (a->list.count == 0) {
        ui_empty(t, UI_MARGIN, m->body_y, PORT_SCREEN_W - 20, m->body_h,
                 p->query[0] ? "No matches" : "No items here",
                 p->query[0] ? "Press " UI_BTN_START " to change the search."
                             : (a->cfg.filter_mode != PF_FILTER_ALL
                                    ? "Press " UI_BTN_TRIANGLE " to change the filter."
                                    : "This library is empty."));
        ui_footer2(t, UI_BTN_TRIANGLE " Filter",
                   UI_BTN_START " Search  L+R Refresh  "
                   UI_BTN_SELECT " Settings");
        return;
    }

    library_ensure_visible(a, p);
    if (!lib_can_animate(a)) {
        p->anim_from = 0;
        p->anim_offset = 0;
    }
    library_anim_step(p);

    ui_clip_push(0, m->body_y, PORT_SCREEN_W, m->body_h);
    if (lib_is_list(a))
        library_draw_list(a, t, p);
    else
        library_draw_grid(a, t, p);
    ui_clip_pop();

    if (p->load == LOADING)
        text_draw(PORT_SCREEN_W - 76, m->body_y + 2, "Loading...", 1, t->text_faint);

    if (lib_playlist_detail(p)) {
        ui_footer2(t, "Playlist",
                   UI_BTN_CROSS " Play  " UI_BTN_SQUARE " Add  "
                   UI_BTN_TRIANGLE " Remove  " UI_BTN_START " Rename  "
                   "L+R Refresh");
    } else if (lib_is_music(p)) {
        ui_footer2(t, music_tab_name(p->music_tab),
                   p->music_tab == MUSIC_TAB_PLAYLISTS
                       ? UI_BTN_CROSS " Open  " UI_BTN_SQUARE " Sort  "
                         UI_BTN_TRIANGLE " Tabs  " UI_BTN_START " New  "
                         "L+R Refresh"
                       : UI_BTN_CROSS " Open  " UI_BTN_SQUARE " Sort  "
                         UI_BTN_TRIANGLE " Tabs  " UI_BTN_START " Search  "
                         "L+R Refresh");
    } else if (p->focus >= p->start && p->focus < p->start + a->list.count) {
        char line[200];
        char sub[80];
        const Item *sel = &a->list.items[p->focus - p->start];
        item_subtitle(sel, sub, sizeof(sub));
        snprintf(line, sizeof(line), "%s%s%s", sel->name, sub[0] ? " · " : "", sub);
        ui_footer2(t, line, UI_BTN_CROSS " Open  " UI_BTN_SQUARE " Sort  "
                                UI_BTN_START " Search all  L+R Refresh");
    } else {
        ui_footer2(t, "", UI_BTN_CROSS " Open  " UI_BTN_SQUARE " Sort  "
                            UI_BTN_START " Search all  L+R Refresh");
    }
    if (p->menu) draw_menu(a, t, p);
}

void page_library_input(App *a, PfKey key)
{
    Page *p = app_page(a);
    int total;
    if (!p) return;

    if (p->menu) {
        int count = p->menu == 1 ? PF_SORT_COUNT : PF_FILTER_COUNT;
        int rows = count + (p->menu == 2 ? 1 : 0);
        switch (key) {
        case PFK_UP: if (p->menu_focus > 0) p->menu_focus--; break;
        case PFK_DOWN: if (p->menu_focus + 1 < rows) p->menu_focus++; break;
        case PFK_CROSS:
            if (p->menu == 2 && p->menu_focus == count) {
                p->menu = 0;
                page_library_search(a);
                break;
            }
            if (p->menu == 1) a->cfg.sort_mode = p->menu_focus;
            else a->cfg.filter_mode = p->menu_focus;
            a->cfg.dirty = 1;
            p->menu = 0;
            library_reset(a, p);
            break;
        default: break;
        }
        return;
    }

    if (p->load == ERROR) {
        if (key == PFK_CROSS) { p->load = LOAD_IDLE; app_load_list(a); }
        return;
    }

    total = library_total(a, p);
    switch (key) {
    case PFK_LEFT:
        if (!lib_is_list(a) && p->focus > 0) p->focus -= 1;
        break;
    case PFK_RIGHT:
        if (!lib_is_list(a) && p->focus + 1 < total) {
            p->focus += 1;
            p->title_at = port_now_ms();
        }
        break;
    case PFK_UP:
        library_move_rows(a, p, -1);
        break;
    case PFK_DOWN:
        library_move_rows(a, p, 1);
        break;
    case PFK_L:
        library_jump(a, p, -1);
        break;
    case PFK_R:
        library_jump(a, p, 1);
        break;
    case PFK_SQUARE:
        if (lib_playlist_detail(p)) {
            const Item *cur = app_music_current(a);
            if (cur)
                app_music_playlist_action(a, NW_PLAYLIST_ADD, p->playlist_id,
                                          NULL, cur->id, NULL);
            else
                app_toast(a, "Nothing is playing", 1);
        } else {
            p->menu = 1;
            p->menu_at = port_now_ms();
            p->menu_focus = a->cfg.sort_mode;
        }
        break;
    case PFK_TRIANGLE:
        if (lib_playlist_detail(p)) {
            int idx = p->focus - p->start;
            if (idx >= 0 && idx < a->list.count) {
                const Item *it = &a->list.items[idx];
                if (it->playlist_item_id[0])
                    app_music_playlist_action(a, NW_PLAYLIST_REMOVE,
                                              p->playlist_id, NULL, NULL,
                                              it->playlist_item_id);
                else
                    app_toast(a, "The server did not give this entry an id", 1);
            }
        } else if (lib_is_music(p)) {
            library_music_set_tab(a, p, (p->music_tab + 1) % 4);
        } else {
            p->menu = 2;
            p->menu_at = port_now_ms();
            p->menu_focus = a->cfg.filter_mode;
        }
        break;
    case PFK_CROSS: {
        int idx = p->focus - p->start;
        if (idx < 0 || idx >= a->list.count) break;
        {
            const Item *it = &a->list.items[idx];
            if (lib_playlist_detail(p)) {
                app_music_play_list(a, a->list.items, a->list.count, idx);
            } else if (p->music_tab == MUSIC_TAB_PLAYLISTS) {
                app_open_playlist(a, it);
            } else if (it->type == PF_ITEM_AUDIO) {
                app_music_play_list(a, a->list.items, a->list.count, idx);
            } else {
                app_open_detail(a, it);
            }
        }
        break;
    }
    default:
        break;
    }
}
