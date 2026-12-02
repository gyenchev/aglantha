/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Software update page: installed version, manifest notes, download and the
 * "replace it after quitting" instruction.  The running EBOOT is never
 * replaced by the app. */
#include "page/page.h"
#include "view/metrics.h"
#include "view/widget.h"
#include "view/buttons.h"
#include "view/font.h"
#include "base/log.h"
#include "port/port.h"

#define UPDATE_TEXT_W (PORT_SCREEN_W - UI_MARGIN * 2 - 16)

static int update_line_h(void)
{
    int lh = text_line_height(1);
    return lh > 14 ? lh : 14;
}

void page_update_enter(App *a)
{
    Page *p = app_page(a);
    if (p) p->scroll = 0;
    app_update_check(a);
}

static void draw_status(App *a, const Theme *t, int y, int bottom, int lh)
{
    Page *p = app_page(a);
    char line[220];
    int h = bottom - y;
    int panel_h = h > 74 ? 74 : h;

    if (a->update_state == LOADING) {
        ui_panel(t, UI_MARGIN, y, PORT_SCREEN_W - UI_MARGIN * 2, panel_h,
                 t->panel, t->accent_dim);
        ui_spinner(t, PORT_SCREEN_W / 2, y + 20, (int)(a->frame_no % 16));
        text_draw_center(UI_MARGIN, y + 38, PORT_SCREEN_W - UI_MARGIN * 2,
                         "Checking for updates...", 1, t->text);
        snprintf(line, sizeof(line),
                 "Installed %s - the check runs on the worker", PF_VERSION);
        text_draw_center(UI_MARGIN, y + 56, PORT_SCREEN_W - UI_MARGIN * 2,
                         line, 1, t->text_dim);
        return;
    }

    if (a->update_state == ERROR) {
        ui_panel(t, UI_MARGIN, y, PORT_SCREEN_W - UI_MARGIN * 2, panel_h,
                 t->panel, t->bad);
        text_draw(UI_MARGIN + 8, y + 6, "Update check failed", 1, t->bad);
        text_draw_wrapped(UI_MARGIN + 8, y + 6 + lh, UPDATE_TEXT_W, 1, t->text,
                          a->update_err[0] ? a->update_err
                                           : "The update source could not be read.",
                          3);
        text_draw(UI_MARGIN + 8, y + panel_h - 16,
                  UI_BTN_SQUARE " Check again  " UI_BTN_CIRCLE " Back", 1,
                  t->text_dim);
        return;
    }

    if (!a->update_configured) {
        ui_panel(t, UI_MARGIN, y, PORT_SCREEN_W - UI_MARGIN * 2, panel_h,
                 t->panel, t->accent_dim);
        text_draw(UI_MARGIN + 8, y + 5, "No update source configured", 1,
                  t->accent);
        text_draw_wrapped(UI_MARGIN + 8, y + 5 + lh, UPDATE_TEXT_W, 1, t->text,
                          "Put update.txt next to EBOOT.PBP, or set "
                          "update_url=http://host/update.txt in settings.txt.",
                          3);
        text_draw(UI_MARGIN + 8, y + panel_h - 16,
                  "GitHub's HTTPS API is not reachable (no TLS)", 1,
                  t->text_faint);
        return;
    }

    if (!a->update_available) {
        ui_panel(t, UI_MARGIN, y, PORT_SCREEN_W - UI_MARGIN * 2, panel_h,
                 t->panel, t->good);
        text_draw(UI_MARGIN + 8, y + 6, "Aglantha is up to date", 1, t->good);
        snprintf(line, sizeof(line), "Installed %s - latest %s", PF_VERSION,
                 a->update.version[0] ? a->update.version : PF_VERSION);
        text_draw_max(UI_MARGIN + 8, y + 6 + lh, line, 1, t->text_dim,
                      UPDATE_TEXT_W);
        text_draw(UI_MARGIN + 8, y + panel_h - 16,
                  UI_BTN_SQUARE " Check again  " UI_BTN_CIRCLE " Back", 1,
                  t->text_dim);
        return;
    }

    /* A newer build is available: title, size and scrollable notes. */
    {
        int notes_y = y + 8 + lh * 2;
        int visible = (bottom - notes_y) / lh;
        int total, max_scroll, first;
        ui_panel(t, UI_MARGIN, y, PORT_SCREEN_W - UI_MARGIN * 2, h, t->panel,
                 t->good);
        snprintf(line, sizeof(line), "Version %s is available",
                 a->update.version);
        text_draw_max(UI_MARGIN + 8, y + 5, line, 1, t->good, UPDATE_TEXT_W);
        if (a->update.size)
            snprintf(line, sizeof(line), "Download %lu KB",
                     (unsigned long)(a->update.size / 1024ul));
        else
            pf_strlcpy(line, "Release notes", sizeof(line));
        text_draw_max(UI_MARGIN + 8, y + 5 + lh, line, 1, t->text_dim,
                      UPDATE_TEXT_W);

        total = text_wrap_count(UPDATE_TEXT_W, 1, a->update.notes);
        max_scroll = total > visible ? total - visible : 0;

        if (a->update_dl_state == 2) {
            snprintf(line, sizeof(line), "Saved %s",
                     a->update_dl_path[0]
                         ? pf_path_basename(a->update_dl_path)
                         : "the update file");
            text_draw_max(UI_MARGIN + 8, notes_y, line, 1, t->good,
                          UPDATE_TEXT_W);
            text_draw_wrapped(UI_MARGIN + 8, notes_y + lh, UPDATE_TEXT_W, 1,
                              t->text,
                              "Quit Aglantha, then replace EBOOT.PBP with "
                              "EBOOT.PBP.new (or extract the zip). Keep the "
                              "fonts folder.",
                              3);
        } else if (a->update_dl_state == 3) {
            text_draw(UI_MARGIN + 8, notes_y, "Download failed", 1, t->bad);
            text_draw_wrapped(UI_MARGIN + 8, notes_y + lh, UPDATE_TEXT_W, 1,
                              t->text, a->update_err, 2);
            text_draw(UI_MARGIN + 8, bottom - lh,
                      UI_BTN_CROSS " Try again  " UI_BTN_CIRCLE " Back", 1,
                      t->text_dim);
        } else if (a->update_dl_state == 1) {
            int pct = a->update_dl_total > 0
                ? a->update_dl_bytes * 100 / a->update_dl_total : 0;
            snprintf(line, sizeof(line), "Downloading... %d KB of %d KB",
                     a->update_dl_bytes / 1024, a->update_dl_total / 1024);
            text_draw_max(UI_MARGIN + 8, notes_y, line, 1, t->text,
                          UPDATE_TEXT_W);
            ui_progress(t, UI_MARGIN + 8, notes_y + lh, UPDATE_TEXT_W, 8,
                        PF_CLAMP(pct, 0, 100));
        } else {
            if (a->update.notes[0]) {
                first = p ? p->scroll : 0;
                if (first > max_scroll) first = max_scroll;
                if (first < 0) first = 0;
                if (p) p->scroll = first;
                text_draw_wrapped_from(UI_MARGIN + 8, notes_y, UPDATE_TEXT_W,
                                       1, t->text, a->update.notes, first,
                                       visible);
            } else {
                text_draw_wrapped(UI_MARGIN + 8, notes_y, UPDATE_TEXT_W, 1,
                                  t->text_dim, "No release notes supplied.", 2);
            }
            if (total > visible)
                text_draw(PORT_SCREEN_W - 62, y + 5,
                          UI_BTN_UP UI_BTN_DOWN " Scroll", 1, t->text_faint);
            text_draw(UI_MARGIN + 8, bottom - lh,
                      UI_BTN_CROSS " Download  " UI_BTN_CIRCLE " Back", 1,
                      t->text_dim);
        }
    }
}

void page_update_draw(App *a)
{
    const Theme *t = app_theme(a);
    char right[64];
    int lh = update_line_h();
    int y = ui_metrics()->body_y + 2;
    int bottom = PORT_SCREEN_H - ui_metrics()->footer_h - 2;

    snprintf(right, sizeof(right), "installed %s", PF_VERSION);
    ui_header(t, "Software update", right);
    text_draw_max(UI_MARGIN, y, "Aglantha checks a plain-HTTP manifest", 1,
                  t->text_dim, PORT_SCREEN_W - UI_MARGIN * 2);
    y += lh;
    if (a->update_state == LOADED && a->update_configured) {
        char src[220];
        snprintf(src, sizeof(src), "source: %s",
                 a->cfg.update_url[0] ? a->cfg.update_url : "update.txt");
        text_draw_max(UI_MARGIN, y, src, 1, t->text_faint,
                      PORT_SCREEN_W - UI_MARGIN * 2);
    }
    y += lh;
    draw_status(a, t, y, bottom, lh);

    if (a->update_available && a->update_dl_state == 0) {
        int by = bottom - 20;
        ui_button(t, UI_MARGIN, by, PORT_SCREEN_W - UI_MARGIN * 2, 18,
                  "Download and update", 1, 1);
    }
    ui_footer2(t, UI_BTN_SQUARE " Check again",
               a->update_available && a->update_dl_state == 0
                   ? UI_BTN_CROSS " Download  " UI_BTN_CIRCLE " Back"
                   : UI_BTN_CIRCLE " Back");
}

void page_update_input(App *a, PfKey key)
{
    Page *p = app_page(a);
    int lh = update_line_h();
    int visible = (PORT_SCREEN_H - ui_metrics()->footer_h - 2 -
                   (ui_metrics()->body_y + 2 + lh * 4)) / lh;
    if (!p) return;
    if (key == PFK_UP) {
        if (p->scroll > 0) p->scroll--;
    } else if (key == PFK_DOWN) {
        int total = text_wrap_count(UPDATE_TEXT_W, 1, a->update.notes);
        if (p->scroll < total - visible) p->scroll++;
    } else if (key == PFK_SQUARE) {
        app_update_check(a);
    } else if (key == PFK_CROSS) {
        if (!a->update_available) {
            app_toast(a, "No update is ready to download", 1);
            return;
        }
        if (a->update_dl_state == 1) {
            app_toast(a, "The download is still running", 0);
            return;
        }
        if (a->update_dl_state == 2) {
            app_toast(a, "The update is already saved; quit to install it", 0);
            return;
        }
        app_confirm_request(a, APP_CONFIRM_UPDATE, "Download update",
                            "Save the new build to the Memory Stick? "
                            "The running EBOOT is not replaced.");
    }
}
