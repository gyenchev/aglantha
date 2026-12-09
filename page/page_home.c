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
    return 2;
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
           ui_metrics()->card_h + 2 + 2 * text_wrap_line_height(1) +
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

typedef struct HomeSec {
    int kind;            /* 0 libraries, 1 rail */
    const Item *items;
    int count;
    const char *label;
    int height;
} HomeSec;

static int home_sections(const App *a, HomeSec *secs)
{
    int n = 0;
    if (a->cfg.home_libraries && a->home.library_count > 0) {
        secs[n].kind = 0;
        secs[n].items = a->home.libraries;
        secs[n].count = a->home.library_count;
        secs[n].label = "Libraries";
        secs[n].height = home_lib_sec_h(a);
        n++;
    }
    if (a->cfg.home_resume && a->home.resume_count > 0) {
        secs[n].kind = 1;
        secs[n].items = a->home.resume;
        secs[n].count = a->home.resume_count;
        secs[n].label = "Continue watching";
        secs[n].height = home_rail_sec_h(a);
        n++;
    }
    if (a->cfg.home_nextup && a->home.nextup_count > 0) {
        secs[n].kind = 1;
        secs[n].items = a->home.nextup;
        secs[n].count = a->home.nextup_count;
        secs[n].label = "Next up";
        secs[n].height = home_rail_sec_h(a);
        n++;
    }
    if (a->cfg.home_latest && a->home.latest_count > 0) {
        secs[n].kind = 1;
        secs[n].items = a->home.latest;
        secs[n].count = a->home.latest_count;
        secs[n].label = "Recently added";
        secs[n].height = home_rail_sec_h(a);
        n++;
    }
    return n;
}

int page_home_section_count(const App *a)
{
    HomeSec secs[4];
    return home_sections(a, secs);
}

int page_home_section_items(const App *a, int section, const Item **items,
                            const char **label)
{
    HomeSec secs[4];
    int n = home_sections(a, secs);
    if (section < 0 || section >= n) return 0;
    if (items) *items = secs[section].items;
    if (label) *label = secs[section].label;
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
        ui_loading(t, x, y, w, h, "Connecting to Wi-Fi...", (int)a->frame_no);
        text_draw_center(x, y + h - 22, w,
                         "Your saved network reconnects automatically.", 1,
                         t->text_dim);
        ui_footer2(t, UI_BTN_CROSS " Wi-Fi", UI_BTN_SELECT " Settings");
        return;
    }
    ui_panel(t, x, y, w, h, t->bg_alt, t->warn);
    text_draw_center(x, y + 14, w,
                     wlan_off ? "Wi-Fi is off" : "No Wi-Fi connection", 2, t->warn);
    text_draw_center(x, y + 44, w, "The PSP keeps trying to reconnect.", 1,
                     t->text);
    text_draw(x + 14, y + 72,
              wlan_off ? "Turn on the WLAN switch on the left side."
                       : "If it stays off:", 1, t->text);
    if (!wlan_off)
        text_draw(x + 14, y + 90, "- Check the WLAN switch on the left side.",
                  1, t->text);
    text_draw(x + 14, y + (wlan_off ? 90 : 106),
              "- Press X to choose a Wi-Fi network.", 1, t->text);
    text_draw(x + 14, y + (wlan_off ? 106 : 122),
              "- Keep the PSP on the same network as Jellyfin.", 1, t->text);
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
    int num, den;

    if ((it->type == PF_ITEM_EPISODE || it->type == PF_ITEM_SEASON) &&
        it->series_name[0])
        parent = it->series_name;

    /* Card titles are smaller than the page text, like the official clients.
     * Borrow the text scale for this draw and restore the UI scale after. */
    text_get_scale(&num, &den);
    text_set_scale(num * 3, den * 4);
    if (parent) {
        text_draw_max(x, y, parent, 1, primary, w);
        text_draw_max(x, y + text_wrap_line_height(1), it->name, 1,
                      t->text_dim, w);
    } else {
        text_draw_wrapped(x, y, w, 1, primary, it->name, 2);
    }
    text_set_scale(num, den);
}

void page_home_draw(App *a)
{
    const Theme *t = app_theme(a);
    Page *p = app_page(a);
    HomeSec secs[4];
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
        text_draw(UI_MARGIN, y + home_pad_top(a), s->label, 1,
                  focused ? t->accent : t->text_dim);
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
                uint16_t fill;
                if (cx > PORT_SCREEN_W || cx + cw < 0) continue;
                fill = (focused && j == p->focus) ? t->accent : t->panel_hi;
                if (focused && j == p->focus) {
                    int pulse = ui_focus_pulse(40, 36);
                    port_rect_alpha(cx - 2, cy - 2, cw + 4, ch + 4,
                                    t->accent, pulse);
                }
                ui_round_rect(cx, cy, cw, ch, 3,
                              (focused && j == p->focus) ? t->selection
                                                         : t->panel);
                ui_gradient_round(cx + 1, cy + 1, cw - 2, ch - 2, 2,
                                  (focused && j == p->focus)
                                      ? ui_mix(t->accent, 0xFFFF, 1, 5)
                                      : ui_mix(t->panel_hi, 0xFFFF, 1, 10),
                                  fill);
                ax = cx + 8;
                {
                    char label[40];
                    text_ellipsize(label, sizeof(label), it->name, cw - 34, 1);
                    text_draw(ax, cy + 6, label, 1,
                              (focused && j == p->focus) ? t->on_accent : t->text);
                }
                port_rect(cx + 2, cy + 5, 4, 18,
                          (focused && j == p->focus) ? t->on_accent : t->accent_dim);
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
    HomeSec secs[4];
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
