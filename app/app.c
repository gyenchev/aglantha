/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app.h"
#include "page/page.h"
#include "app/app_internal.h"
#include "base/config.h"
#include "base/log.h"
#include "base/mem.h"
#include "io/net.h"
#include "jelly/api.h"
#include "port/port.h"
#include "view/buttons.h"
#include "view/font.h"
#include "view/icons.h"
#include "view/text.h"
#include "view/widget.h"

#include <stdlib.h>
#include <strings.h>

#define SAVE_INTERVAL_MS 500

/* Small always-on-top panel for performance checks.  Network speed is derived
 * from the transport byte counters once a second so the numbers stay stable. */
static void app_debug_overlay(App *a, const Theme *t)
{
    char line[96], memfree[24], used[24], cap[24], rx[24], tx[24];
    uint32_t now, freemem = 0, rx_b = 0, tx_b = 0;
    int x, y, w, lh, h;

    if (!a->cfg.debug_overlay) return;

    now = port_now_ms();
    pf_net_traffic(&rx_b, &tx_b);
    if (a->debug_rate_at == 0) {
        a->debug_rx_seen = rx_b;
        a->debug_tx_seen = tx_b;
        a->debug_rate_at = now ? now : 1;
    } else if ((uint32_t)(now - a->debug_rate_at) >= 1000) {
        uint32_t ms = now - a->debug_rate_at;
        a->debug_rx_bps = (uint32_t)((uint64_t)(uint32_t)(rx_b - a->debug_rx_seen) *
                                     1000u / ms);
        a->debug_tx_bps = (uint32_t)((uint64_t)(uint32_t)(tx_b - a->debug_tx_seen) *
                                     1000u / ms);
        a->debug_rx_seen = rx_b;
        a->debug_tx_seen = tx_b;
        a->debug_rate_at = now;
    }

    port_memory_info(&freemem, NULL);
    pf_format_size(memfree, sizeof(memfree), freemem);
    pf_format_size(used, sizeof(used), a->cache_used_bytes);
    pf_format_size(cap, sizeof(cap), a->cache_cap_bytes);
    pf_format_size(rx, sizeof(rx), a->debug_rx_bps);
    pf_format_size(tx, sizeof(tx), a->debug_tx_bps);

    lh = text_line_height(1);
    w = 190;
    h = lh * 5 + 7;
    x = PORT_SCREEN_W - w - 4;
    y = 4;
    port_rect_alpha(x, y, w, h, t->bg, 210);
    port_rect(x, y, w, 1, t->accent_dim);
    x += 6;
    y += 4;
    snprintf(line, sizeof(line), "FPS %d · %d ms", a->fps, a->frame_ms);
    text_draw_max(x, y, line, 1, t->accent, w - 12);
    snprintf(line, sizeof(line), "RAM %s free · heap %llu KB", memfree,
             pf_mem_stats().peak_bytes / 1024ull);
    text_draw_max(x, y + lh, line, 1, t->text_dim, w - 12);
    snprintf(line, sizeof(line), "cache %s / %s", used, cap);
    text_draw_max(x, y + lh * 2, line, 1, t->text_dim, w - 12);
    snprintf(line, sizeof(line), "RX %s/s · TX %s/s", rx, tx);
    text_draw_max(x, y + lh * 3, line, 1, t->good, w - 12);
    snprintf(line, sizeof(line), "CPU %d MHz · %u threads", port_cpu_mhz(),
             port_thread_count());
    text_draw_max(x, y + lh * 4, line, 1, t->text_dim, w - 12);
}

const Theme *app_theme(const App *a)
{
    return theme_get(a->cfg.theme);
}

/* Every queue is drained completely by its handler, so keeping the per-module
 * handlers in this order is the same as the old single loop. */
static void app_poll_worker(App *a)
{
    if (!a->worker) return;
    app_take_images(a);
    app_take_mark(a);
    app_take_session(a);
    app_take_errors(a);
    app_take_vpn_test(a);

    app_take_home(a);
    app_take_list(a);
    app_take_bandwidth(a);
    app_take_update(a);
    app_take_issue(a);
    app_take_search(a);
    app_take_playback(a);
    app_take_subtitle(a);
    app_take_extras(a);
    app_take_trickplay(a);
    app_take_video(a);
    app_take_play_next(a);
    app_take_detail(a);
    app_take_music(a);
    app_music_take(a);
    app_music_take_playlist(a);
    app_music_take_theme(a);
}

/* Joins a data-dir file name.  A result that does not fit is dropped (dst
 * emptied) so a truncated name is never opened; returns 0 in that case. */
static int app_join_path(char *dst, size_t cap, const char *dir, const char *name)
{
    if (pf_path_join(dst, cap, dir, name) < cap) return 1;
    dst[0] = 0;
    return 0;
}

PfResult app_init(App *a, const char *data_dir)
{
    char path[320] = "";
    char nick[64];
    int had_settings = 0;
    int paths_ok;
    int report_logs = 0;
    memset(a, 0, sizeof(*a));
    a->held_dir = -1;
    a->held_aux = -1;
    pf_strlcpy(a->data_dir, data_dir && data_dir[0] ? data_dir : port_data_dir(),
               sizeof(a->data_dir));
    port_fs_mkdir(a->data_dir);
    paths_ok = app_join_path(a->settings_path, sizeof(a->settings_path),
                             a->data_dir, "settings.txt");
    port_nickname(nick, sizeof(nick));
    settings_defaults(&a->cfg);
    if (settings_load(&a->cfg, a->settings_path) == PF_OK) {
        had_settings = 1;
    } else {
        settings_ensure_device_id(&a->cfg);
        if (!a->cfg.conn.device_name[0] || !strcmp(a->cfg.conn.device_name, "PSP")) {
            if (nick[0]) pf_strlcpy(a->cfg.conn.device_name, nick,
                                    sizeof(a->cfg.conn.device_name));
        }
        a->cfg.dirty = 1;
    }
    if (!a->cfg.conn.device_name[0]) pf_strlcpy(a->cfg.conn.device_name, "PSP",
                                                sizeof(a->cfg.conn.device_name));
    app_apply_ui_scale(a);
    port_net_set_preferred_profile(a->cfg.network_profile);
    {
        const char *wg = getenv("WIREGUARD_CONFIG");
        if (wg && *wg)
            pf_strlcpy(a->cfg.vpn_config_path, wg, sizeof(a->cfg.vpn_config_path));
        else if (!app_join_path(a->cfg.vpn_config_path,
                                sizeof(a->cfg.vpn_config_path),
                                a->data_dir, "wireguard.conf"))
            paths_ok = 0;
    }
    if (!app_join_path(path, sizeof(path), a->data_dir, "aglantha.log"))
        paths_ok = 0;
    /* A configured report token keeps a multi-run log, so a run that broke
     * the network can still be reported after a reconnect or restart. */
    report_logs = app_issue_token_configured(a);
    pf_log_init(path, a->cfg.logging || report_logs);
    pf_logf("Aglantha %s on %s (%s)", PF_VERSION, port_platform_name(),
            port_on_psp() ? "PSP" : "host");
    pf_logf("data dir: %s", a->data_dir);
    if (!paths_ok) pf_logf("warning: data dir too long, some paths were dropped");

    port_cpu_set(a->cfg.cpu_mhz);
    pf_logf("cpu: %d MHz", port_cpu_mhz());
    app_volume_init(a);
    /* The release zip may carry fonts or other loose files.  Apply them
     * before FreeType opens the faces, and remember whether the package was
     * complete so the EBOOT swap can be skipped if it was not. */
    a->update_files_ok = 1;
    {
        char update_detail[200];
        PfResult ur = pf_update_apply_files(a->data_dir, update_detail,
                                            sizeof(update_detail));
        if (ur != PF_OK) {
            a->update_files_ok = 0;
            pf_logf("update: package files failed: %s", update_detail);
        } else if (update_detail[0]) {
            pf_logf("update: %s", update_detail);
        }
    }
    font_init();
    if (a->cfg.ui_font[0] &&
        pf_streq_ci(a->cfg.ui_font, font_default_name())) {
        /* Normalize an explicit default filename back to the bundled row. */
        a->cfg.ui_font[0] = 0;
        a->cfg.dirty = 1;
    }
    if (a->cfg.ui_font[0] && font_select(a->cfg.ui_font) != 0) {
        /* A removed or macOS metadata face must not leave the UI with a
         * selected name it can no longer render. */
        pf_logf("font: selected face unavailable; using the default");
        a->cfg.ui_font[0] = 0;
        a->cfg.dirty = 1;
    }
    ui_icons_init();
    a->startup_wifi_pending = port_on_psp() && a->cfg.network_profile == 0;
    a->startup_wifi_waiting = a->startup_wifi_pending;
    a->startup_wifi_at = port_now_ms() + 500u;
    if (a->cfg.network_profile > 0)
        pf_logf("net: startup profile %d (network dialog skipped)",
                a->cfg.network_profile);
    app_issue_import_token(a);
    if (!pf_log_enabled() && app_issue_token_configured(a)) {
        pf_log_set_enabled(1);
        pf_logf("report: log history enabled");
    }
    a->worker = nw_start(&a->cfg, &a->poster_px[0][0], a->backdrop_px);
    if (!a->worker) {
        pf_logf("fatal: network worker could not start");
        return PF_E_MEM;
    }
    port_set_suspend_hook(app_suspend_hook, a);
    {
        uint32_t freemem = 0, maxblock = 0;
        char memsum[160];
        port_memory_info(&freemem, &maxblock);
        port_mem_summary(memsum, sizeof(memsum));
        pf_logf("memory: free %u KB, largest %u KB, static %u KB, "
                "heap %llu KB, %s",
                (unsigned)(freemem / 1024), (unsigned)(maxblock / 1024),
                (unsigned)(port_mem_static_bytes() / 1024),
                pf_mem_stats().peak_bytes / 1024ull, memsum);
    }
    a->home_state = LOAD_IDLE;
    a->list_state = LOAD_IDLE;
    a->detail_state = LOAD_IDLE;
    a->auth_state = LOAD_IDLE;
    a->last_save_ms = port_now_ms();
    a->last_net_poll = port_now_ms();
    a->last_ping_ms = port_now_ms();
    a->fps_start_ms = port_now_ms();
    a->run = 1;

    if (!had_settings && !a->cfg.conn.host[0] && !getenv("AGLANTHA_NO_AUTOCONN")) {
        char f1[320] = "";
        const char *files[4];
        const char *source = NULL;
        PfConnConfig c;
        int n = 0;
        if (app_join_path(f1, sizeof(f1), a->data_dir, "jellyfin.txt"))
            files[n++] = f1;
        files[n++] = "run/jellyfin.txt";
        files[n++] = ".jellyfin";
        files[n++] = "jellyfin.txt";
        if (pf_conn_load_auto(&c, files, n, &source) == PF_OK) {
            a->cfg.conn = c;
            if (!a->cfg.conn.device_name[0])
                pf_strlcpy(a->cfg.conn.device_name, nick, sizeof(a->cfg.conn.device_name));
            a->cfg.dirty = 1;
            pf_logf("connection file loaded: %s", source ? source : "?");
            app_save_settings(a);
        }
    }

    if (!a->cfg.conn.host[0]) {
        Page *p = app_push(a, PAGE_CONNECT, "Connect");
        p->load = LOAD_IDLE;
        a->connect_focus = 0;
        app_enter_page(a, p);
    } else {
        Page *p;
        /* A booting console is not on Wi-Fi yet.  Do not ask Jellyfin and then
         * show its failure: wait for the link and start the first request from
         * app_net_poll, which also kicks APCTL on the first frame. */
        if (!a->startup_wifi_pending &&
            port_net_state() != PORT_NET_CONNECTED)
            app_net_wait_start(a);
        p = app_push(a, PAGE_HOME, "Home");
        app_enter_page(a, p);
        if (!a->startup_wifi_pending && !a->net_waiting) {
            if (a->cfg.token[0]) app_load_home(a);
            else app_sign_in(a);
        }
    }
    pf_logf("boot: %s, server=%s:%d", had_settings ? "settings loaded" : "first run",
            a->cfg.conn.host, a->cfg.conn.port);
    return PF_OK;
}

void app_shutdown(App *a)
{
    uint32_t freemem = 0, maxblock = 0;
    char memsum[160];
    if (!a) return;
    port_memory_info(&freemem, &maxblock);
    port_mem_summary(memsum, sizeof(memsum));
    pf_logf("memory at exit: free %u KB, largest %u KB, static %u KB, "
            "heap peak %llu KB, %s",
            (unsigned)(freemem / 1024), (unsigned)(maxblock / 1024),
            (unsigned)(port_mem_static_bytes() / 1024),
            pf_mem_stats().peak_bytes / 1024ull, memsum);
    pf_logf("exit: saving settings");
    pf_log_flush();
    app_save_settings(a);
    pf_logf("exit: stopping video");
    pf_log_flush();
    app_music_stop(a);
    app_stop_video(a);
    port_set_suspend_hook(NULL, NULL);
    if (a->worker) nw_wait_reports(a->worker, 1500);
    /* Only now may the process die: the PSP exit callback leaves for the XMB
     * the moment port_exit_saved() runs, so the stop report above has to be
     * queued and flushed first or Jellyfin keeps the item in Now Playing until
     * its own idle timer clears it. */
    port_exit_saved();
    if (a->worker) {
        pf_logf("exit: stopping worker");
        pf_log_flush();
        nw_stop(a->worker);
        a->worker = NULL;
        pf_logf("exit: worker %s", port_thread_count() ? "still running" : "stopped");
        pf_log_flush();
    }
    port_cpu_restore();
    pf_logf("cpu: restored %d MHz", port_cpu_mhz());
    font_shutdown();
    pf_logf("shutdown");
    pf_log_close();
    port_cpu_restore();
}

void app_frame(App *a, const PortInput *in)
{
    const Theme *t = app_theme(a);
    Page *p;
    uint32_t start = port_now_us();
    PortInput empty;
    int frame = (int)a->frame_no;

    memset(&empty, 0, sizeof(empty));
    a->frame_start_us = start;
    a->frame_no++;

    if (port_wants_quit()) {
        pf_logf("exit requested by system");
        a->quit_after_save = 1;
    }
    if (a->quit_after_save) {
        a->run = 0;
        return;
    }
    app_poll_worker(a);
    /* The staged build commits the EBOOT swap once the first home screen has
     * been drawn, so a crash before this point leaves the old EBOOT intact. */
    if (!a->update_commit_done && a->frame_no >= 2) {
        a->update_commit_done = 1;
        app_update_boot_commit(a);
    }
    app_update_tick(a);
    a->buffer_valid = a->worker &&
        nw_buffer_range(a->worker, &a->buffer_start_ticks,
                        &a->buffer_end_ticks);
    a->ram_buffer_ms = a->worker ? nw_ram_buffer_ms(a->worker) : 0;
    a->cache_used_bytes = 0;
    a->cache_cap_bytes = 0;
    if (a->worker)
        nw_cache_usage(a->worker, &a->cache_used_bytes, &a->cache_cap_bytes);
    app_report_tick(a);
    app_autoplay_tick(a);
    app_update_segment(a);
    app_adaptive_check(a);
    app_suspend_check(a);
    app_net_poll(a);

    if (a->startup_wifi_pending && port_on_psp() &&
        (int32_t)(port_now_ms() - a->startup_wifi_at) >= 0) {
        a->startup_wifi_pending = 0;
        a->startup_wifi_waiting = 1;
        if (!port_wlan_switch_on()) {
            a->startup_wifi_off = 1;
            app_toast(a, "WLAN switch is off. Turn it on, then select Network.", 1);
        } else if (port_netconf_open() == PF_OK) {
            a->netconf_active = 1;
        } else {
            app_toast(a, "Could not open Wi-Fi selection dialog", 1);
        }
    }
    if (a->startup_wifi_waiting && !a->netconf_active) {
        if (!port_wlan_switch_on()) {
            a->startup_wifi_off = 1;
            a->startup_wifi_selected = 0;
        } else if (a->startup_wifi_off ||
                   (!a->startup_wifi_selected && in &&
                    (in->pressed & PFK_BIT(PFK_CROSS)))) {
            a->startup_wifi_off = 0;
            if (port_netconf_open() == PF_OK) {
                a->netconf_active = 1;
            } else {
                app_toast(a, "Could not open Wi-Fi selection dialog", 1);
            }
        }
    }
    if (a->netconf_prompt && !a->netconf_active && port_on_psp()) {
        Page *np = app_page(a);
        if (np && np->id == PAGE_CONNECT) {
            a->netconf_prompt = 0;
            if (port_netconf_open() == PF_OK) a->netconf_active = 1;
        }
    }
    app_startup_wifi_tick(a);
    if (a->netconf_disconnect_pending) {
        if (port_net_state() == PORT_NET_DOWN) {
            a->netconf_disconnect_pending = 0;
            if (port_netconf_open() == PF_OK) {
                a->netconf_active = 1;
            } else {
                app_netconf_restore(a);
                app_toast(a, "Could not open the Wi-Fi dialog", 1);
            }
        } else if ((int32_t)(port_now_ms() - a->netconf_disconnect_at) >= 0) {
            a->netconf_disconnect_pending = 0;
            app_netconf_restore(a);
            app_toast(a, "Wi-Fi did not disconnect", 1);
        }
    }
    if (a->netconf_active) {
        int r;
        /* NetConf draws over a GU frame; advance its shutdown through NONE. */
        port_gfx_begin();
        port_clear(t->bg);
        port_gfx_finish();
        r = port_netconf_poll();
        if (r != 0) {
            a->netconf_active = 0;
            if (r == 1) {
                int restored;
                a->netconf_save_profile = 1;
                restored = app_netconf_restore(a);
                if (restored) {
                    /* The old link is coming back; app_net_poll retries. */
                } else if (a->startup_wifi_waiting) {
                    if (port_net_init() == PF_OK) {
                        if (port_net_state() == PORT_NET_DOWN) {
                            a->startup_wifi_selected = 0;
                            app_toast(a, "Choose a Wi-Fi connection to continue", 1);
                        } else {
                            char wifi[64], msg[128];
                            a->startup_wifi_selected = 1;
                            if (port_net_connection_name(wifi, sizeof(wifi)))
                                snprintf(msg, sizeof(msg),
                                         "Connecting to %s...", wifi);
                            else
                                pf_strlcpy(msg, "Connecting to Wi-Fi...",
                                           sizeof(msg));
                            app_toast(a, msg, 0);
                        }
                    } else {
                        a->startup_wifi_selected = 0;
                        app_toast(a, "Could not initialize Wi-Fi", 1);
                    }
                } else {
                    app_toast(a, "Network settings updated", 0);
                    app_retry_current(a);
                }
            } else if (r < 0) {
                /* The utility aborted before the dialog reached the screen. */
                app_netconf_restore(a);
                app_toast(a, "Could not open the Wi-Fi dialog", 1);
            }
        }
        port_gfx_present();
        port_sleep_ms(16);
    } else if (a->osk_active) {
        /* The OSK draws through GU like the Wi-Fi dialog: clear the back
         * buffer, finish the list, let the utility draw, then swap. */
        port_gfx_begin();
        port_clear(t->bg);
        port_gfx_finish();
        app_poll_osk(a);
        port_gfx_present();
        port_sleep_ms(16);
    } else {
        if (!a->startup_wifi_pending && !a->startup_wifi_waiting) {
            a->seek_held = in ? (in->held & (PFK_BIT(PFK_LEFT) |
                                PFK_BIT(PFK_RIGHT) | PFK_BIT(PFK_L) |
                                PFK_BIT(PFK_R))) : 0;
            if (in && (in->analog_x < -55 || in->analog_x > 55))
                a->seek_held |= PFK_BIT(PFK_LEFT) | PFK_BIT(PFK_RIGHT);
            app_input(a, in ? in : &empty);
        }
        app_start_pending_seek(a);
        if (app_page(a) && app_page(a)->id == PAGE_PLAYER)
            page_player_tick(a);
        app_music_tick(a);
        app_volume_tick(a);
        app_upload_textures(a);
        port_gfx_begin();
        p = app_page(a);
        /* A running film paints every pixel itself, so the shared backdrop
         * and status chip would only be overdrawn. */
        if (!(p && p->id == PAGE_PLAYER && a->video_state == 2)) {
            port_clear(t->bg);
            ui_background(t, frame);
            ui_status_vpn(a->vpn_enabled ? (a->vpn_up ? 2 : (a->vpn_error ? 3 : 1)) : 0);
            ui_status_offline(a->net_down);
        }
        a->loading_shown = 0;
        if (p) {
            switch (p->id) {
            case PAGE_HOME: page_home_draw(a); break;
            case PAGE_LIBRARY: page_library_draw(a); break;
            case PAGE_DETAIL: page_detail_draw(a); break;
            case PAGE_PLAYER: page_player_draw(a); break;
            case PAGE_SETTINGS: page_settings_draw(a); break;
            case PAGE_DIAGNOSTICS: page_diag_draw(a); break;
            case PAGE_VPN: page_vpn_draw(a); break;
            case PAGE_NOW_PLAYING: page_now_playing_draw(a); break;
            case PAGE_CONNECT: page_connect_draw(a); break;
            case PAGE_SEARCH: page_search_draw(a); break;
            case PAGE_UPDATE: page_update_draw(a); break;
            case PAGE_UPDATE_NOTES: page_update_notes_draw(a); break;
            default: break;
            }
            app_music_draw_bar(a, t);
        }
        {
            int pct = ui_anim_pct(a->page_anim_at, 160);
            if (pct < 100)
                port_rect_alpha(0, 0, PORT_SCREEN_W, PORT_SCREEN_H, t->bg,
                                (uint8_t)((100 - pct) * 170 / 100));
        }
        if (a->confirm_active) app_confirm_draw(a, t);
        if ((int32_t)(port_now_ms() - a->toast_until) < 0 && a->toast[0]) {
            ui_toast(t, a->toast, a->toast_bad);
        } else {
            a->toast[0] = 0;
        }
        if ((a->net_down || (a->vpn_enabled && !a->vpn_up)) &&
            p && p->id == PAGE_PLAYER && a->video_state == 2)
            ui_link_lost(t);
        if (a->auth_state == LOADING && !a->loading_shown) {
            int w = 220;
            int y = PORT_SCREEN_H - UI_FOOTER_H - 28;
            ui_panel(t, (PORT_SCREEN_W - w) / 2, y, w, 22,
                     t->panel_hi, t->accent);
            text_draw_center((PORT_SCREEN_W - w) / 2, y + 3, w,
                             "Signing in...", 1, t->text);
        }
        if (a->startup_wifi_pending || a->startup_wifi_waiting)
            app_startup_wifi_draw(a, t);
        app_debug_overlay(a, t);
        app_volume_draw(a, t);
        port_gfx_end();
    }

    {
        uint32_t now = port_now_ms();
        if (a->cfg.dirty && (int32_t)(now - a->last_save_ms) > SAVE_INTERVAL_MS) {
            app_save_settings(a);
            a->last_save_ms = now;
        }
        a->fps_frames++;
        if (pf_deadline_reached(a->fps_start_ms, now, 1000)) {
            /* Keep the live number for the diagnostics page; do not write it
             * to the Memory Stick every second.  An idle app must not touch
             * the card just because logging is enabled. */
            a->fps = a->fps_frames;
            a->fps_frames = 0;
            a->fps_start_ms = now;
        }
    }
    {
        uint32_t elapsed = pf_elapsed_us(start, port_now_us());
        a->frame_ms = (int)(elapsed / 1000u);
        if (a->frame_ms > a->frame_ms_max) a->frame_ms_max = a->frame_ms;
    }
    (void)frame;
    (void)empty;
}
