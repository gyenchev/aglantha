/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app_internal.h"
#include "base/config.h"
#include "port/port.h"

#define REPEAT_DELAY_MS 380
#define REPEAT_RATE_MS 110
#define ANALOG_DELAY_MS 350
#define ANALOG_RATE_MS 150

void app_input(App *a, const PortInput *in)
{
    uint32_t now = port_now_ms();
    PfKey dir = PFK_COUNT;
    Page *p = app_page(a);
    int i;
    if (!p) return;

    if (a->confirm_active) {
        if (in->pressed & PFK_BIT(PFK_CROSS)) {
            app_confirm_action(a);
        } else if (in->pressed & PFK_BIT(PFK_CIRCLE)) {
            a->confirm_active = 0;
            a->confirm_action = APP_CONFIRM_NONE;
        }
        return;
    }

    if (in->pressed & PFK_BIT(PFK_UP)) dir = PFK_UP;
    else if (in->pressed & PFK_BIT(PFK_DOWN)) dir = PFK_DOWN;
    else if (in->pressed & PFK_BIT(PFK_LEFT)) dir = PFK_LEFT;
    else if (in->pressed & PFK_BIT(PFK_RIGHT)) dir = PFK_RIGHT;
    else if (in->held & PFK_BIT(PFK_UP)) dir = PFK_UP;
    else if (in->held & PFK_BIT(PFK_DOWN)) dir = PFK_DOWN;
    else if (in->held & PFK_BIT(PFK_LEFT)) dir = PFK_LEFT;
    else if (in->held & PFK_BIT(PFK_RIGHT)) dir = PFK_RIGHT;

    if (in->analog_y < -55) dir = PFK_UP;
    else if (in->analog_y > 55) dir = PFK_DOWN;
    else if (in->analog_x < -55) dir = PFK_LEFT;
    else if (in->analog_x > 55) dir = PFK_RIGHT;

    if (dir != PFK_COUNT) {
        if ((int)dir != a->held_dir) {
            a->held_dir = (int)dir;
            a->repeat_at = now + REPEAT_DELAY_MS;
            a->analog_at = now + ANALOG_DELAY_MS;
            switch (p->id) {
            case PAGE_HOME: page_home_input(a, dir); break;
            case PAGE_LIBRARY: page_library_input(a, dir); break;
            case PAGE_DETAIL: page_detail_input(a, dir); break;
            case PAGE_PLAYER: page_player_input(a, dir); break;
            case PAGE_SETTINGS: page_settings_input(a, dir); break;
            case PAGE_DIAGNOSTICS: page_diag_input(a, dir); break;
            case PAGE_VPN: page_vpn_input(a, dir); break;
            case PAGE_NOW_PLAYING: page_now_playing_input(a, dir); break;
            case PAGE_CONNECT: page_connect_input(a, dir); break;
            case PAGE_SEARCH: page_search_input(a, dir); break;
            case PAGE_UPDATE: page_update_input(a, dir); break;
            default: break;
            }
        } else if ((in->analog_x || in->analog_y) && p->id != PAGE_PLAYER) {
            if ((int32_t)(now - a->analog_at) >= 0) {
                a->analog_at = now + ANALOG_RATE_MS;
                switch (p->id) {
                case PAGE_HOME: page_home_input(a, dir); break;
                case PAGE_LIBRARY: page_library_input(a, dir); break;
                case PAGE_DETAIL: page_detail_input(a, dir); break;
                case PAGE_PLAYER: page_player_input(a, dir); break;
                case PAGE_SETTINGS: page_settings_input(a, dir); break;
                case PAGE_DIAGNOSTICS: page_diag_input(a, dir); break;
                case PAGE_VPN: page_vpn_input(a, dir); break;
                case PAGE_NOW_PLAYING: page_now_playing_input(a, dir); break;
                case PAGE_CONNECT: page_connect_input(a, dir); break;
                case PAGE_SEARCH: page_search_input(a, dir); break;
                case PAGE_UPDATE: page_update_input(a, dir); break;
                default: break;
                }
            }
        } else if (p->id != PAGE_PLAYER && (int32_t)(now - a->repeat_at) >= 0) {
            a->repeat_at = now + REPEAT_RATE_MS;
            switch (p->id) {
            case PAGE_HOME: page_home_input(a, dir); break;
            case PAGE_LIBRARY: page_library_input(a, dir); break;
            case PAGE_DETAIL: page_detail_input(a, dir); break;
            case PAGE_PLAYER: page_player_input(a, dir); break;
            case PAGE_SETTINGS: page_settings_input(a, dir); break;
            case PAGE_DIAGNOSTICS: page_diag_input(a, dir); break;
            case PAGE_VPN: page_vpn_input(a, dir); break;
            case PAGE_NOW_PLAYING: page_now_playing_input(a, dir); break;
            case PAGE_CONNECT: page_connect_input(a, dir); break;
            case PAGE_SEARCH: page_search_input(a, dir); break;
            case PAGE_UPDATE: page_update_input(a, dir); break;
            default: break;
            }
        }
    } else {
        a->held_dir = -1;
    }

    for (i = 0; i < (int)PFK_COUNT; i++) {
        PfKey k = (PfKey)i;
        int is_dir = k == PFK_UP || k == PFK_DOWN || k == PFK_LEFT || k == PFK_RIGHT;
        if (is_dir) continue;
        if (!(in->pressed & PFK_BIT(k))) continue;
        if (k == PFK_SELECT) {
            if (p->id == PAGE_PLAYER) { page_player_input(a, k); continue; }
            if (p->id == PAGE_NOW_PLAYING) { app_pop(a); continue; }
            if (app_music_active(a)) { app_music_open_now(a); continue; }
            if (p->id == PAGE_VPN && p->vpn_modal) {
                p->vpn_modal = 0;
                continue;
            }
            if (p->id == PAGE_SETTINGS || p->id == PAGE_DIAGNOSTICS ||
                p->id == PAGE_VPN || p->id == PAGE_UPDATE) app_pop(a);
            else if (p->id != PAGE_CONNECT) {
                Page *sp = app_push(a, PAGE_SETTINGS, "Settings");
                app_enter_page(a, sp);
            }
            continue;
        }
        if (k == PFK_START) {
            if (p->id == PAGE_PLAYER) { page_player_input(a, k); continue; }
            if (p->id == PAGE_SEARCH) { page_search_input(a, k); continue; }
            if (p->id == PAGE_LIBRARY) {
                page_library_start(a);
            } else if (p->id != PAGE_CONNECT) {
                app_open_search(a);
            }
            continue;
        }
        if (k == PFK_CIRCLE) {
            if (p->id == PAGE_PLAYER && a->video_osd) {
                page_player_input(a, k);
                continue;
            }
            if (p->id == PAGE_VPN && p->vpn_modal) { p->vpn_modal = 0; continue; }
            if (p->desc_open) { p->desc_open = 0; continue; }
            if (p->desc_focus) { p->desc_focus = 0; continue; }
            if (p->lyrics_open) { p->lyrics_open = 0; continue; }
            if (p->menu) { p->menu = 0; continue; }
            if (p->id == PAGE_HOME || p->id == PAGE_CONNECT) {
                /* Home root stays; the connect screen is the fallback. */
            } else {
                app_pop(a);
            }
            continue;
        }
        switch (p->id) {
        case PAGE_HOME: page_home_input(a, k); break;
        case PAGE_LIBRARY: page_library_input(a, k); break;
        case PAGE_DETAIL: page_detail_input(a, k); break;
        case PAGE_PLAYER: page_player_input(a, k); break;
        case PAGE_SETTINGS: page_settings_input(a, k); break;
        case PAGE_DIAGNOSTICS: page_diag_input(a, k); break;
        case PAGE_VPN: page_vpn_input(a, k); break;
        case PAGE_NOW_PLAYING: page_now_playing_input(a, k); break;
        case PAGE_CONNECT: page_connect_input(a, k); break;
        case PAGE_SEARCH: page_search_input(a, k); break;
        case PAGE_UPDATE: page_update_input(a, k); break;
        default: break;
        }
    }
}
