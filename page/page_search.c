/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Global search: one query across every supported library, with results
 * grouped by item type.  The screen is bounded (PF_SEARCH_ITEMS per page) and
 * pages with L/R. */
#include "page/page.h"
#include "view/metrics.h"
#include "view/widget.h"
#include "view/buttons.h"
#include "view/font.h"
#include "port/port.h"

static int search_head_h(void)
{
    return text_line_height(1) + 6;
}

static int search_recent_count(const Settings *s)
{
    int i;
    if (!s) return 0;
    for (i = 0; i < PF_RECENT_SEARCHES; i++)
        if (!s->recent_searches[i][0]) break;
    return i;
}

static void search_trim(char *dst, size_t cap, const char *src)
{
    const char *start = src ? src : "";
    const char *end;
    size_t n;
    while (*start == ' ' || *start == '\t') start++;
    end = start + strlen(start);
    while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
    n = (size_t)(end - start);
    if (n >= cap) n = cap - 1;
    memcpy(dst, start, n);
    dst[n] = 0;
}

static const char *search_scope_label(const Page *p)
{
    if (p->search_scope && p->scope_name[0]) return p->scope_name;
    return "All libraries";
}

/* Top of the focused row for a candidate scroll position, including any
 * group headings between it and the first visible item. */
static int search_focus_y(const App *a, int scroll, int focus)
{
    int y = 0, i, last = -2;
    int row_h = ui_metrics()->list_row_h;
    int head_h = search_head_h();
    if (scroll > 0) {
        int g = item_search_group(a->search.items[scroll].type);
        if (g >= 0 &&
            g == item_search_group(a->search.items[scroll - 1].type)) {
            y += head_h;
            last = g;
        }
    }
    for (i = scroll; i <= focus && i < a->search.count; i++) {
        int g = item_search_group(a->search.items[i].type);
        if (g < 0) continue;
        if (g != last) {
            y += head_h;
            last = g;
        }
        if (i == focus) return y;
        y += row_h;
    }
    return y;
}

static void search_ensure_visible(const App *a, Page *p)
{
    int body_h = ui_metrics()->body_h;
    int row_h = ui_metrics()->list_row_h;
    if (a->search.count <= 0) {
        p->focus = 0;
        p->scroll = 0;
        return;
    }
    if (p->focus >= a->search.count) p->focus = a->search.count - 1;
    if (p->focus < 0) p->focus = 0;
    if (p->scroll > p->focus) p->scroll = p->focus;
    if (p->scroll < 0) p->scroll = 0;
    while (p->scroll < p->focus &&
           search_focus_y(a, p->scroll, p->focus) + row_h > body_h)
        p->scroll++;
}

static int search_group_page_count(const App *a, int group)
{
    int i, n = 0;
    for (i = 0; i < a->search.count; i++)
        if (item_search_group(a->search.items[i].type) == group) n++;
    return n;
}

void page_search_set_query(App *a, const char *text)
{
    Page *p = app_page(a);
    char query[PF_SEARCH_TEXT_MAX];
    if (!p || p->id != PAGE_SEARCH) return;
    search_trim(query, sizeof(query), text);
    pf_strlcpy(p->query, query, sizeof(p->query));
    p->focus = 0;
    p->scroll = 0;
    p->recent_focus = 0;
    p->start = 0;
    p->total = 0;
    a->search.count = 0;
    a->search.total = 0;
    a->search.start = 0;
    a->search_state = LOAD_IDLE;
    p->load = LOAD_IDLE;
    if (!query[0]) return;
    if (settings_recent_search_add(&a->cfg, query)) a->cfg.dirty = 1;
    app_load_search(a);
}

void page_search_enter(App *a)
{
    Page *p = app_page(a);
    if (!p) return;
    p->focus = 0;
    p->scroll = 0;
    p->recent_focus = 0;
    if (p->query[0] && a->search_state != LOADING)
        app_load_search(a);
}

static void search_toggle_scope(App *a, Page *p)
{
    if (!p->scope_id[0]) return;
    p->search_scope = !p->search_scope;
    p->start = 0;
    p->focus = 0;
    p->scroll = 0;
    if (p->query[0]) {
        p->load = LOAD_IDLE;
        app_load_search(a);
    }
}

static void search_turn_page(App *a, Page *p, int dir)
{
    int next;
    if (a->search_state == LOADING || p->total <= 0) return;
    next = p->start + dir * PF_SEARCH_ITEMS;
    if (next < 0) next = 0;
    if (next >= p->total) return;
    p->start = next;
    p->focus = 0;
    p->scroll = 0;
    p->load = LOAD_IDLE;
    app_load_search(a);
}

static void search_use_recent(App *a, Page *p, int index)
{
    int count = search_recent_count(&a->cfg);
    if (index < 0 || index >= count) return;
    page_search_set_query(a, a->cfg.recent_searches[index]);
}

void page_search_input(App *a, PfKey key)
{
    Page *p = app_page(a);
    int recents;
    if (!p) return;

    if (!p->query[0]) {
        recents = search_recent_count(&a->cfg);
        switch (key) {
        case PFK_UP:
            if (p->recent_focus > 0) p->recent_focus--;
            break;
        case PFK_DOWN:
            if (p->recent_focus + 1 < recents) p->recent_focus++;
            break;
        case PFK_CROSS:
            if (recents > 0) search_use_recent(a, p, p->recent_focus);
            else app_begin_edit(a, APP_EDIT_SEARCH);
            break;
        case PFK_START:
            app_begin_edit(a, APP_EDIT_SEARCH);
            break;
        case PFK_SQUARE:
            if (recents > 0) {
                settings_recent_search_clear(&a->cfg);
                a->cfg.dirty = 1;
                p->recent_focus = 0;
            }
            break;
        case PFK_TRIANGLE:
            search_toggle_scope(a, p);
            break;
        case PFK_L:
        case PFK_R:
            break;
        default:
            break;
        }
        if (p->recent_focus >= recents) p->recent_focus = recents > 0 ? recents - 1 : 0;
        if (p->recent_focus < 0) p->recent_focus = 0;
        return;
    }

    switch (key) {
    case PFK_UP:
        if (p->focus > 0) {
            p->focus--;
            search_ensure_visible(a, p);
        }
        break;
    case PFK_DOWN:
        if (p->focus + 1 < a->search.count) {
            p->focus++;
            search_ensure_visible(a, p);
        }
        break;
    case PFK_L:
        search_turn_page(a, p, -1);
        break;
    case PFK_R:
        search_turn_page(a, p, 1);
        break;
    case PFK_CROSS:
        if (p->focus >= 0 && p->focus < a->search.count)
            app_open_detail(a, &a->search.items[p->focus]);
        break;
    case PFK_SQUARE:
    case PFK_START:
        app_begin_edit(a, APP_EDIT_SEARCH);
        break;
    case PFK_TRIANGLE:
        search_toggle_scope(a, p);
        break;
    default:
        break;
    }
}

static void search_draw_header(App *a, const Theme *t, Page *p)
{
    char right[64];
    char title[96];
    const char *scope = search_scope_label(p);
    if (!p->query[0]) {
        ui_header(t, "Search", scope);
        return;
    }
    snprintf(title, sizeof(title), "Search %s: %s",
             p->search_scope ? scope : "all", p->query);
    if (p->load == LOADING && a->search.count == 0) {
        right[0] = 0;
    } else {
        int first = a->search.count > 0 ? p->start + 1 : 0;
        int last = p->start + a->search.count;
        snprintf(right, sizeof(right), "%d-%d of %d", first, last, p->total);
    }
    ui_header(t, title, right);
}

static void search_draw_recent(App *a, const Theme *t, Page *p)
{
    const UiMetrics *m = ui_metrics();
    int count = search_recent_count(&a->cfg);
    int row_h = m->list_row_h;
    int x = UI_MARGIN;
    int w = PORT_SCREEN_W - UI_MARGIN * 2;
    int y = m->body_y;
    int i;

    if (count <= 0) {
        ui_empty(t, UI_MARGIN, m->body_y, PORT_SCREEN_W - 20, m->body_h,
                 "Search all libraries",
                 "Press " UI_BTN_CROSS " or " UI_BTN_START " to type a query.");
        ui_footer(t, UI_BTN_CROSS " Search  " UI_BTN_CIRCLE " Back");
        return;
    }

    text_draw(x, y, "Recent searches", 1, t->accent);
    y += text_line_height(1) + 4;
    for (i = 0; i < count; i++) {
        int ry = y + i * row_h;
        int focused = i == p->recent_focus;
        if (ry + row_h > m->body_y + m->body_h) break;
        if (focused) ui_row_focus(t, x, ry, w, row_h, 1);
        text_draw(x + 10, ry + (row_h - text_line_height(1)) / 2,
                  a->cfg.recent_searches[i], 1,
                  focused ? t->accent : t->text);
    }
    ui_footer2(t, "",
               UI_BTN_CROSS " Open  " UI_BTN_SQUARE " Clear  " UI_BTN_CIRCLE " Back");
}

static void search_draw_row(App *a, const Theme *t, Page *p, int idx, int y)
{
    const Item *it = &a->search.items[idx];
    const UiMetrics *m = ui_metrics();
    int row_h = m->list_row_h;
    int x = UI_MARGIN;
    int line_h = text_line_height(1);
    int th = row_h - 4;
    int tw = th * 2 / 3;
    int tx = x + 2;
    int ty = y + 2;
    int text_y = y + (row_h - line_h) / 2;
    int name_x = tx + tw + 8;
    int meta_r = 430;
    int name_max;
    int focused = idx == p->focus;
    int slot = app_poster_slot(a, it, (int)a->frame_no);
    char sub[120];
    char meta[96];

    if (slot >= 0) {
        ui_poster(t, slot, tx, ty, tw, th, it->name, 0, 0, 0, 0);
    } else {
        char letter[2] = { it->name[0], 0 };
        port_rect(tx, ty, tw, th, t->panel);
        if (letter[0])
            text_draw(tx + (tw - text_width(letter, 1)) / 2,
                      ty + (th - line_h) / 2, letter, 1, t->text_faint);
    }
    if (it->position_ticks > 0)
        ui_progress(t, tx, ty + th - 2, tw, 2, item_progress_pct(it));

    item_subtitle(it, sub, sizeof(sub));
    item_meta_line(it, meta, sizeof(meta));
    if (meta[0]) {
        int mw = text_width(meta, 1);
        if (meta_r - mw > name_x) text_draw(meta_r - mw, text_y, meta, 1, t->text_dim);
    }
    if (it->favorite) text_draw(438, text_y, "\xE2\x98\x85", 1, t->warn);
    if (it->played) text_draw(452, text_y, "\xE2\x9C\x93", 1, t->good);

    name_max = meta_r - text_width("0000", 1) - 8 - name_x;
    if (name_max < 20) name_max = 20;
    text_draw_max(name_x, text_y, it->name, 1,
                  focused ? t->accent : t->text, name_max);
    if (sub[0]) {
        int nw = text_width(it->name, 1);
        if (nw + 24 < name_max)
            text_draw_max(name_x + nw + 8, text_y, sub, 1, t->text_dim,
                          name_max - nw - 8);
    }
}

static void search_draw_results(App *a, const Theme *t, Page *p)
{
    const UiMetrics *m = ui_metrics();
    int row_h = m->list_row_h;
    int head_h = search_head_h();
    int x = UI_MARGIN;
    int row_w = PORT_SCREEN_W - UI_MARGIN * 2;
    int bottom = m->body_y + m->body_h;
    int y = m->body_y;
    int last = -2, sticky = -2;
    int i;

    if (p->load == ERROR) {
        ui_error(t, UI_MARGIN, m->body_y, PORT_SCREEN_W - 20, m->body_h,
                 "Search failed", p->err,
                 UI_BTN_CROSS " Retry   " UI_BTN_CIRCLE " Back");
        ui_footer2(t, UI_BTN_CROSS " Retry", UI_BTN_CIRCLE " Back");
        return;
    }
    if (p->load == LOADING && a->search.count == 0) {
        ui_loading(t, UI_MARGIN, m->body_y, PORT_SCREEN_W - 20, m->body_h,
                   p->search_scope ? "Searching this library..." :
                                     "Searching all libraries...",
                   (int)a->frame_no);
        ui_footer2(t, UI_BTN_SQUARE " Edit", UI_BTN_CIRCLE " Back");
        return;
    }
    if (a->search.count == 0) {
        char sub[160];
        snprintf(sub, sizeof(sub), "Nothing in %s matches \"%s\".",
                 search_scope_label(p), p->query);
        ui_empty(t, UI_MARGIN, m->body_y, PORT_SCREEN_W - 20, m->body_h,
                 "No matches", sub);
        ui_footer2(t, UI_BTN_SQUARE " Edit",
                   UI_BTN_TRIANGLE " Scope  L+R Refresh  " UI_BTN_CIRCLE " Back");
        return;
    }

    search_ensure_visible(a, p);
    ui_clip_push(0, m->body_y, PORT_SCREEN_W, m->body_h);

    /* When the viewport starts inside a group, keep its heading visible. */
    if (p->scroll > 0) {
        int g = item_search_group(a->search.items[p->scroll].type);
        if (g >= 0 && g == item_search_group(a->search.items[p->scroll - 1].type))
            sticky = g;
    }
    if (sticky >= 0) {
        char label[48];
        snprintf(label, sizeof(label), "%s · %d", item_search_group_name(sticky),
                 search_group_page_count(a, sticky));
        text_draw(x, y + 3, label, 1, t->accent);
        y += head_h;
        last = sticky;
    }
    for (i = p->scroll; i < a->search.count; i++) {
        int g = item_search_group(a->search.items[i].type);
        if (g < 0) continue;
        if (g != last) {
            char label[48];
            if (y + head_h + row_h > bottom) break;
            snprintf(label, sizeof(label), "%s · %d", item_search_group_name(g),
                     search_group_page_count(a, g));
            text_draw(x, y + 3, label, 1, t->accent);
            y += head_h;
            last = g;
        }
        if (y + row_h > bottom) break;
        if (i == p->focus) ui_row_focus(t, x, y, row_w, row_h, 1);
        search_draw_row(a, t, p, i, y);
        y += row_h;
    }
    ui_clip_pop();

    if (p->load == LOADING)
        text_draw(PORT_SCREEN_W - 76, m->body_y + 2, "Loading...", 1, t->text_faint);

    {
        char line[220];
        const Item *sel = &a->search.items[p->focus];
        snprintf(line, sizeof(line), "%s", sel->name);
        if (p->total > PF_SEARCH_ITEMS)
            ui_footer2(t, line,
                       UI_BTN_CROSS " Open  " UI_BTN_L "/" UI_BTN_R " Page  "
                       UI_BTN_SQUARE " Edit  L+R Refresh");
        else
            ui_footer2(t, line, UI_BTN_CROSS " Open  " UI_BTN_SQUARE " Edit  "
                                "L+R Refresh  " UI_BTN_CIRCLE " Back");
    }
}

void page_search_draw(App *a)
{
    const Theme *t = app_theme(a);
    Page *p = app_page(a);
    if (!p) return;
    search_draw_header(a, t, p);
    if (!p->query[0])
        search_draw_recent(a, t, p);
    else
        search_draw_results(a, t, p);
}
