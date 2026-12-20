/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "page/page.h"
#include "view/metrics.h"
#include "view/widget.h"
#include "view/buttons.h"
#include "view/font.h"
#include "base/log.h"
#include "base/mem.h"
#include "jelly/playback.h"
#include "port/port.h"

void page_diag_enter(App *a)
{
    a->diag_scroll = 0;
    a->diag_max_scroll = 0;
    a->diag_follow = 1;
}

void page_diag_draw(App *a)
{
    const Theme *t = app_theme(a);
    Page *p = app_page(a);
    NwStats st;
    char line[220];
    char logbuf[4096];
    char *lines[200];
    int nlines = 0, i, y;
    int lh, log_lh;
    uint32_t freemem = 0, maxblock = 0;
    char memfree[32], memmax[32], memstatic[32], memsum[200];

    if (!p) return;
    ui_header(t, "Diagnostics", port_platform_name());
    memset(&st, 0, sizeof(st));
    if (a->worker) nw_get_stats(a->worker, &st);
    port_memory_info(&freemem, &maxblock);
    pf_format_size(memfree, sizeof(memfree), freemem);
    pf_format_size(memmax, sizeof(memmax), maxblock);
    pf_format_size(memstatic, sizeof(memstatic), port_mem_static_bytes());
    port_mem_summary(memsum, sizeof(memsum));

    if (a->cfg.ui_size >= 2) { lh = 12; log_lh = 12; }
    else if (a->cfg.ui_size == 1) { lh = 14; log_lh = 14; }
    else { lh = 16; log_lh = 16; }
    y = ui_metrics()->body_y + 2;
    {
        char size1[32], size2[32];
        pf_format_size(size1, sizeof(size1), st.cache_bytes);
        pf_format_size(size2, sizeof(size2), st.cache_max);
        snprintf(line, sizeof(line), "Aglantha %s · %s · CPU %d MHz",
                 PF_VERSION, port_platform_name(), port_cpu_mhz());
        text_draw_max(UI_MARGIN, y, line, 1, t->text, PORT_SCREEN_W - 20); y += lh;
        snprintf(line, sizeof(line),
                 "Unofficial homebrew · not affiliated with Jellyfin or Sony");
        text_draw_max(UI_MARGIN, y, line, 1, t->text_faint, PORT_SCREEN_W - 20);
        y += lh;
        snprintf(line, sizeof(line), "Frame %d ms (max %d) · %d FPS · threads %u",
                 a->frame_ms, a->frame_ms_max, a->fps, port_thread_count());
        text_draw_max(UI_MARGIN, y, line, 1, t->text_dim, PORT_SCREEN_W - 20); y += lh;
        snprintf(line, sizeof(line), "RAM free %s (largest %s) · heap peak %llu KB",
                 memfree, memmax, pf_mem_stats().peak_bytes / 1024ull);
        text_draw_max(UI_MARGIN, y, line, 1, t->text_dim, PORT_SCREEN_W - 20); y += lh;
        snprintf(line, sizeof(line), "Static %s · %s", memstatic, memsum);
        text_draw_max(UI_MARGIN, y, line, 1, t->text_dim, PORT_SCREEN_W - 20); y += lh;
        snprintf(line, sizeof(line), "Poster cache %s / %s · %d entries · %d hits · %d misses",
                 size1, size2, st.cache_entries, st.cache_hits, st.cache_misses);
        text_draw_max(UI_MARGIN, y, line, 1, t->text_dim, PORT_SCREEN_W - 20); y += lh;
        snprintf(line, sizeof(line), "%s %s · %s:%d · user %s",
                 a->cfg.conn.server_name[0] ? a->cfg.conn.server_name : "Jellyfin",
                 a->cfg.server_version, a->cfg.conn.host, a->cfg.conn.port,
                 a->cfg.conn.user);
        text_draw_max(UI_MARGIN, y, line, 1, t->text_dim, PORT_SCREEN_W - 20); y += lh;
        snprintf(line, sizeof(line), "Decode calls %u · audio calls %u · playback %s",
                 port_decode_calls(), port_audio_calls(),
                 PF_PLAYBACK_AVAILABLE ? "available" : "disabled");
        text_draw_max(UI_MARGIN, y, line, 1, t->good, PORT_SCREEN_W - 20); y += lh;
        snprintf(line, sizeof(line), "VPN %s%s%s · %d peer(s) · requests %d · jobs %d",
                 st.vpn_enabled ? st.vpn_state : "off",
                 st.vpn_error[0] ? " · " : "",
                 st.vpn_error[0] ? st.vpn_error : "",
                 st.vpn.peer_count, st.pending, st.jobs_done);
        text_draw_max(UI_MARGIN, y, line, 1, t->text_dim, PORT_SCREEN_W - 20);
        y += lh + 2;
    }
    {
        char report[240];
        uint16_t color = t->text_dim;

        if (a->issue_state == 1) {
            snprintf(report, sizeof(report), "Report: sending to GitHub...");
        } else if (a->issue_state == 2) {
            if (a->issue_number > 0)
                snprintf(report, sizeof(report),
                         "Report: issue #%d created", a->issue_number);
            else
                pf_strlcpy(report, "Report: issue created", sizeof(report));
            color = t->good;
        } else if (a->issue_state == 3) {
            snprintf(report, sizeof(report), "Report: %s", a->issue_err);
            color = t->bad;
        } else {
            snprintf(report, sizeof(report),
                     UI_BTN_CROSS " Send this run's log to GitHub");
        }
        text_draw_max(UI_MARGIN, y, report, 1, color, PORT_SCREEN_W - 20);
        y += lh;
        if (a->issue_state == 2 && a->issue_url[0]) {
            text_draw_max(UI_MARGIN, y, a->issue_url, 1, t->text_faint,
                          PORT_SCREEN_W - 20);
            y += log_lh;
        }
        y += 2;
    }
    text_draw(UI_MARGIN, y, "Recent log", 1, t->accent); y += lh;

    pf_log_ring(logbuf, sizeof(logbuf) - 1);
    {
        char *s = logbuf;
        while (*s == '\n') s++;
        lines[nlines++] = s;
        for (; *s && nlines < (int)PF_ARRAY_LEN(lines); s++) {
            if (*s == '\n') {
                *s = 0;
                if (s[1]) lines[nlines++] = s + 1;
            }
        }
    }
    if (nlines > 0) {
        int visible = (PORT_SCREEN_H - ui_metrics()->footer_h - y) / log_lh;
        int max_scroll = PF_MAXV(0, nlines - visible);
        a->diag_max_scroll = max_scroll;
        if (a->diag_follow)
            a->diag_scroll = max_scroll;
        else if (a->diag_scroll > max_scroll)
            a->diag_scroll = max_scroll;
        if (a->diag_scroll < 0) a->diag_scroll = 0;
        if (!a->diag_follow && a->diag_scroll >= max_scroll)
            a->diag_follow = 1;
        for (i = 0; i < visible && a->diag_scroll + i < nlines; i++) {
            text_draw_max(UI_MARGIN, y + i * log_lh, lines[a->diag_scroll + i], 1,
                          t->text_faint, PORT_SCREEN_W - 20);
        }
    } else {
        a->diag_scroll = 0;
        a->diag_max_scroll = 0;
        a->diag_follow = 1;
    }
    ui_footer2(t, UI_BTN_UP UI_BTN_DOWN " Scroll  " UI_BTN_TRIANGLE " VPN  "
               UI_BTN_SQUARE " Cache  " UI_BTN_L " Logs",
               UI_BTN_CIRCLE " Back");
}

void page_diag_input(App *a, PfKey key)
{
    if (key == PFK_UP) {
        if (a->diag_follow) {
            a->diag_follow = 0;
            if (a->diag_scroll > 0) a->diag_scroll--;
        } else if (a->diag_scroll > 0) {
            a->diag_scroll--;
        }
    } else if (key == PFK_DOWN) {
        if (!a->diag_follow) {
            if (a->diag_scroll < a->diag_max_scroll) a->diag_scroll++;
            if (a->diag_scroll >= a->diag_max_scroll) a->diag_follow = 1;
        }
    } else if (key == PFK_SQUARE) {
        if (a->worker) nw_request_clear_cache(a->worker);
        app_toast(a, "Poster cache cleared", 0);
    } else if (key == PFK_TRIANGLE) {
        Page *vp = app_push(a, PAGE_VPN, "VPN");
        app_enter_page(a, vp);
    } else if (key == PFK_L) {
        app_confirm_clear_logs(a);
    } else if (key == PFK_CROSS) {
        app_begin_edit(a, APP_EDIT_REPORT);
    }
}
