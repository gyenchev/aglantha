/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Settings -> Software update: GitHub releases, version list, staged download
 * and the manual fallback if the CFW launch does not start. */
#include "page/page.h"
#include "view/metrics.h"
#include "view/widget.h"
#include "view/buttons.h"
#include "view/font.h"
#include "base/log.h"
#include "base/config.h"
#include "port/port.h"

#define UPDATE_GAP 6
#define UPDATE_LIST_W 220

static int update_line_h(void)
{
    int lh = text_line_height(1);
    return lh > 12 ? lh : 12;
}

void page_update_enter(App *a)
{
    Page *p = app_page(a);
    if (p) {
        p->focus = 0;
        p->scroll = 0;
        p->notes_key = 0;
        p->desc_scroll = 0;
    }
    app_update_check(a);
}

static const PfUpdateRelease *update_release_at(App *a, int index)
{
    int i = index;
    if (a->update_list.count <= 0) return NULL;
    if (i < 0) i = 0;
    if (i >= a->update_list.count) i = a->update_list.count - 1;
    return &a->update_list.releases[i];
}

static const PfUpdateRelease *update_selected(App *a)
{
    Page *p = app_page(a);
    return update_release_at(a, p ? p->focus : 0);
}

/* Fullscreen notes keep the selected release index in the new page. */
static const PfUpdateRelease *update_notes_release(App *a)
{
    Page *p = app_page(a);
    return update_release_at(a, p ? p->detail_focus : 0);
}

static void open_notes(App *a, Page *from)
{
    Page *p;
    if (!a || !from || a->update_state != LOADED ||
        a->update_list.count <= 0)
        return;
    p = app_push(a, PAGE_UPDATE_NOTES, "Release notes");
    if (!p || p == from) return;
    p->detail_focus = from->focus;
    p->desc_scroll = 0;
    app_enter_page(a, p);
}

static void draw_details(App *a, const Theme *t, int x, int y, int w, int h,
                         int lh)
{
    const PfUpdateRelease *rel = update_selected(a);
    char line[220], size[32];
    int notes_y, visible, max_scroll, notes_lh;

    ui_panel(t, x, y, w, h, t->panel, t->accent_dim);
    if (!rel) {
        text_draw_max(x + 8, y + 6, "No stable releases found", 1, t->text_dim,
                      w - 16);
        text_draw_wrapped(x + 8, y + 6 + lh, w - 16, 1, t->text_faint,
                          "GitHub returned no stable release with an "
                          "EBOOT.PBP asset.", 3);
        return;
    }

    pf_format_size(size, sizeof(size), rel->size);
    if (app_page(a) && app_page(a)->focus == 0)
        snprintf(line, sizeof(line), "Latest %s", rel->tag);
    else
        pf_strlcpy(line, rel->tag, sizeof(line));
    text_draw_max(x + 8, y + 5, line, 1, t->accent, w - 16);
    if (rel->name[0])
        text_draw_max(x + 8, y + 5 + lh, rel->name, 1, t->text, w - 16);

    if (rel->date[0])
        snprintf(line, sizeof(line), "%s  %s", rel->date, size);
    else
        pf_strlcpy(line, size, sizeof(line));
    text_draw_max(x + 8, y + 5 + lh * 2, line, 1, t->text_dim, w - 16);

    if (pf_version_compare(rel->version, PF_VERSION) > 0)
        text_draw_max(x + 8, y + 5 + lh * 3, "Newer than installed", 1,
                      t->good, w - 16);
    else if (pf_version_compare(rel->version, PF_VERSION) < 0)
        text_draw_max(x + 8, y + 5 + lh * 3, "Older than installed", 1,
                      t->text_faint, w - 16);
    else
        text_draw_max(x + 8, y + 5 + lh * 3, "This build", 1, t->text_dim,
                      w - 16);

    notes_y = y + 5 + lh * 4 + 2;
    port_rect(x + 8, notes_y - 3, w - 16, 1, t->panel_hi);
    notes_lh = text_wrap_line_height(1);
    visible = (y + h - notes_y - 2) / notes_lh;
    if (visible < 1) visible = 1;
    max_scroll = text_wrap_count_notes(w - 16, 1, rel->notes) - visible;
    if (max_scroll < 0) max_scroll = 0;
    if (app_page(a) && app_page(a)->desc_scroll > max_scroll)
        app_page(a)->desc_scroll = max_scroll;
    if (app_page(a) && app_page(a)->desc_scroll < 0)
        app_page(a)->desc_scroll = 0;
    if (rel->notes[0])
        text_draw_wrapped_notes_from(x + 8, notes_y, w - 16, 1, t->text,
                                     rel->notes,
                                     app_page(a) ? app_page(a)->desc_scroll : 0,
                                     visible);
    else
        text_draw_max(x + 8, notes_y, "No release notes supplied.", 1,
                      t->text_faint, w - 16);
}

static int update_row_h(void)
{
    int lh = update_line_h();
    return lh + 5;
}

static void draw_version_list(App *a, const Theme *t, int x, int y, int w,
                              int h)
{
    Page *p = app_page(a);
    int rh = update_row_h();
    int lh = update_line_h();
    int first, visible, i;
    char line[96], size[24];

    ui_panel(t, x, y, w, h, t->panel, t->panel_hi);
    text_draw(x + 6, y + 3, "Releases", 1, t->text_dim);
    y += lh + 4;
    h -= lh + 4;
    visible = h / rh;
    if (visible < 1) visible = 1;
    if (!p) return;
    if (p->focus < 0) p->focus = 0;
    if (p->focus >= a->update_list.count)
        p->focus = a->update_list.count > 0 ? a->update_list.count - 1 : 0;
    first = p->focus - visible / 2;
    if (first > a->update_list.count - visible)
        first = a->update_list.count - visible;
    if (first < 0) first = 0;
    p->scroll = first;

    for (i = 0; i < visible && first + i < a->update_list.count; i++) {
        const PfUpdateRelease *rel = &a->update_list.releases[first + i];
        int ry = y + i * rh;
        int focused = first + i == p->focus;
        if (focused)
            ui_row_focus(t, x + 2, ry, w - 4, rh, 1);
        pf_format_size(size, sizeof(size), rel->size);
        snprintf(line, sizeof(line), "%s", rel->tag);
        text_draw_max(x + 6, ry + 3, line, 1, focused ? t->text : t->text_dim,
                      50);
        text_draw_max(x + 56, ry + 3, rel->date, 1, t->text_faint, 84);
        text_draw_max(x + w - 54, ry + 3, size, 1, t->text_faint, 48);
    }
    ui_scrollbar(t, x + w - 3, y, h, first, a->update_list.count, visible);
}

static void draw_message(App *a, const Theme *t, int x, int y, int w, int h,
                         int lh)
{
    if (a->update_state == LOADING) {
        ui_panel(t, x, y, w, h, t->panel, t->accent_dim);
        ui_spinner(t, x + w / 2, y + 22, (int)(a->frame_no % 16));
        text_draw_center(x, y + 42, w, "Checking GitHub for releases...", 1,
                         t->text);
        text_draw_center(x, y + 42 + lh, w, "Installed " PF_VERSION, 1,
                         t->text_dim);
    } else if (a->update_state == ERROR) {
        ui_panel(t, x, y, w, h, t->panel, t->bad);
        text_draw(x + 8, y + 5, "Update check failed", 1, t->bad);
        text_draw_wrapped(x + 8, y + 5 + lh, w - 16, 1, t->text,
                          a->update_err[0] ? a->update_err
                                           : "GitHub could not be reached.",
                          4);
        text_draw(x + 8, y + h - lh - 3,
                  UI_BTN_SQUARE " Check again  " UI_BTN_CIRCLE " Back", 1,
                  t->text_dim);
    } else {
        ui_panel(t, x, y, w, h, t->panel, t->accent_dim);
        text_draw(x + 8, y + 5, "No stable releases", 1, t->text_dim);
        text_draw_wrapped(x + 8, y + 5 + lh, w - 16, 1, t->text_faint,
                          "The repository returned no stable release with "
                          "an EBOOT.PBP asset. Try again later.", 3);
    }
}

static void draw_download(App *a, const Theme *t, int lh)
{
    int w = PORT_SCREEN_W - 80;
    int h = 92;
    int x = (PORT_SCREEN_W - w) / 2;
    int y = (PORT_SCREEN_H - h) / 2;
    char line[160];
    int pct;

    ui_dim(t);
    ui_panel(t, x, y, w, h, t->bg_alt, t->accent);
    if (a->update_dl_state == 1 && a->update_dl_phase == 2) {
        pct = a->update_install_pct;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        snprintf(line, sizeof(line), "Installing %s... %d%%",
                 a->update_version[0] ? a->update_version : "the update",
                 pct);
        text_draw_max(x + 14, y + 12, line, 1, t->text, w - 28);
        ui_progress(t, x + 14, y + 12 + lh + 6, w - 28, 10, pct);
        text_draw_max(x + 14, y + 12 + lh * 2 + 12,
                      pct >= 100 ? "Finishing install..."
                                 : "Unpacking update files...",
                      1, t->text_dim, w - 28);
        text_draw_max(x + 14, y + h - lh - 4,
                      "Keep the console on; the update installs itself.", 1,
                      t->text_faint, w - 28);
    } else if (a->update_dl_state == 1) {
        pct = a->update_dl_total > 0
                  ? (int)(a->update_dl_bytes * 100ul / a->update_dl_total)
                  : 0;
        if (pct > 100) pct = 100;
        snprintf(line, sizeof(line), "Downloading %s... %d%%",
                 a->update_version[0] ? a->update_version : "the update",
                 pct);
        text_draw_max(x + 14, y + 12, line, 1, t->text, w - 28);
        ui_progress(t, x + 14, y + 12 + lh + 6, w - 28, 10, pct);
        snprintf(line, sizeof(line), "%lu KB of %lu KB",
                 a->update_dl_bytes / 1024ul,
                 a->update_dl_total / 1024ul);
        text_draw_max(x + 14, y + 12 + lh * 2 + 12, line, 1, t->text_dim,
                      w - 28);
        text_draw_max(x + 14, y + h - lh - 4,
                      "Keep the console on; the update installs itself.", 1,
                      t->text_faint, w - 28);
    } else if (a->update_dl_state == 2) {
        int remaining = (int32_t)(a->update_launch_at - port_now_ms());
        int elapsed, secs;
        if (remaining < 0) remaining = 0;
        secs = (remaining + 999) / 1000;
        if (secs < 1) secs = 1;
        elapsed = APP_UPDATE_LAUNCH_DELAY_MS - remaining;
        if (elapsed < 0) elapsed = 0;
        if (elapsed > APP_UPDATE_LAUNCH_DELAY_MS)
            elapsed = APP_UPDATE_LAUNCH_DELAY_MS;
        pct = elapsed * 100 / APP_UPDATE_LAUNCH_DELAY_MS;
        snprintf(line, sizeof(line), "Update ready - restarting in %d s...",
                 secs);
        text_draw_max(x + 14, y + 12, line, 1, t->good, w - 28);
        ui_progress(t, x + 14, y + 12 + lh + 6, w - 28, 10, pct);
        text_draw_wrapped(x + 14, y + 12 + lh * 2 + 12, w - 28, 1,
                          t->text_dim,
                          "The new build starts from the staging folder and "
                          "replaces EBOOT.PBP. Aglantha will restart.", 2);
    } else {
        text_draw_max(x + 14, y + 10, "Update could not start", 1, t->bad,
                      w - 28);
        text_draw_wrapped(x + 14, y + 10 + lh, w - 28, 1, t->text,
                          a->update_err, 3);
        text_draw_max(x + 14, y + h - lh - 4,
                      UI_BTN_CROSS " Retry  " UI_BTN_CIRCLE " Back", 1,
                      t->text_dim, w - 28);
    }
}

void page_update_notes_enter(App *a)
{
    Page *p = app_page(a);
    if (p) p->desc_scroll = 0;
}

void page_update_notes_draw(App *a)
{
    const Theme *t = app_theme(a);
    Page *p = app_page(a);
    const PfUpdateRelease *rel = update_notes_release(a);
    char line[180], size[32];
    int lh = text_line_height(1);
    int wrap_lh = text_wrap_line_height(1);
    int top = ui_metrics()->body_y + 2;
    int bottom = PORT_SCREEN_H - ui_metrics()->footer_h - 2;
    int x = UI_MARGIN, y = top;
    int w = PORT_SCREEN_W - UI_MARGIN * 2;
    int h = bottom - top;
    int pad = 10;
    int text_x = x + pad, text_y;
    int text_w = w - pad * 2;
    int visible, total, max_scroll;

    ui_header(t, "Release notes", rel ? rel->tag : "");
    ui_panel(t, x, y, w, h, t->panel, t->accent_dim);
    if (!rel) {
        text_draw(x + pad, y + 8, "No stable release selected", 1,
                  t->text_dim);
        ui_footer2(t, "", UI_BTN_CIRCLE " Back");
        return;
    }
    pf_format_size(size, sizeof(size), rel->size);
    snprintf(line, sizeof(line), "%s  %s", rel->tag, rel->name);
    text_draw_max(text_x, y + 7, line, 1, t->accent, text_w);
    if (rel->date[0])
        snprintf(line, sizeof(line), "%s  %s", rel->date, size);
    else
        pf_strlcpy(line, size, sizeof(line));
    text_draw_max(text_x, y + 7 + lh, line, 1, t->text_dim, text_w);

    text_y = y + 7 + lh * 2 + 5;
    port_rect(text_x, text_y - 3, text_w, 1, t->panel_hi);
    visible = (y + h - text_y - 8) / wrap_lh;
    if (visible < 1) visible = 1;
    total = text_wrap_count_notes(text_w, 1, rel->notes);
    max_scroll = total - visible;
    if (max_scroll < 0) max_scroll = 0;
    if (p) {
        if (p->desc_scroll > max_scroll) p->desc_scroll = max_scroll;
        if (p->desc_scroll < 0) p->desc_scroll = 0;
    }
    if (rel->notes[0])
        text_draw_wrapped_notes_from(text_x, text_y, text_w, 1, t->text,
                                     rel->notes, p ? p->desc_scroll : 0,
                                     visible);
    else
        text_draw_max(text_x, text_y, "No release notes supplied.", 1,
                      t->text_faint, text_w);
    if (max_scroll > 0)
        ui_scrollbar(t, x + w - 5, text_y, visible * wrap_lh,
                     p ? p->desc_scroll : 0, total, visible);
    ui_footer2(t, UI_BTN_UP UI_BTN_DOWN " Scroll", UI_BTN_CIRCLE " Back");
}

void page_update_notes_input(App *a, PfKey key)
{
    Page *p = app_page(a);
    if (!p) return;
    if (key == PFK_UP) {
        p->desc_scroll--;
    } else if (key == PFK_DOWN) {
        p->desc_scroll++;
    } else if (key == PFK_LEFT) {
        p->desc_scroll -= 5;
    } else if (key == PFK_RIGHT) {
        p->desc_scroll += 5;
    }
    if (p->desc_scroll < 0) p->desc_scroll = 0;
}

void page_update_draw(App *a)
{
    const Theme *t = app_theme(a);
    char right[64];
    int lh = update_line_h();
    int top = ui_metrics()->body_y + 2;
    int bottom = PORT_SCREEN_H - ui_metrics()->footer_h - 2;
    int left_w = PORT_SCREEN_W - UI_MARGIN * 2 - UPDATE_LIST_W - UPDATE_GAP;

    snprintf(right, sizeof(right), "installed %s", PF_VERSION);
    ui_header(t, "Software update", right);

    if (a->update_state == LOADED && a->update_list.count > 0) {
        draw_details(a, t, UI_MARGIN, top, left_w, bottom - top, lh);
        draw_version_list(a, t, UI_MARGIN + left_w + UPDATE_GAP, top,
                          UPDATE_LIST_W, bottom - top);
    } else {
        draw_message(a, t, UI_MARGIN, top, PORT_SCREEN_W - UI_MARGIN * 2,
                     bottom - top, lh);
    }

    if (a->update_dl_state != 0) draw_download(a, t, lh);

    if (a->update_state == LOADED && a->update_list.count > 0)
        ui_footer2(t, UI_BTN_CROSS " Install  " UI_BTN_SQUARE " Check again",
                   UI_BTN_L UI_BTN_R " Notes  " UI_BTN_CIRCLE " Back");
    else
        ui_footer2(t, UI_BTN_SQUARE " Check again", UI_BTN_CIRCLE " Back");
}

void page_update_input(App *a, PfKey key)
{
    Page *p = app_page(a);
    if (!p) return;

    if (a->update_dl_state == 1 || a->update_dl_state == 2) {
        if (key == PFK_CIRCLE) app_pop(a);
        return;
    }
    if (key == PFK_L || key == PFK_R) {
        uint32_t now = port_now_ms();
        if (p->notes_key && p->notes_key != (int)key &&
            (uint32_t)(now - p->notes_at) < 500u) {
            p->notes_key = 0;
            open_notes(a, p);
        } else {
            p->notes_key = (int)key;
            p->notes_at = now;
        }
        return;
    }
    p->notes_key = 0;
    if (key == PFK_UP) {
        if (p->focus > 0) p->focus--;
    } else if (key == PFK_DOWN) {
        if (p->focus + 1 < a->update_list.count) p->focus++;
    } else if (key == PFK_LEFT) {
        p->desc_scroll--;
        if (p->desc_scroll < 0) p->desc_scroll = 0;
    } else if (key == PFK_RIGHT) {
        p->desc_scroll++;
    } else if (key == PFK_SQUARE) {
        app_update_check(a);
    } else if (key == PFK_CROSS) {
        if (a->update_dl_state == 3) {
            app_update_install(a);
            return;
        }
        app_update_confirm(a);
    }
}
