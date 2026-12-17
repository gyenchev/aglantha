/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app_internal.h"
#include "base/config.h"
#include "port/port.h"

#define REPEAT_DELAY_MS 380
#define ANALOG_DELAY_MS 350
#define ANALOG_RATE_MS 150

static int page_refreshes(PageId id)
{
    return id == PAGE_HOME || id == PAGE_LIBRARY ||
           id == PAGE_DETAIL || id == PAGE_SEARCH;
}

static void dispatch_key(App *a, Page *p, PfKey key)
{
    switch (p->id) {
    case PAGE_HOME: page_home_input(a, key); break;
    case PAGE_LIBRARY: page_library_input(a, key); break;
    case PAGE_DETAIL: page_detail_input(a, key); break;
    case PAGE_PLAYER: page_player_input(a, key); break;
    case PAGE_SETTINGS: page_settings_input(a, key); break;
    case PAGE_DIAGNOSTICS: page_diag_input(a, key); break;
    case PAGE_VPN: page_vpn_input(a, key); break;
    case PAGE_NOW_PLAYING: page_now_playing_input(a, key); break;
    case PAGE_CONNECT: page_connect_input(a, key); break;
    case PAGE_SEARCH: page_search_input(a, key); break;
    case PAGE_UPDATE: page_update_input(a, key); break;
    case PAGE_UPDATE_NOTES: page_update_notes_input(a, key); break;
    default: break;
    }
}

void app_input(App *a, const PortInput *in)
{
    uint32_t now = port_now_ms();
    PfKey dir = PFK_COUNT;
    Page *p = app_page(a);
    int i;
    int lr_refresh;
    if (!p) return;

    if (a->confirm_active) {
        if (in->pressed & PFK_BIT(PFK_CROSS)) {
            app_confirm_action(a);
        } else if (in->pressed & PFK_BIT(PFK_CIRCLE)) {
            a->confirm_active = 0;
            a->confirm_action = APP_CONFIRM_NONE;
        }
        a->held_dir = -1;
        a->held_aux = -1;
        return;
    }

    lr_refresh = page_refreshes(p->id) &&
                 (in->held & (PFK_BIT(PFK_L) | PFK_BIT(PFK_R))) ==
                     (PFK_BIT(PFK_L) | PFK_BIT(PFK_R));
    if (lr_refresh) {
        if (!a->refresh_latch) {
            a->refresh_latch = 1;
            app_refresh_page(a);
        }
    } else {
        a->refresh_latch = 0;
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
            dispatch_key(a, p, dir);
        } else if ((in->analog_x || in->analog_y) && p->id != PAGE_PLAYER) {
            if ((int32_t)(now - a->analog_at) >= 0) {
                a->analog_at = now + ANALOG_RATE_MS;
                dispatch_key(a, p, dir);
            }
        } else if (a->cfg.button_repeat_ms > 0 &&
                   (int32_t)(now - a->repeat_at) >= 0) {
            a->repeat_at = now + a->cfg.button_repeat_ms;
            dispatch_key(a, p, dir);
        }
    } else {
        a->held_dir = -1;
    }

    for (i = 0; i < (int)PFK_COUNT; i++) {
        PfKey k = (PfKey)i;
        int is_dir = k == PFK_UP || k == PFK_DOWN || k == PFK_LEFT || k == PFK_RIGHT;
        if (is_dir) continue;
        if (!(in->pressed & PFK_BIT(k))) continue;
        if (lr_refresh && (k == PFK_L || k == PFK_R)) continue;
        if (k == PFK_SELECT) {
            if (p->id == PAGE_SETTINGS && a->settings_lib_menu) {
                a->settings_lib_menu = 0;
                continue;
            }
            if (p->id == PAGE_PLAYER) { page_player_input(a, k); continue; }
            if (p->id == PAGE_NOW_PLAYING) { app_pop(a); continue; }
            if (app_music_active(a)) { app_music_open_now(a); continue; }
            if (p->id == PAGE_VPN && p->vpn_modal) {
                p->vpn_modal = 0;
                continue;
            }
            if (p->id == PAGE_SETTINGS || p->id == PAGE_DIAGNOSTICS ||
                p->id == PAGE_VPN || p->id == PAGE_UPDATE ||
                p->id == PAGE_UPDATE_NOTES) app_pop(a);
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
            if (p->id == PAGE_SETTINGS && a->settings_lib_menu) {
                a->settings_lib_menu = 0;
                continue;
            }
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
        dispatch_key(a, p, k);
    }

    /* The shoulders are navigation keys too.  The loop above handles their
     * first press; repeat them while held outside the player, where a held
     * seek has its own repeat. */
    {
        PfKey key = PFK_COUNT;
        if (p->id != PAGE_PLAYER && !lr_refresh) {
            if (in->held & PFK_BIT(PFK_L)) key = PFK_L;
            else if (in->held & PFK_BIT(PFK_R)) key = PFK_R;
        }
        if (key != PFK_COUNT) {
            if ((int)key != a->held_aux) {
                a->held_aux = (int)key;
                a->aux_repeat_at = now + REPEAT_DELAY_MS;
            } else if (a->cfg.button_repeat_ms > 0 &&
                       (int32_t)(now - a->aux_repeat_at) >= 0) {
                a->aux_repeat_at = now + a->cfg.button_repeat_ms;
                dispatch_key(a, p, key);
            }
        } else {
            a->held_aux = -1;
        }
    }
}
