/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "page/page.h"
#include "view/metrics.h"
#include "view/widget.h"
#include "view/buttons.h"
#include "view/font.h"
#include "port/port.h"

static int home_chip_h(const App *a);

static int home_pad_top(const App *a)
{
    (void)a;
    return 0;
}
static int home_pad_bottom(const App *a)
{
    if (a->cfg.ui_size >= 2) return 4;
    return a->cfg.ui_size == 1 ? 6 : 8;
}
static int home_label_gap(const App *a)
{
    (void)a;
    return 8;       /* clear the pill shadow before cards start */
}
static int home_content_y(const App *a, int y)
{
    return y + home_pad_top(a) + text_line_height(1) + home_label_gap(a);
}
static int home_lib_sec_h(const App *a)
{
    return home_pad_top(a) + text_line_height(1) + home_label_gap(a) +
           home_chip_h(a) + home_pad_bottom(a);
}
static int home_rail_sec_h(const App *a)
{
    return home_pad_top(a) + text_line_height(1) + home_label_gap(a) +
           ui_metrics()->card_h + 2 + 3 * text_wrap_line_height(1) +
           home_pad_bottom(a);
}
static int home_chip_w(const App *a)
{
    if (a->cfg.ui_size >= 2) return 110;
    return a->cfg.ui_size == 1 ? 132 : 150;
}
static int home_chip_h(const App *a)
{
    if (a->cfg.ui_size >= 2) return 22;
    return a->cfg.ui_size == 1 ? 25 : 28;
}
static int home_chip_stride(const App *a)
{
    if (a->cfg.ui_size >= 2) return 116;
    return a->cfg.ui_size == 1 ? 138 : 158;
}

#define HOME_SEC_MAX (PF_HOME_ITEMS + 4)
#define HOME_LABEL_MAX (PF_NAME_MAX + 24)

typedef struct HomeSec {
    int kind;            /* 0 libraries, 1 rail */
    const Item *items;
    int count;
    char label[HOME_LABEL_MAX];
    int height;
} HomeSec;

/* The Libraries lane needs a compact list of the currently visible libraries.
 * Home sections are rebuilt from the cached HomeData on every draw/input, so
 * one UI-thread scratch copy is enough. */
static Item g_home_visible_libraries[PF_HOME_ITEMS];

static int home_sections(const App *a, HomeSec *secs)
{
    int n = 0, i, visible = 0;
    if (a->home.library_count > 0) {
        for (i = 0; i < a->home.library_count && i < PF_HOME_ITEMS; i++) {
            const Item *lib = &a->home.libraries[i];
            if (!settings_library_visible(&a->cfg, lib->id)) continue;
            g_home_visible_libraries[visible++] = *lib;
        }
        if (visible > 0) {
            secs[n].kind = 0;
            secs[n].items = g_home_visible_libraries;
            secs[n].count = visible;
            pf_strlcpy(secs[n].label, "Libraries", sizeof(secs[n].label));
            secs[n].height = home_lib_sec_h(a);
            n++;
        }
    }
    if (a->cfg.home_resume && a->home.resume_count > 0) {
        secs[n].kind = 1;
        secs[n].items = a->home.resume;
        secs[n].count = a->home.resume_count;
        pf_strlcpy(secs[n].label, "Continue watching", sizeof(secs[n].label));
        secs[n].height = home_rail_sec_h(a);
        n++;
    }
    if (a->cfg.home_nextup && a->home.nextup_count > 0) {
        secs[n].kind = 1;
        secs[n].items = a->home.nextup;
        secs[n].count = a->home.nextup_count;
        pf_strlcpy(secs[n].label, "Next up", sizeof(secs[n].label));
        secs[n].height = home_rail_sec_h(a);
        n++;
    }
    for (i = 0; i < a->home.library_count && i < PF_HOME_ITEMS; i++) {
        const Item *lib = &a->home.libraries[i];
        int off = a->home.latest_off[i];
        int count = a->home.latest_n[i];
        if (!settings_library_recent_shown(&a->cfg, lib->id)) continue;
        if (count <= 0 || off < 0 || off + count > PF_HOME_ITEMS) continue;
        secs[n].kind = 1;
        secs[n].items = &a->home.latest[off];
        secs[n].count = count;
        snprintf(secs[n].label, sizeof(secs[n].label), "Recently added in %s",
                 lib->name);
        secs[n].height = home_rail_sec_h(a);
        n++;
    }
    return n;
}

int page_home_section_count(const App *a)
{
    HomeSec secs[HOME_SEC_MAX];
    return home_sections(a, secs);
}

int page_home_section_items(const App *a, int section, const Item **items,
                            const char **label)
{
    static char label_buf[HOME_LABEL_MAX];
    HomeSec secs[HOME_SEC_MAX];
    int n = home_sections(a, secs);
    if (section < 0 || section >= n) return 0;
    if (items) *items = secs[section].items;
    if (label) {
        pf_strlcpy(label_buf, secs[section].label, sizeof(label_buf));
        *label = label_buf;
    }
    return secs[section].count;
}

void page_home_refresh(App *a)
{
    a->home_state = LOAD_IDLE;
    app_load_home(a);
}

void page_home_enter(App *a)
{
    Page *p = app_page(a);
    if (p) {
        p->section = 0;
        p->focus = 0;
        p->scroll = 0;
    }
    if (a->home_state == LOAD_IDLE) app_load_home(a);
}

static void home_header(App *a, const Theme *t)
{
    char right[128];
    snprintf(right, sizeof(right), "%s", a->cfg.conn.server_name[0] ? a->cfg.conn.server_name
                                                              : a->cfg.conn.host);
    ui_header(t, "Aglantha", right);
    /* a small accent dot, not a second title */
    port_rect(UI_MARGIN - 4, 10, 3, 10, t->accent);
}

/* How long the reconnect screen stays quiet before it explains itself. */
#define NET_WAIT_HELP_MS 15000

/* No Wi-Fi link yet: this is not a Jellyfin failure.  Show the reconnect, then
 * the steps that fix it, while app_net_poll keeps trying in the background. */
static void home_net_wait(App *a, const Theme *t, int y, int h)
{
    int x = UI_MARGIN;
    int w = PORT_SCREEN_W - UI_MARGIN * 2;
    int wlan_off = port_on_psp() && !port_wlan_switch_on();
    int help = wlan_off ||
               pf_elapsed_ms(a->net_wait_since, port_now_ms()) >= NET_WAIT_HELP_MS;

    a->loading_shown = 1;
    if (!help) {
        char wifi[64], raw[160], label[160];
        if (port_net_connection_name(wifi, sizeof(wifi)))
            snprintf(raw, sizeof(raw), "Connecting to %s...", wifi);
        else
            pf_strlcpy(raw, "Connecting to Wi-Fi...", sizeof(raw));
        text_ellipsize(label, sizeof(label), raw,
                       PORT_SCREEN_W - UI_MARGIN * 2 - 24, 1);
        ui_loading(t, x, y, w, h, label, (int)a->frame_no);
        text_draw_center(x, y + h - 22, w,
                         "Your saved network reconnects automatically.", 1,
                         t->text_dim);
        ui_footer2(t, UI_BTN_CROSS " Wi-Fi", UI_BTN_SELECT " Settings");
        return;
    }
    ui_panel(t, x, y, w, h, t->bg_alt, t->warn);
    {
        int lh = text_line_height(1);
        int row_y = y + 12 + text_line_height(2) + 6;
        text_draw_center(x, y + 12, w,
                         wlan_off ? "Wi-Fi is off" : "No Wi-Fi connection", 2,
                         t->warn);
        text_draw_center(x, row_y, w, "The PSP keeps trying to reconnect.", 1,
                         t->text);
        row_y += lh;
        text_draw(x + 14, row_y,
                  wlan_off ? "Turn on the WLAN switch on the left side."
                           : "If it stays off:", 1, t->text);
        row_y += lh;
        if (!wlan_off) {
            text_draw(x + 14, row_y,
                      "- Check the WLAN switch on the left side.", 1, t->text);
            row_y += lh;
        }
        text_draw(x + 14, row_y,
                  "- Press X to choose a Wi-Fi network.", 1, t->text);
        row_y += lh;
        text_draw(x + 14, row_y,
                  "- Keep the PSP on the same network as Jellyfin.", 1, t->text);
    }
    text_draw_center(x, y + h - 22, w,
                     UI_BTN_CROSS " Wi-Fi   " UI_BTN_SQUARE " Retry   "
                     UI_BTN_SELECT " Settings", 1, t->text_dim);
    ui_footer2(t, UI_BTN_CROSS " Wi-Fi", UI_BTN_SQUARE " Retry");
}

/* A series card carries the series name; for an episode or season the official
 * clients put the series title above the episode/season title. */
static void home_rail_title(const Theme *t, const Item *it, int x, int y,
                            int w, int focused)
{
    const char *parent = NULL;
    uint16_t primary = focused ? t->accent : t->text;

    if ((it->type == PF_ITEM_EPISODE || it->type == PF_ITEM_SEASON) &&
        it->series_name[0])
        parent = it->series_name;

    if (parent) {
        int used = text_draw_wrapped(x, y, w, 1, primary, parent, 2);
        int rows = used / text_wrap_line_height(1);
        if (rows < 3)
            text_draw_wrapped(x, y + used, w, 1, t->text_dim, it->name,
                              3 - rows);
    } else {
        text_draw_wrapped(x, y, w, 1, primary, it->name, 3);
    }
}

void page_home_draw(App *a)
{
    const Theme *t = app_theme(a);
    Page *p = app_page(a);
    HomeSec secs[HOME_SEC_MAX];
    int n, i, y, start_y;
    int body_y = ui_metrics()->body_y;
    int body_h = ui_metrics()->body_h;
    int scroll;

    home_header(a, t);
    if (!p) return;

    if (a->net_waiting) {
        home_net_wait(a, t, body_y, body_h);
        return;
    }
    if (a->auth_state == LOADING || (a->home_state == LOADING && !a->home.library_count &&
                                      !a->home.resume_count && !a->home.nextup_count &&
                                      !a->home.latest_count)) {
        ui_loading(t, UI_MARGIN, body_y, PORT_SCREEN_W - UI_MARGIN * 2, body_h,
                   a->auth_state == LOADING ? "Signing in to Jellyfin..." :
                                              "Loading your library...", (int)a->frame_no);
        a->loading_shown = 1;
        ui_footer2(t, UI_BTN_SELECT " Settings", UI_BTN_CIRCLE " Stay");
        return;
    }
    if (a->home_state == ERROR || (a->auth_state == ERROR && !a->cfg.token[0])) {
        char msg[API_ERR_MAX];
        pf_strlcpy(msg, p->err[0] ? p->err : a->auth_err, sizeof(msg));
        ui_error(t, UI_MARGIN, body_y, PORT_SCREEN_W - UI_MARGIN * 2, body_h,
                 "Cannot reach Jellyfin", msg,
                 UI_BTN_CROSS " Retry   " UI_BTN_SELECT " Settings");
        text_draw_center(UI_MARGIN, body_y + body_h - 44,
                         PORT_SCREEN_W - UI_MARGIN * 2,
                         "Check the server address in Settings > Network.",
                         1, t->text_dim);
        ui_footer2(t, UI_BTN_CROSS " Retry", UI_BTN_SELECT " Settings");
        return;
    }

    n = home_sections(a, secs);
    if (n == 0) {
        if (a->home_state == LOADING) {
            ui_loading(t, UI_MARGIN, body_y, PORT_SCREEN_W - UI_MARGIN * 2, body_h,
                       "Loading...", (int)a->frame_no);
            a->loading_shown = 1;
        } else {
            ui_empty(t, UI_MARGIN, body_y, PORT_SCREEN_W - UI_MARGIN * 2, body_h,
                     "Nothing to show yet",
                     "Add media in Jellyfin, or press " UI_BTN_SQUARE " to refresh, "
                     UI_BTN_START " to search.");
        }
        ui_footer(t, UI_BTN_START " Search  L+R Refresh  "
                     UI_BTN_SELECT " Settings");
        return;
    }
    if (p->section >= n) p->section = n - 1;
    if (p->section < 0) p->section = 0;
    if (p->focus >= secs[p->section].count) p->focus = secs[p->section].count - 1;
    if (p->focus < 0) p->focus = 0;

    /* Ensure the focused section is visible. */
    y = 0;
    for (i = 0; i < n; i++) {
        if (i == p->section) {
            if (y < p->scroll) p->scroll = y;
            if (y + secs[i].height > p->scroll + body_h)
                p->scroll = y + secs[i].height - body_h;
        }
        y += secs[i].height;
    }
    if (p->scroll < 0) p->scroll = 0;
    if (p->scroll > y - body_h) p->scroll = PF_MAXV(0, y - body_h);
    scroll = p->scroll;

    port_clip(0, body_y, PORT_SCREEN_W, body_h);
    start_y = body_y - scroll;
    y = start_y;
    for (i = 0; i < n; i++) {
        HomeSec *s = &secs[i];
        int focused = i == p->section;
        int cy = home_content_y(a, y);
        {
            int lh = text_line_height(1);
            char label[HOME_LABEL_MAX];
            int max_w = PORT_SCREEN_W - UI_MARGIN * 2 - 30;
            int chip_w;
            if (max_w < 24) max_w = 24;
            text_ellipsize(label, sizeof(label), s->label, max_w, 1);
            chip_w = text_width(label, 1) + 26;
            ui_glass_panel(t, UI_MARGIN, y + home_pad_top(a) - 2, chip_w,
                           lh + 4, (lh + 4) / 2);
            if (focused)
                port_rect(UI_MARGIN + 10, y + home_pad_top(a) + 2, 2,
                          lh - 4, t->accent);
            text_draw(UI_MARGIN + (focused ? 14 : 12), y + home_pad_top(a),
                      label, 1, focused ? t->text : t->text_dim);
        }
        if (s->kind == 0) {
            int j, ax;
            int cw = home_chip_w(a);
            int ch = home_chip_h(a);
            int stride = home_chip_stride(a);
            int vis = (PORT_SCREEN_W - UI_MARGIN * 2) / stride;
            int sx;
            if (vis < 1) vis = 1;
            sx = PF_MAXV(0, (p->focus - (vis - 1)) * stride);
            if (!focused) sx = 0;
            for (j = 0; j < s->count; j++) {
                const Item *it = &s->items[j];
                int cx = UI_MARGIN + j * stride - sx;
                int on = focused && j == p->focus;
                if (cx > PORT_SCREEN_W || cx + cw < 0) continue;
                if (on) ui_focus_tile(t, cx, cy, cw, ch, 4);
                else ui_glass_panel(t, cx, cy, cw, ch, 4);
                if (on)
                    port_rect(cx + 10, cy + 5, 2, ch - 10, t->accent);
                ax = cx + 12;
                {
                    char label[40];
                    int maxw = cw - 18;
                    if (on) maxw = cw - 24;
                    text_ellipsize(label, sizeof(label), it->name,
                                   maxw > 4 ? maxw : 4, 1);
                    text_draw(ax + (on ? 2 : 0), cy + 6, label, 1,
                              on ? t->text : t->text_dim);
                }
            }
        } else {
            int j;
            int cw = ui_metrics()->card_w;
            int ch = ui_metrics()->card_h;
            int stride = cw + ui_metrics()->card_gap_x;
            int vis = (PORT_SCREEN_W - UI_MARGIN * 2) / stride;
            int sx;
            if (vis < 1) vis = 1;
            sx = PF_MAXV(0, (p->focus - (vis - 1)) * stride);
            if (!focused) sx = 0;
            for (j = 0; j < s->count; j++) {
                const Item *it = &s->items[j];
                int cx = UI_MARGIN + j * stride - sx;
                int slot;
                if (cx > PORT_SCREEN_W || cx + cw < 0) continue;
                slot = app_poster_slot(a, it, (int)a->frame_no);
                ui_poster(t, slot, cx, cy, cw, ch, it->name,
                          focused && j == p->focus, it->played, it->favorite,
                          it->position_ticks > 0 ? item_progress_pct(it) : 0);
                home_rail_title(t, it, cx, cy + ch + 2, cw,
                                focused && j == p->focus);
                if (it->type == PF_ITEM_EPISODE && it->episode_number > 0) {
                    char ep[24];
                    snprintf(ep, sizeof(ep), "S%d E%d", it->season_number,
                             it->episode_number);
                    text_draw(cx + 4, cy + ch - 16, ep, 1, 0xFFFF);
                }
            }
        }
        y += s->height;
    }
    port_clip_reset();
    ui_scrollbar(t, PORT_SCREEN_W - 4, body_y, body_h, scroll, y - start_y,
                 body_h);

    ui_footer(t, UI_BTN_CROSS " Open  " UI_BTN_START " Search  "
                 "L+R Refresh  " UI_BTN_SELECT " Settings");
}

void page_home_input(App *a, PfKey key)
{
    Page *p = app_page(a);
    HomeSec secs[HOME_SEC_MAX];
    int n;
    if (!p) return;
    if (a->net_waiting) {
        if (key == PFK_CROSS) app_open_netconf(a);
        else if (key == PFK_SQUARE) app_net_wait_retry(a);
        return;
    }
    if (a->home_state == ERROR) {
        if (key == PFK_CROSS) { a->home_state = LOAD_IDLE; app_load_home(a); }
        return;
    }
    n = home_sections(a, secs);
    if (n == 0) {
        if (key == PFK_CROSS) { a->home_state = LOAD_IDLE; app_load_home(a); }
        return;
    }
    if (p->section >= n) p->section = n - 1;
    switch (key) {
    case PFK_UP:
        if (p->section > 0) {
            p->section--;
            p->focus = 0;
        }
        break;
    case PFK_DOWN:
        if (p->section + 1 < n) {
            p->section++;
            p->focus = 0;
        }
        break;
    case PFK_LEFT:
        if (p->focus > 0) p->focus--;
        break;
    case PFK_RIGHT:
        if (p->focus + 1 < secs[p->section].count) p->focus++;
        break;
    case PFK_CROSS:
        if (p->focus >= 0 && p->focus < secs[p->section].count) {
            const Item *it = &secs[p->section].items[p->focus];
            if (secs[p->section].kind == 0) app_open_library(a, it);
            else app_open_detail(a, it);
        }
        break;
    case PFK_SQUARE:
        page_home_refresh(a);
        break;
    default:
        break;
    }
}
