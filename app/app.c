/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app.h"
#include "page/page.h"
#include "base/config.h"
#include "base/log.h"
#include "base/mem.h"
#include "jelly/api.h"
#include "port/port.h"
#include "view/buttons.h"
#include "view/font.h"
#include "view/icons.h"
#include "view/text.h"
#include "view/widget.h"

#include <stdlib.h>
#include <strings.h>

static void app_osk_start(App *a, int target);

#define REPEAT_DELAY_MS 380
#define REPEAT_RATE_MS 110
#define ANALOG_DELAY_MS 350
#define ANALOG_RATE_MS 150
#define SAVE_INTERVAL_MS 500
#define NET_POLL_MS 2000
#define KEEPALIVE_MS 10000

enum {
    OSK_NONE = 0,
    OSK_HOST,
    OSK_PORT,
    OSK_USER,
    OSK_PASSWORD,
    OSK_DEVICE,
    OSK_SEARCH
};

const char *app_page_name(PageId id)
{
    switch (id) {
    case PAGE_CONNECT: return "connect";
    case PAGE_HOME: return "home";
    case PAGE_LIBRARY: return "library";
    case PAGE_DETAIL: return "detail";
    case PAGE_PLAYER: return "player";
    case PAGE_SETTINGS: return "settings";
    case PAGE_DIAGNOSTICS: return "diagnostics";
    case PAGE_VPN: return "vpn";
    default: return "none";
    }
}

const Theme *app_theme(const App *a)
{
    return theme_get(a->cfg.theme);
}

Page *app_page(App *a)
{
    if (!a || a->depth <= 0) return NULL;
    return &a->pages[a->depth - 1];
}

static unsigned home_flags(const Settings *c)
{
    unsigned f = 0;
    if (c->home_libraries) f |= API_HOME_LIBS;
    if (c->home_resume) f |= API_HOME_RESUME;
    if (c->home_nextup) f |= API_HOME_NEXTUP;
    if (c->home_latest) f |= API_HOME_LATEST;
    return f;
}

void app_enter_page(App *a, Page *p)
{
    if (!a || !p) return;
    p->load = LOAD_IDLE;
    p->req = 0;
    p->err[0] = 0;
    p->menu = 0;
    p->scroll = 0;
    p->anim_from = 0;
    p->anim_offset = 0;
    p->fetch_keep = 0;
    a->page_anim_at = port_now_ms();
    ui_page_enter();
    switch (p->id) {
    case PAGE_CONNECT: page_connect_enter(a); break;
    case PAGE_HOME: page_home_enter(a); break;
    case PAGE_LIBRARY: page_library_enter(a); break;
    case PAGE_DETAIL: page_detail_enter(a); break;
    case PAGE_PLAYER: page_player_enter(a); break;
    case PAGE_SETTINGS: page_settings_enter(a); break;
    case PAGE_DIAGNOSTICS: page_diag_enter(a); break;
    case PAGE_VPN: page_vpn_enter(a); break;
    default: break;
    }
    pf_logf("nav: %s depth=%d", app_page_name(p->id), a->depth);
}

Page *app_push(App *a, PageId id, const char *title)
{
    Page *p;
    if (!a || a->depth >= APP_PAGE_MAX) return app_page(a);
    p = &a->pages[a->depth++];
    memset(p, 0, sizeof(*p));
    p->id = id;
    pf_strlcpy(p->title, title ? title : "", sizeof(p->title));
    p->audio_index = -1;
    p->sub_index = -1;
    return p;
}

/* a->detail is shared by every detail page.  Returning to a page whose item
 * is no longer loaded (series -> season -> back) has to fetch it again,
 * otherwise the page would draw the item we just came from. */
static void app_resume_detail(App *a, Page *p)
{
    if (!p || p->id != PAGE_DETAIL) return;
    if (a->detail.item.id[0] && !strcmp(a->detail.item.id, p->parent_id)) return;
    p->load = LOAD_IDLE;
    p->detail_zone = 0;
    p->desc_focus = 0;
    p->desc_open = 0;
    if (p->detail_type == PF_ITEM_SERIES) {
        app_load_seasons(a, p->parent_id);
        app_load_play_next(a, p->parent_id, p->detail_type);
    } else if (p->detail_type == PF_ITEM_SEASON) {
        app_load_episodes(a, p->parent_id);
        app_load_play_next(a, p->parent_id, p->detail_type);
    }
    app_load_detail(a);
}

static void app_stop_video(App *a);
static void app_begin_stream(App *a);
static void app_report_stop(App *a, int failed);

void app_pop(App *a)
{
    if (a->depth > 1) {
        if (app_page(a) && app_page(a)->id == PAGE_PLAYER) {
            app_stop_video(a);
            if (a->worker) nw_set_browse(a->worker, 1);
            /* Resume/played changed on the server; fetch it on return. */
            a->detail.item.id[0] = 0;
        }
        a->depth--;
        a->page_anim_at = port_now_ms();
        ui_page_enter();
        pf_logf("nav: back to %s", app_page_name(app_page(a)->id));
        app_resume_detail(a, app_page(a));
    }
}

void app_replace_bottom(App *a, PageId id)
{
    Page *p;
    a->depth = 0;
    p = app_push(a, id, id == PAGE_HOME ? "Home" : "");
    app_enter_page(a, p);
}

int app_next_req(App *a)
{
    a->req_counter++;
    if (a->req_counter <= 0) a->req_counter = 1;
    return a->req_counter;
}

void app_toast(App *a, const char *msg, int bad)
{
    if (!a) return;
    pf_strlcpy(a->toast, msg ? msg : "", sizeof(a->toast));
    a->toast_bad = bad ? 1 : 0;
    a->toast_until = port_now_ms() + APP_TOAST_MS;
    if (msg && bad) pf_logf("ui: %s", msg);
}

/* ------------------------------------------------------ confirm overlay */
enum {
    APP_CONFIRM_NONE = 0,
    APP_CONFIRM_NETCONF
};

#define NETCONF_DISCONNECT_MS 5000

static void app_confirm(App *a, int action, const char *title, const char *msg)
{
    a->confirm_active = 1;
    a->confirm_action = action;
    pf_strlcpy(a->confirm_title, title ? title : "", sizeof(a->confirm_title));
    pf_strlcpy(a->confirm_msg, msg ? msg : "", sizeof(a->confirm_msg));
}

static void app_confirm_draw(App *a, const Theme *t)
{
    int w = 300;
    int h = 132;
    int x = (PORT_SCREEN_W - w) / 2;
    int y = (PORT_SCREEN_H - h) / 2;
    int lh = text_line_height(1);
    ui_dim(t);
    ui_panel(t, x, y, w, h, t->bg_alt, t->accent);
    text_draw_center(x, y + 10, w, a->confirm_title, 1, t->accent);
    text_draw_wrapped_center(x + 16, y + 12 + lh, w - 32, 1, t->text,
                             a->confirm_msg, 3);
    text_draw_center(x, y + h - 20, w,
                     UI_BTN_CROSS " Yes   " UI_BTN_CIRCLE " No", 1,
                     t->text_dim);
}

/* The dialog was opened only after dropping the old link, so put the user
 * back on the profile that was active before unless the dialog connected
 * something new (or is still connecting).  Returns 1 when a reconnect was
 * started, so the caller can leave the retry to app_net_poll. */
static int app_netconf_restore(App *a)
{
    int prev = a->netconf_prev_profile;
    a->netconf_prev_profile = 0;
    if (prev <= 0) return 0;
    if (port_net_state() != PORT_NET_DOWN) return 0;
    if (port_net_connect_profile(prev) != PF_OK) return 0;
    pf_logf("net: restoring profile %d after the Wi-Fi dialog", prev);
    app_toast(a, "Restoring the previous Wi-Fi connection", 0);
    return 1;
}

static void app_confirm_action(App *a)
{
    int action = a->confirm_action;
    a->confirm_active = 0;
    a->confirm_action = APP_CONFIRM_NONE;
    switch (action) {
    case APP_CONFIRM_NETCONF:
        if (!port_wlan_switch_on()) {
            app_toast(a, "WLAN switch is off. Turn it on, then select Network.", 1);
            break;
        }
        a->netconf_prev_profile = port_net_current_profile(NULL, 0);
        if (port_net_disconnect() != PF_OK) {
            a->netconf_prev_profile = 0;
            app_toast(a, "Could not disconnect Wi-Fi", 1);
            break;
        }
        a->netconf_disconnect_pending = 1;
        a->netconf_disconnect_at = port_now_ms() + NETCONF_DISCONNECT_MS;
        break;
    default:
        break;
    }
}

void app_open_netconf(App *a)
{
    if (!a) return;
    if (!port_on_psp()) {
        app_toast(a, "Network dialog is only available on the PSP", 1);
        return;
    }
    if (port_net_state() != PORT_NET_DOWN) {
        app_confirm(a, APP_CONFIRM_NETCONF, "Wi-Fi settings",
                    "Disconnect Wi-Fi and open settings?");
        return;
    }
    if (port_netconf_open() == PF_OK) a->netconf_active = 1;
    else app_toast(a, "Could not open the Wi-Fi dialog", 1);
}

void app_save_settings(App *a)
{
    if (!a) return;
    if (!a->settings_path[0]) return;
    if (settings_save(&a->cfg, a->settings_path) != PF_OK)
        pf_logf("settings: save failed");
    else
        pf_logf("settings: saved");
}

void app_apply_ui_scale(App *a)
{
    if (!a) return;
    if (a->cfg.ui_size >= 2) text_set_scale(2, 3);
    else if (a->cfg.ui_size == 1) text_set_scale(4, 5);
    else text_set_scale(1, 1);
}

void app_apply_settings(App *a, int clear_auth)
{
    if (!a) return;
    app_apply_ui_scale(a);
    settings_ensure_device_id(&a->cfg);
    a->cfg.dirty = 1;
    port_cpu_set(a->cfg.cpu_mhz);
    port_net_set_preferred_profile(a->cfg.network_profile);
    pf_log_set_enabled(a->cfg.logging);
    if (a->worker) nw_set_config(a->worker, &a->cfg, clear_auth);
}

/* Playback owns the picture, so connection notices are skipped while it runs;
 * the player already shows a link-lost mark when the network drops. */
static int app_playback_active(const App *a)
{
    return a->video_state == 1 || a->video_state == 2;
}

void app_signal_network_ok(App *a)
{
    a->had_network = 1;
    if (a->net_down) {
        a->net_down = 0;
        pf_logf("net: connection restored");
        if (!app_playback_active(a))
            app_toast(a, "Network reconnected", 0);
    }
}

void app_suspend_resume(App *a)
{
    pf_logf("lifecycle: resumed");
    app_toast(a, "Resumed — reconnecting VPN", 0);
    app_report_progress(a);
    /* Sockets and NAT mappings do not survive suspend.  Reset the tunnel and
     * let the worker rebuild it without blocking the UI. */
    if (a->worker && a->cfg.vpn_enabled) nw_request_vpn_retry(a->worker);
    /* The worker reconnects Wi-Fi before the next request; never block the UI. */
    app_retry_current(a);
}

void app_load_home(App *a)
{
    Page *p = app_page(a);
    if (a->startup_wifi_pending || a->startup_wifi_waiting) return;
    if (!a->cfg.conn.host[0]) { app_go_connect(a, "Set up your Jellyfin server to begin."); return; }
    if (a->home_state == LOADING) return;
    if (!a->cfg.token[0]) {
        app_sign_in(a);
        return;
    }
    a->home_state = LOADING;
    a->home_req = app_next_req(a);
    if (a->worker) {
        nw_set_config(a->worker, &a->cfg, 0);
        nw_request_home(a->worker, a->home_req, home_flags(&a->cfg));
    }
    if (p && p->id == PAGE_HOME) p->load = LOADING;
    pf_logf("home: request %d (flags %u)", a->home_req, home_flags(&a->cfg));
}

void app_sign_in(App *a)
{
    if (a->startup_wifi_pending || a->startup_wifi_waiting) return;
    if (!a->cfg.conn.host[0]) {
        app_toast(a, "Enter a server address first", 1);
        return;
    }
    if (!a->worker) return;
    a->cfg.token[0] = 0;
    a->cfg.user_id[0] = 0;
    a->cfg.dirty = 1;
    a->auth_state = LOADING;
    a->auth_err[0] = 0;
    a->auth_req = app_next_req(a);
    nw_set_config(a->worker, &a->cfg, 1);
    nw_request_auth(a->worker, a->auth_req);
    pf_logf("auth: signing in to %s:%d as '%s'", a->cfg.conn.host, a->cfg.conn.port,
            a->cfg.conn.user);
}

void app_load_list(App *a)
{
    Page *p = app_page(a);
    if (!p || p->id != PAGE_LIBRARY) return;
    if (p->load == LOADING) return;
    if (!p->fetch_keep) p->fetch_start = p->start;
    p->load = LOADING;
    p->req = app_next_req(a);
    a->list_state = LOADING;
    a->list_req = p->req;
    if (!a->worker) return;
    nw_set_config(a->worker, &a->cfg, 0);
    nw_request_list(a->worker, p->req, p->parent_id, p->recursive, p->include,
                    p->query, p->fetch_start, PF_LIST_ITEMS, a->cfg.sort_mode,
                    a->cfg.filter_mode);
    pf_logf("list: req %d parent %s start %d", p->req, p->parent_id,
            p->fetch_start);
}

/* Loads a different slice of the library without moving the viewport.  The
 * caller has already set scroll/focus; the result is accepted only when it
 * still covers the visible items. */
void app_load_list_window(App *a, int start)
{
    Page *p = app_page(a);
    if (!p || p->id != PAGE_LIBRARY) return;
    if (p->load == LOADING) return;
    if (start < 0) start = 0;
    p->fetch_start = start;
    p->fetch_keep = 1;
    app_load_list(a);
}

void app_load_detail(App *a)
{
    Page *p = app_page(a);
    if (!p || p->id != PAGE_DETAIL) return;
    if (p->load == LOADING) return;
    if (!p->parent_id[0]) return;
    if (strcmp(a->detail.item.id, p->parent_id))
        memset(&a->detail, 0, sizeof(a->detail));
    p->load = LOADING;
    p->req = app_next_req(a);
    a->detail_state = LOADING;
    a->detail_req = p->req;
    if (!a->worker) return;
    nw_set_config(a->worker, &a->cfg, 0);
    nw_request_detail(a->worker, p->req, p->parent_id);
    pf_logf("detail: req %d item %s", p->req, p->parent_id);
}

void app_load_seasons(App *a, const char *series_id)
{
    if (!a || !series_id || !series_id[0]) return;
    a->season_count = 0;
    a->season_state = LOADING;
    a->season_req = app_next_req(a);
    if (!a->worker) return;
    nw_set_config(a->worker, &a->cfg, 0);
    nw_request_list(a->worker, a->season_req, series_id, 0, "Season", NULL, 0,
                    PF_SEASON_ITEMS, API_SORT_INDEX, PF_FILTER_ALL);
    pf_logf("seasons: req %d series %s", a->season_req, series_id);
}

void app_load_episodes(App *a, const char *season_id)
{
    if (!a || !season_id || !season_id[0]) return;
    a->episode_count = 0;
    a->episode_state = LOADING;
    a->episode_req = app_next_req(a);
    if (!a->worker) return;
    nw_set_config(a->worker, &a->cfg, 0);
    nw_request_list(a->worker, a->episode_req, season_id, 0, "Episode", NULL, 0,
                    PF_EPISODE_ITEMS, API_SORT_INDEX, PF_FILTER_ALL);
    pf_logf("episodes: req %d season %s", a->episode_req, season_id);
}

void app_load_play_next(App *a, const char *item_id, int item_type)
{
    if (!a || !item_id || !item_id[0]) return;
    a->play_next_ok = 0;
    item_clear(&a->play_next);
    a->play_next_state = LOADING;
    a->play_next_req = app_next_req(a);
    if (!a->worker) return;
    nw_set_config(a->worker, &a->cfg, 0);
    nw_request_play_next(a->worker, a->play_next_req, item_id, item_type);
    pf_logf("play next: req %d item %s", a->play_next_req, item_id);
}

void app_play_next(App *a)
{
    if (!a) return;
    if (a->play_next_state == LOADING) return;
    if (!a->play_next_ok) {
        app_toast(a, "Nothing to play next", 1);
        return;
    }
    app_open_player(a, &a->play_next);
}

void app_mark(App *a, const Item *item, int favorite, int value)
{
    Page *p = app_page(a);
    if (!a->worker || !item || !item->id[0]) return;
    a->mark_req = app_next_req(a);
    nw_set_config(a->worker, &a->cfg, 0);
    nw_request_mark(a->worker, a->mark_req, item->id, favorite, value);
    pf_logf("mark: %s %s=%d", item->id, favorite ? "favorite" : "played", value);
    (void)p;
}

static void app_update_item(App *a, const char *id, int played, int favorite,
                            long long position)
{
    int i;
    if (!id) return;
    if (a->detail.item.id[0] && !strcmp(a->detail.item.id, id)) {
        if (played >= 0) a->detail.item.played = (uint8_t)played;
        if (favorite >= 0) a->detail.item.favorite = (uint8_t)favorite;
        if (position >= 0) a->detail.item.position_ticks = position;
    }
    for (i = 0; i < a->home.resume_count; i++)
        if (!strcmp(a->home.resume[i].id, id)) {
            if (played >= 0) a->home.resume[i].played = (uint8_t)played;
            if (favorite >= 0) a->home.resume[i].favorite = (uint8_t)favorite;
            if (position >= 0) a->home.resume[i].position_ticks = position;
        }
    for (i = 0; i < a->home.nextup_count; i++)
        if (!strcmp(a->home.nextup[i].id, id)) {
            if (played >= 0) a->home.nextup[i].played = (uint8_t)played;
            if (favorite >= 0) a->home.nextup[i].favorite = (uint8_t)favorite;
            if (position >= 0) a->home.nextup[i].position_ticks = position;
        }
    for (i = 0; i < a->home.latest_count; i++)
        if (!strcmp(a->home.latest[i].id, id)) {
            if (played >= 0) a->home.latest[i].played = (uint8_t)played;
            if (favorite >= 0) a->home.latest[i].favorite = (uint8_t)favorite;
            if (position >= 0) a->home.latest[i].position_ticks = position;
        }
    /* Jellyfin cascades a show/season played state to its children; mirror
     * that in the rows on screen. */
    if (played >= 0 && a->detail.item.id[0] && !strcmp(a->detail.item.id, id)) {
        if (a->detail.item.type == PF_ITEM_SEASON) {
            for (i = 0; i < a->episode_count; i++)
                a->episodes[i].played = (uint8_t)played;
        } else if (a->detail.item.type == PF_ITEM_SERIES) {
            for (i = 0; i < a->season_count; i++)
                a->seasons[i].played = (uint8_t)played;
        }
    }
    for (i = 0; i < a->season_count; i++)
        if (!strcmp(a->seasons[i].id, id)) {
            if (played >= 0) a->seasons[i].played = (uint8_t)played;
            if (favorite >= 0) a->seasons[i].favorite = (uint8_t)favorite;
        }
    for (i = 0; i < a->episode_count; i++)
        if (!strcmp(a->episodes[i].id, id)) {
            if (played >= 0) a->episodes[i].played = (uint8_t)played;
            if (favorite >= 0) a->episodes[i].favorite = (uint8_t)favorite;
            if (position >= 0) a->episodes[i].position_ticks = position;
        }
    for (i = 0; i < a->list.count; i++)
        if (!strcmp(a->list.items[i].id, id)) {
            if (played >= 0) a->list.items[i].played = (uint8_t)played;
            if (favorite >= 0) a->list.items[i].favorite = (uint8_t)favorite;
            if (position >= 0) a->list.items[i].position_ticks = position;
        }
}

void app_handle_error(App *a, const NwError *e)
{
    Page *p = app_page(a);
    pf_logf("worker error (%d) req %d: %s", e->kind, e->req, e->msg);
    if (strstr(e->msg, "Session expired") || strstr(e->msg, "Not signed in")) {
        app_go_connect(a, e->msg);
        return;
    }
    switch (e->kind) {
    case NW_JOB_HOME:
        if (e->req == a->home_req) {
            if (a->vpn_home_retry_pending && a->vpn_enabled && a->vpn_up &&
                p && p->id == PAGE_HOME) {
                a->vpn_home_retry_pending = 0;
                a->home_state = LOAD_IDLE;
                if (p) p->load = LOAD_IDLE;
                pf_logf("home: retry after VPN connected");
                app_load_home(a);
                break;
            }
            a->home_state = ERROR;
            if (p) pf_strlcpy(p->err, e->msg, sizeof(p->err));
            app_toast(a, e->msg, 1);
        }
        break;
    case NW_JOB_LIST:
        if (e->req == a->season_req) {
            a->season_state = ERROR;
            app_toast(a, e->msg, 1);
        } else if (e->req == a->episode_req) {
            a->episode_state = ERROR;
            app_toast(a, e->msg, 1);
        } else if (p && p->id == PAGE_LIBRARY && e->req == p->req) {
            p->load = ERROR;
            pf_strlcpy(p->err, e->msg, sizeof(p->err));
        }
        break;
    case NW_JOB_PLAY_NEXT:
        if (e->req == a->play_next_req) {
            a->play_next_state = ERROR;
            app_toast(a, e->msg, 1);
        }
        break;
    case NW_JOB_PLAYBACK:
        if (e->req == a->playback_req) {
            app_report_stop(a, 1);
            a->playback_state = ERROR;
            a->video_state = 4;
            pf_strlcpy(a->status, e->msg, sizeof(a->status));
        }
        break;
    case NW_JOB_SUBTITLE:
        if (a->subtitle_pending && e->req == a->subtitle_req) {
            a->subtitle_pending = 0;
            a->subtitle_loaded = 0;
            a->subtitle_index = -1;
            pf_subtitle_free(&a->subtitle);
            pf_logf("subtitles: local fetch failed: %s", e->msg);
            app_toast(a, "Subtitles unavailable", 1);
            if (a->video_state != 2) app_begin_stream(a);
        }
        break;
    case NW_JOB_STREAM:
        if (e->req == a->video_req) {
            if (a->video_state == 2)
                a->report_position = app_video_position_ticks(a);
            app_report_stop(a, 1);
            a->video_state = 4;
            a->video_seeking = 0;
            a->video_seek_pending = 0;
            pf_strlcpy(a->video_err, e->msg, sizeof(a->video_err));
        }
        break;
    case NW_JOB_DETAIL:
        if (p && p->id == PAGE_DETAIL && e->req == p->req) {
            p->load = ERROR;
            pf_strlcpy(p->err, e->msg, sizeof(p->err));
        }
        break;
    case NW_JOB_AUTH:
        if (e->req == a->auth_req) {
            a->auth_state = ERROR;
            pf_strlcpy(a->auth_err, e->msg, sizeof(a->auth_err));
            if (p && p->id == PAGE_CONNECT) {
                p->load = ERROR;
            } else if (p && p->id == PAGE_SETTINGS) {
                app_toast(a, e->msg, 1);
            } else {
                app_go_connect(a, e->msg);
            }
        }
        break;
    default:
        app_toast(a, e->msg, 1);
        break;
    }
}

static void app_handle_session(App *a, const NwSessionEvent *ev)
{
    Page *p = app_page(a);
    if (!ev->ok) {
        a->auth_state = ERROR;
        pf_strlcpy(a->auth_err, ev->err, sizeof(a->auth_err));
        if (p && p->id == PAGE_CONNECT) p->load = ERROR;
        else if (p && p->id == PAGE_SETTINGS) app_toast(a, ev->err[0] ? ev->err : "Sign-in failed", 1);
        else app_go_connect(a, ev->err[0] ? ev->err : "Sign-in failed");
        return;
    }
    pf_strlcpy(a->cfg.token, ev->token, sizeof(a->cfg.token));
    pf_strlcpy(a->cfg.user_id, ev->user_id, sizeof(a->cfg.user_id));
    pf_strlcpy(a->cfg.conn.server_name, ev->server_name, sizeof(a->cfg.conn.server_name));
    pf_strlcpy(a->cfg.server_version, ev->server_version, sizeof(a->cfg.server_version));
    if (ev->user[0]) pf_strlcpy(a->cfg.conn.user, ev->user, sizeof(a->cfg.conn.user));
    a->cfg.conn.server_name[0] = 0;
    pf_strlcpy(a->cfg.conn.server_name, ev->server_name, sizeof(a->cfg.conn.server_name));
    a->cfg.setup_done = 1;
    a->cfg.dirty = 1;
    app_save_settings(a);
    a->auth_state = LOADED;
    a->auth_err[0] = 0;
    app_signal_network_ok(a);
    pf_logf("auth: session established as %s (%s)", ev->user, ev->server_name);
    if (p && p->id == PAGE_CONNECT) {
        app_replace_bottom(a, PAGE_HOME);
        app_toast(a, "Signed in", 0);
        app_load_home(a);
    } else if (p && p->id == PAGE_SETTINGS) {
        app_toast(a, ev->user[0] ? "Signed in" : "Session refreshed", 0);
    } else if (p && p->id == PAGE_HOME) {
        app_load_home(a);
    }
}

void app_go_connect(App *a, const char *msg)
{
    Page *p;
    a->cfg.token[0] = 0;
    a->cfg.user_id[0] = 0;
    a->cfg.dirty = 1;
    a->auth_state = msg ? ERROR : LOAD_IDLE;
    pf_strlcpy(a->auth_err, msg ? msg : "", sizeof(a->auth_err));
    if (a->worker) nw_set_config(a->worker, &a->cfg, 1);
    a->depth = 0;
    p = app_push(a, PAGE_CONNECT, "Connect");
    p->load = msg ? ERROR : LOAD_IDLE;
    a->connect_focus = 5;
    if (msg && (pf_strcasestr(msg, "wi-fi") || pf_strcasestr(msg, "wifi") ||
                pf_strcasestr(msg, "network")))
        page_connect_prompt_network(a);
    app_enter_page(a, p);
    app_save_settings(a);
    pf_logf("nav: connect (%s)", msg ? msg : "manual");
}

void app_retry_current(App *a)
{
    Page *p = app_page(a);
    if (a->startup_wifi_pending || a->startup_wifi_waiting) return;
    if (!p) return;
    switch (p->id) {
    case PAGE_HOME: app_load_home(a); break;
    case PAGE_LIBRARY: p->load = LOAD_IDLE; app_load_list(a); break;
    case PAGE_DETAIL:
        p->load = LOAD_IDLE;
        app_load_detail(a);
        if (a->detail.item.type == PF_ITEM_SERIES) {
            if (a->season_state != LOADED)
                app_load_seasons(a, p->parent_id);
            if (a->play_next_state != LOADED)
                app_load_play_next(a, p->parent_id, PF_ITEM_SERIES);
        } else if (a->detail.item.type == PF_ITEM_SEASON) {
            if (a->episode_state != LOADED)
                app_load_episodes(a, p->parent_id);
            if (a->play_next_state != LOADED)
                app_load_play_next(a, p->parent_id, PF_ITEM_SEASON);
        }
        break;
    case PAGE_CONNECT: app_sign_in(a); break;
    default: break;
    }
}

void app_open_detail(App *a, const Item *item)
{
    Page *p;
    if (!item || !item->id[0]) return;
    p = app_push(a, PAGE_DETAIL, item->name);
    pf_strlcpy(p->parent_id, item->id, sizeof(p->parent_id));
    pf_strlcpy(p->title, item->name, sizeof(p->title));
    p->detail_focus = 0;
    p->detail_type = item->type;
    p->detail_zone = 0;
    p->season_focus = 0;
    p->season_scroll = 0;
    a->detail_state = LOADING;
    a->season_count = 0;
    a->season_state = LOAD_IDLE;
    a->season_req = 0;
    a->episode_count = 0;
    a->episode_state = LOAD_IDLE;
    a->episode_req = 0;
    a->play_next_ok = 0;
    a->play_next_state = LOAD_IDLE;
    a->play_next_req = 0;
    item_clear(&a->play_next);
    app_enter_page(a, p);
    app_load_detail(a);
    if (item->type == PF_ITEM_SERIES) {
        app_load_seasons(a, item->id);
        app_load_play_next(a, item->id, item->type);
    } else if (item->type == PF_ITEM_SEASON) {
        app_load_episodes(a, item->id);
        app_load_play_next(a, item->id, item->type);
    }
}

void app_open_library(App *a, const Item *view)
{
    Page *p;
    if (!view) return;
    p = app_push(a, PAGE_LIBRARY, view->name);
    pf_strlcpy(p->parent_id, view->id, sizeof(p->parent_id));
    pf_strlcpy(p->title, view->name, sizeof(p->title));
    p->collection = view->collection;
    p->recursive = 1;
    switch (view->collection) {
    case PF_COLL_MOVIES: pf_strlcpy(p->include, "Movie", sizeof(p->include)); break;
    case PF_COLL_TVSHOWS: pf_strlcpy(p->include, "Series", sizeof(p->include)); break;
    case PF_COLL_BOXSETS: pf_strlcpy(p->include, "BoxSet", sizeof(p->include)); break;
    default: pf_strlcpy(p->include, "Movie,Series,Episode,Video,BoxSet",
                        sizeof(p->include)); break;
    }
    p->start = 0;
    memset(&a->list, 0, sizeof(a->list));
    a->list_state = LOAD_IDLE;
    app_enter_page(a, p);
    app_load_list(a);
}

void app_begin_edit(App *a, int field)
{
    app_osk_start(a, field);
}

static long long app_report_clamp(const App *a, long long pos)
{
    if (pos < 0) pos = 0;
    if (a->report_runtime > 0 && pos > a->report_runtime)
        pos = a->report_runtime;
    return pos;
}

static void app_report_update_source(App *a)
{
    pf_strlcpy(a->report.item_id, a->player_item.id,
               sizeof(a->report.item_id));
    pf_strlcpy(a->report.media_source_id, a->playback.media_source_id,
               sizeof(a->report.media_source_id));
    if (!a->report.media_source_id[0])
        pf_strlcpy(a->report.media_source_id, a->player_item.id,
                   sizeof(a->report.media_source_id));
    pf_strlcpy(a->report.play_session_id, a->playback.play_session_id,
               sizeof(a->report.play_session_id));
    a->report.direct = a->playback.direct;
    a->report.audio_stream = a->playback.audio_stream;
    a->report.sub_stream = a->playback.sub_stream;
    a->report_runtime = a->player_item.runtime_ticks;
}

/* The suspend hook runs on the power callback thread after the main loop has
 * been parked, so it sends this snapshot instead of reading live state. */
static void app_report_snapshot(App *a)
{
    a->suspend_report = a->report;
    a->suspend_report.kind = 2;
    a->suspend_report.failed = 0;
    a->suspend_report.paused = a->video_paused;
    a->suspend_report.position_ticks = app_report_clamp(a, a->report_position);
}

/* Runs just before the console sleeps: stop the server's session now instead
 * of letting it guess playback is still running until its idle timer fires.
 * Playback continues after resume, so the app's own report state is left
 * alone; app_suspend_resume() sends a progress report that brings the item
 * back to Now Playing. */
static void app_suspend_hook(void *ctx)
{
    App *a = (App *)ctx;
    PfPlaybackReport r;
    if (!a || !a->worker || !a->report_active || !a->report_started) return;
    r = a->suspend_report;
    r.kind = 2;
    r.seq = ++a->report_seq;
    nw_request_report(a->worker, &r);
    pf_logf("report: suspend stop seq %u at %lld ticks", (unsigned)r.seq,
            r.position_ticks);
    nw_wait_reports(a->worker, 1200);
}

static void app_report_begin(App *a)
{
    a->report_active = 1;
    a->report_started = 0;
    a->report_position = a->playback.start_ticks;
    app_report_update_source(a);
    app_report_snapshot(a);
    a->report_at = port_now_ms();
}

static void app_report_send(App *a, int kind, int failed)
{
    PfPlaybackReport r;
    if (!a || !a->worker || !a->report_active) return;
    r = a->report;
    r.kind = kind;
    r.seq = ++a->report_seq;
    r.failed = failed;
    r.position_ticks = app_report_clamp(a, a->report_position);
    r.paused = a->video_paused;
    if (kind == 0) {
        r.start_time_ticks = (long long)port_wall_seconds() * 10000000LL;
        a->report.start_time_ticks = r.start_time_ticks;
        a->report_started = 1;
    }
    nw_request_report(a->worker, &r);
}

void app_report_progress(App *a)
{
    if (!a || !a->report_active || !a->report_started) return;
    if (a->net_down) {
        a->report_at = port_now_ms() + 10000;
        return;
    }
    a->report_position = app_video_position_ticks(a);
    app_report_snapshot(a);
    app_report_send(a, 1, 0);
    a->report_at = port_now_ms() + 10000;
}

static void app_report_stop(App *a, int failed)
{
    int finished;
    long long pos;
    if (!a || !a->report_active) return;
    finished = !failed && a->video_state == 3;
    if (finished)
        a->report_position = a->report_runtime;
    else
        a->report_position = app_report_clamp(a, a->report_position);
    app_report_send(a, 2, failed);
    pos = finished ? 0 : a->report_position;
    if (a->detail.item.id[0] && !strcmp(a->detail.item.id, a->report.item_id)) {
        a->detail.item.position_ticks = pos;
        if (finished) a->detail.item.played = 1;
    }
    if (a->player_item.id[0] && !strcmp(a->player_item.id, a->report.item_id))
        a->player_item.position_ticks = pos;
    a->report_active = 0;
    a->report_started = 0;
}

static void app_report_tick(App *a)
{
    uint32_t now;
    if (!a || !a->report_active || a->video_state != 2) return;
    if (a->startup_wifi_pending || a->startup_wifi_waiting) return;
    if (a->video_seeking || a->video_seek_pending) return;
    now = port_now_ms();
    if (!a->report_started) {
        a->report_position = a->player_item.position_ticks;
        if (a->net_down) return;
        app_report_send(a, 0, 0);
        a->report_at = now + 10000;
        return;
    }
    a->report_position = app_video_position_ticks(a);
    app_report_snapshot(a);
    if ((int32_t)(now - a->report_at) >= 0)
        app_report_progress(a);
}

static void app_save_connected_profile(App *a)
{
    char name[64];
    int slot;

    if (!a) return;
    slot = port_net_current_profile(name, sizeof(name));
    if (slot <= 0) {
        pf_logf("net: connected, but no Wi-Fi profile slot matched");
        return;
    }
    if (slot == a->cfg.network_profile) return;
    a->cfg.network_profile = slot;
    a->cfg.dirty = 1;
    app_save_settings(a);
    if (name[0])
        pf_logf("net: saved Wi-Fi profile %d (%s)", slot, name);
    else
        pf_logf("net: saved Wi-Fi profile %d", slot);
}

static void app_startup_wifi_tick(App *a)
{
    if (!a->startup_wifi_waiting || !a->startup_wifi_selected ||
        a->netconf_active || port_net_state() != PORT_NET_CONNECTED)
        return;
    a->startup_wifi_waiting = 0;
    a->startup_wifi_selected = 0;
    if (a->netconf_save_profile) {
        a->netconf_save_profile = 0;
        app_save_connected_profile(a);
    }
    app_toast(a, "Wi-Fi connected", 0);
    if (a->cfg.conn.host[0]) {
        if (a->cfg.token[0]) app_load_home(a);
        else app_sign_in(a);
    }
}

static void app_startup_wifi_draw(App *a, const Theme *t)
{
    const char *title, *message, *hint;
    if (a->startup_wifi_pending) {
        title = "Preparing Wi-Fi";
        message = "Opening network selection...";
        hint = "";
    } else if (a->startup_wifi_off) {
        title = "Wi-Fi is off";
        message = "Turn on the PSP WLAN switch.";
        hint = "Network selection opens automatically.";
    } else if (a->startup_wifi_selected) {
        title = "Connecting to Wi-Fi";
        message = "Waiting for the PSP network connection...";
        hint = "";
    } else {
        title = "Choose a Wi-Fi network";
        message = "Press X to open network selection.";
        hint = "";
    }
    port_rect(0, 0, PORT_SCREEN_W, PORT_SCREEN_H, t->bg);
    ui_panel(t, 34, 84, PORT_SCREEN_W - 68, 104, t->panel, t->accent);
    text_draw_center(34, 96, PORT_SCREEN_W - 68, title, 2, t->text);
    text_draw_center(34, 130, PORT_SCREEN_W - 68, message, 1, t->text);
    if (hint[0])
        text_draw_center(34, 152, PORT_SCREEN_W - 68, hint, 1, t->text_dim);
}

static void app_stop_video(App *a)
{
    if (!a) return;
    if (a->report_active) {
        if (a->video_state == 2)
            a->report_position = app_video_position_ticks(a);
        app_report_stop(a, a->video_state == 4);
    }
    port_video_close();
    if (a->video_state != 0 && a->worker) nw_video_release(a->worker);
    pf_subtitle_free(&a->subtitle);
    a->subtitle_req = 0;
    a->subtitle_pending = 0;
    a->subtitle_loaded = 0;
    a->subtitle_index = -1;
    a->video_state = 0;
    a->video_req = 0;
    a->playback_state = LOAD_IDLE;
    a->playback_req = 0;
    memset(&a->playback, 0, sizeof(a->playback));
    a->video_ms = a->video_target = 0;
    a->video_frames = 0;
    a->video_paused = 0;
    a->video_osd = 0;
    a->video_osd_sel = 0;
    a->video_osd_at = 0;
    a->video_osd_panel = PF_OSD_PANEL_NONE;
    a->video_panel_focus = 0;
    a->video_pending_sub_set = 0;
    a->video_pending_audio_set = 0;
    a->subtitle_pending_index = -1;
    a->video_restart_pending = 0;
    a->video_restart_paused = 0;
    a->video_restart_osd = 0;
    a->video_restart_ticks = 0;
    a->play_audio_stream = -2;
    a->server_sub_stream = -2;
    a->video_seeking = 0;
    a->video_seek_pending = 0;
    a->seek_repeat_step = 0;
    a->seek_repeat_at = 0;
    a->video_pos_ms = 0;
    a->video_err[0] = 0;
    a->buffer_valid = 0;
    a->buffer_start_ticks = 0;
    a->buffer_end_ticks = 0;
    a->report_active = 0;
    a->report_started = 0;
    a->report_position = 0;
    a->report_runtime = 0;
    memset(&a->report, 0, sizeof(a->report));
}

void app_start_playback(App *a)
{
    int audio, sub;
    if (!a || !a->worker || !a->player_item.id[0]) return;
    /* app_stop_video() clears the per-item track choices; the caller has just
     * selected the ones for this playback (or app_capture_tracks() did). */
    audio = a->play_audio_stream;
    sub = a->server_sub_stream;
    app_stop_video(a);
    a->play_audio_stream = audio;
    a->server_sub_stream = sub;
    /* Let a just-queued stop report land before the new start report. */
    nw_wait_reports(a->worker, 800);
    a->playback_state = LOADING;
    memset(&a->playback, 0, sizeof(a->playback));
    a->status[0] = 0;
    a->playback_req = app_next_req(a);
    nw_set_config(a->worker, &a->cfg, 0);
    a->video_paused = 0;
    a->video_osd = 0;
    a->video_seeking = 0;
    a->video_seek_pending = 0;
    a->video_start_bitrate = a->cfg.bitrate_kbps;
    a->video_start_buffer = a->cfg.video_buffer;
    a->video_start_cache = a->cfg.video_cache_mb;
    a->video_start_sub_render = a->cfg.sub_render;
    nw_request_playback(a->worker, a->playback_req, a->player_item.id,
                        a->cfg.bitrate_kbps, a->player_item.position_ticks,
                        a->play_audio_stream, a->server_sub_stream);
    pf_logf("playback: req %d item %s at %lld ticks", a->playback_req,
            a->player_item.id, a->player_item.position_ticks);
}

/* The detail page's track menu indexes its own track table; Jellyfin wants
 * the MediaStream Index.  Off means -1, which is also what stops the server
 * from burning its default subtitle track into the picture. */
static int app_track_stream(const ItemDetail *d, int type, const char *lang)
{
    int i;
    if (!d || !lang || !lang[0]) return -2;
    for (i = 0; i < d->track_count; i++) {
        if (d->tracks[i].type != type) continue;
        if (!strcasecmp(d->tracks[i].language, lang))
            return d->tracks[i].index;
    }
    return -2;
}

static void app_capture_tracks(App *a, const Item *item)
{
    const ItemDetail *d = &a->detail;
    int use_detail = d->item.id[0] && (!item || !strcmp(d->item.id, item->id));
    /* With local rendering, an unknown track means "off" rather than letting
     * Jellyfin burn in its default subtitle (expensive, and it can disagree
     * with what the OSD shows). */
    int local_mode = a->cfg.sub_render == PF_SUB_RENDER_LOCAL;
    int sub = local_mode ? -1 : -2;

    /* -2 lets the server apply its synced per-user audio/subtitle
     * preferences; -1 is an explicit subtitle Off.  When the language is
     * known, pass the MediaStream Index the server gave us. */
    a->play_audio_stream = use_detail
        ? app_track_stream(d, 0, a->cfg.audio_lang) : -2;

    if (!strcasecmp(a->cfg.sub_lang, "off")) {
        sub = -1;
    } else if (use_detail) {
        int found = app_track_stream(d, 1, a->cfg.sub_lang);
        if (found >= 0 || !local_mode) sub = found;
    }
    a->play_sub_stream = sub;
    a->server_sub_stream = sub;
    a->sub_local_active = 0;

    /* Local rendering needs a concrete MediaStream index and a text format.
     * Prefer the track selected on the detail page (it may have no language
     * code); otherwise resolve the preferred language.  Bitmap subtitles stay
     * server-side. */
    if (a->cfg.sub_render == PF_SUB_RENDER_LOCAL && use_detail) {
        Page *p = app_page(a);
        int text = 0;
        int local = -1;
        /* Only trust the detail page selection when it still matches the
         * preferred language (it can be stale after a Settings change). */
        if (p && p->id == PAGE_DETAIL && p->sub_index >= 0 &&
            p->sub_index < d->track_count &&
            d->tracks[p->sub_index].type == 1 &&
            strcasecmp(a->cfg.sub_lang, "off") != 0 &&
            ((!a->cfg.sub_lang[0] &&
              !d->tracks[p->sub_index].language[0]) ||
             (a->cfg.sub_lang[0] &&
              !strcasecmp(d->tracks[p->sub_index].language,
                          a->cfg.sub_lang)))) {
            local = d->tracks[p->sub_index].index;
            text = track_is_text_subtitle(&d->tracks[p->sub_index]);
        } else if (a->cfg.sub_lang[0] &&
                   strcasecmp(a->cfg.sub_lang, "off") != 0) {
            local = detail_sub_stream_index(d, a->cfg.sub_lang, &text);
        }
        if (local >= 0 && text) {
            a->sub_local_active = 1;
            a->play_sub_stream = local;
            a->server_sub_stream = -1;
            pf_logf("subtitles: local rendering track %d", local);
        } else if (local >= 0) {
            a->play_sub_stream = local;
            a->server_sub_stream = local;
            pf_logf("subtitles: track %d is bitmap, server burn-in", local);
        } else if (a->cfg.sub_lang[0] &&
                   strcasecmp(a->cfg.sub_lang, "off") != 0) {
            /* Local rendering has no matching text track in this file; the
             * OSD can still pick one after PlaybackInfo returns its list. */
            a->play_sub_stream = -1;
            a->server_sub_stream = -1;
        }
    }
}

/* ------------------------------------------------------ player OSD tracks */

const Track *app_player_tracks(const App *a, int *count)
{
    if (count) *count = 0;
    if (!a) return NULL;
    if (a->playback.track_count > 0) {
        if (count) *count = a->playback.track_count;
        return a->playback.tracks;
    }
    /* Old playback responses have no track list; the detail page is a
     * usable fallback while it still describes the playing item. */
    if (a->detail.track_count > 0 && a->detail.item.id[0] &&
        a->player_item.id[0] &&
        !strcmp(a->detail.item.id, a->player_item.id)) {
        if (count) *count = a->detail.track_count;
        return a->detail.tracks;
    }
    return NULL;
}

const Track *app_player_track(const App *a, int type, int media_index)
{
    int count = 0, i;
    const Track *tracks = app_player_tracks(a, &count);
    if (!tracks || media_index < 0) return NULL;
    for (i = 0; i < count; i++)
        if (tracks[i].type == type && tracks[i].index == media_index)
            return &tracks[i];
    return NULL;
}

int app_player_active_audio(const App *a)
{
    return a ? a->play_audio_stream : -2;
}

int app_player_active_sub(const App *a)
{
    if (!a) return -1;
    return a->sub_local_active ? a->play_sub_stream : a->server_sub_stream;
}

static void app_player_note_audio(App *a, int index)
{
    const Track *t = app_player_track(a, 0, index);
    if (t && t->language[0])
        pf_strlcpy(a->cfg.audio_lang, t->language, sizeof(a->cfg.audio_lang));
    else
        a->cfg.audio_lang[0] = 0;
    a->cfg.dirty = 1;
}

static void app_player_note_sub(App *a, int index)
{
    const Track *t = app_player_track(a, 1, index);
    if (index == -1)
        pf_strlcpy(a->cfg.sub_lang, "off", sizeof(a->cfg.sub_lang));
    else if (t && t->language[0])
        pf_strlcpy(a->cfg.sub_lang, t->language, sizeof(a->cfg.sub_lang));
    else
        a->cfg.sub_lang[0] = 0;
    a->cfg.dirty = 1;
}

static int app_player_fetch_sub(App *a, int index)
{
    if (!a || !a->worker || index < 0) return 0;
    if (a->subtitle_loaded && a->subtitle_index == index &&
        a->subtitle.count > 0)
        return 0;
    a->subtitle_req = app_next_req(a);
    a->subtitle_pending = 1;
    a->subtitle_pending_index = index;
    nw_request_subtitle(a->worker, a->subtitle_req, a->player_item.id,
                        a->playback.media_source_id, index);
    pf_logf("subtitles: fetching track %d for local render", index);
    return 1;
}

/* 0 = applied live, 1 = staged for restart when the settings panel closes. */
int app_player_pick_sub(App *a, int index)
{
    const Track *t;
    int active, text, stream_local;
    if (!a) return 0;
    active = app_player_active_sub(a);
    t = app_player_track(a, 1, index);
    text = index >= 0 && t && track_is_text_subtitle(t);
    /* The running stream has no burned-in subtitles, so text tracks can be
     * added, swapped and removed without restarting it. */
    stream_local = a->server_sub_stream == -1 &&
                   a->video_start_sub_render == PF_SUB_RENDER_LOCAL;
    if (index >= 0) a->video_last_sub = index;
    if (index == active && a->cfg.sub_render == a->video_start_sub_render) {
        a->video_pending_sub_set = 0;
        return 0;
    }
    if (a->video_state == 2 && stream_local &&
        a->cfg.sub_render == PF_SUB_RENDER_LOCAL &&
        a->cfg.sub_render == a->video_start_sub_render &&
        (index == -1 || text)) {
        app_player_note_sub(a, index);
        if (index == -1) {
            a->play_sub_stream = -1;
            a->server_sub_stream = -1;
            a->sub_local_active = 0;
            a->playback.sub_stream = -1;
        } else {
            a->play_sub_stream = index;
            a->server_sub_stream = -1;
            a->sub_local_active = 1;
            a->playback.sub_stream = index;
            app_player_fetch_sub(a, index);
        }
        a->video_pending_sub_set = 0;
        return 0;
    }
    a->video_pending_sub = index;
    a->video_pending_sub_set = 1;
    app_player_prune_pending(a);
    return a->video_pending_sub_set;
}

void app_player_pick_audio(App *a, int index)
{
    if (!a) return;
    if (index == a->play_audio_stream) {
        a->video_pending_audio_set = 0;
        return;
    }
    a->video_pending_audio = index;
    a->video_pending_audio_set = 1;
}

void app_player_prune_pending(App *a)
{
    if (!a) return;
    if (a->video_pending_sub_set &&
        a->video_pending_sub == app_player_active_sub(a) &&
        a->cfg.sub_render == a->video_start_sub_render)
        a->video_pending_sub_set = 0;
    if (a->video_pending_audio_set &&
        a->video_pending_audio == a->play_audio_stream)
        a->video_pending_audio_set = 0;
}

int app_player_pending(const App *a)
{
    if (!a) return 0;
    return a->video_pending_sub_set || a->video_pending_audio_set ||
           a->cfg.bitrate_kbps != a->video_start_bitrate ||
           a->cfg.video_buffer != a->video_start_buffer ||
           a->cfg.video_cache_mb != a->video_start_cache ||
           a->cfg.sub_render != a->video_start_sub_render;
}

void app_player_discard_pending(App *a)
{
    if (!a) return;
    a->video_pending_sub_set = 0;
    a->video_pending_audio_set = 0;
    a->cfg.bitrate_kbps = a->video_start_bitrate;
    a->cfg.video_buffer = a->video_start_buffer;
    a->cfg.video_cache_mb = a->video_start_cache;
    a->cfg.sub_render = a->video_start_sub_render;
    a->cfg.dirty = 1;
}

int app_player_apply_pending(App *a, int reopen_osd)
{
    const Track *t;
    long long pos;
    int audio, sub, local = 0;

    if (!a || !a->worker || a->video_state != 2) return 0;
    app_player_prune_pending(a);
    if (!app_player_pending(a)) return 0;

    audio = a->video_pending_audio_set ? a->video_pending_audio
                                       : a->play_audio_stream;
    sub = a->video_pending_sub_set ? a->video_pending_sub
                                   : app_player_active_sub(a);
    t = app_player_track(a, 1, sub);
    if (a->cfg.sub_render == PF_SUB_RENDER_LOCAL && sub >= 0 && t &&
        track_is_text_subtitle(t))
        local = 1;

    app_player_note_audio(a, audio);
    app_player_note_sub(a, sub);
    a->play_audio_stream = audio;
    a->play_sub_stream = sub;
    a->server_sub_stream = local ? -1 : sub;
    a->sub_local_active = local;
    a->video_pending_sub_set = 0;
    a->video_pending_audio_set = 0;

    pos = app_video_position_ticks(a);
    if (pos < 0) pos = 0;
    a->player_item.position_ticks = pos;
    a->video_restart_paused = a->video_paused;
    a->video_restart_osd = reopen_osd ? 1 : 0;
    app_start_playback(a);
    a->video_restart_pending = 1;
    a->video_restart_ticks = pos;
    app_toast(a, "Applying video settings...", 0);
    pf_logf("player: restarting at %lld ticks with audio %d, subs %d%s",
            pos, audio, sub, local ? " (local)" : "");
    return 1;
}

static int app_player_first_sub(const App *a)
{
    int count = 0, i, first_any = -1;
    const Track *tracks = app_player_tracks(a, &count);
    if (!tracks) return -2;
    for (i = 0; i < count; i++) {
        if (tracks[i].type != 1) continue;
        if (first_any < 0) first_any = tracks[i].index;
        if (track_is_text_subtitle(&tracks[i])) return tracks[i].index;
    }
    return first_any >= 0 ? first_any : -2;
}

void app_player_toggle_subtitles(App *a)
{
    int cur, target;
    if (!a || a->video_state != 2) return;
    cur = app_player_active_sub(a);
    if (cur == -1) {
        target = a->video_last_sub;
        if (target < 0) target = app_player_first_sub(a);
        if (target < 0) return;
        app_player_pick_sub(a, target);
        if (app_player_pending(a)) {
            app_player_apply_pending(a, 1);
            app_toast(a, "Turning subtitles on...", 0);
        } else {
            app_toast(a, "Subtitles on", 0);
        }
    } else {
        if (cur >= 0) a->video_last_sub = cur;
        app_player_pick_sub(a, -1);
        if (app_player_pending(a)) {
            app_player_apply_pending(a, 1);
            app_toast(a, "Turning subtitles off...", 0);
        } else {
            app_toast(a, "Subtitles off", 0);
        }
    }
}

void app_open_player(App *a, const Item *item)
{
    Page *p;
    if (!item) item = &a->detail.item;
    app_capture_tracks(a, item);
    a->player_item = *item;
    a->video_last_sub = a->play_sub_stream >= 0 ? a->play_sub_stream : -1;
    port_audio_set_boost_db(a->cfg.audio_boost_db);
    if (a->worker) nw_set_browse(a->worker, 0);
    p = app_push(a, PAGE_PLAYER, item->name[0] ? item->name : "Playback");
    app_enter_page(a, p);
    app_start_playback(a);
}

/* "Start over" plays the same item but ignores the saved position; the start
 * report at 0 lets the server move the resume point too. */
void app_open_player_from_start(App *a, const Item *item)
{
    Item start;
    if (!item) return;
    start = *item;
    start.position_ticks = 0;
    app_open_player(a, &start);
}

long long app_video_position_ticks(const App *a)
{
    if (!a) return 0;
    if (a->video_seek_pending)
        return a->video_seek_ticks;
    if (a->video_seeking)
        return a->player_item.position_ticks;
    if (a->video_state == 0 && a->playback_state != LOADED)
        return a->player_item.position_ticks;
    return a->playback.start_ticks + (long long)port_video_position_ms() * 10000;
}

void app_seek_playback(App *a, long long ticks)
{
    long long limit, before;
    if (!a || !a->worker || !a->player_item.id[0] || a->video_state != 2)
        return;
    before = app_video_position_ticks(a);
    if (ticks < 0) ticks = 0;
    limit = a->player_item.runtime_ticks;
    if (limit > 50000000LL && ticks > limit - 50000000LL)
        ticks = limit - 50000000LL;
    else if (limit > 0 && ticks > limit)
        ticks = limit;
    a->video_seek_ticks = ticks;
    a->video_seek_pending = 1;
    a->video_seek_at = port_now_ms() + 600;
    a->seek_repeat_step = ticks - before;
    a->seek_repeat_at = port_now_ms() + (uint32_t)a->cfg.seek_repeat_ms;
    pf_logf("playback: seek queued to %lld ticks", ticks);
}

static void app_start_pending_seek(App *a)
{
    long long ticks;
    uint32_t now;
    if (!a || !a->video_seek_pending)
        return;
    now = port_now_ms();
    if (a->seek_held) {
        /* Holding a seek button keeps adding steps to the pending target,
         * but the stream only repositions after release. */
        if (a->cfg.seek_repeat_ms > 0 && a->seek_repeat_step != 0 &&
            (int32_t)(now - a->seek_repeat_at) >= 0) {
            app_seek_playback(a, app_video_position_ticks(a) +
                                 a->seek_repeat_step);
        }
        a->video_seek_at = port_now_ms() + 600;
        return;
    }
    if ((int32_t)(now - a->video_seek_at) < 0)
        return;
    ticks = a->video_seek_ticks;
    a->video_seek_pending = 0;
    a->seek_repeat_step = 0;
    a->player_item.position_ticks = ticks;
    a->video_seeking = 1;
    app_report_progress(a);
    a->video_pos_ms = (int)(ticks / 10000);
    a->video_frames = 0;
    a->video_err[0] = 0;
    {
        long long cstart = 0, cend = 0;
        if (a->worker && nw_cache_range(a->worker, &cstart, &cend) &&
            ticks >= cstart && ticks <= cend) {
            a->video_req = app_next_req(a);
            /* Keep the live stream job: it replays cached segments and then
             * continues from the network. */
            port_video_close();
            nw_request_cache_seek(a->worker, a->video_req, ticks);
            a->video_state = 2;
            pf_logf("playback: cached seek to %lld ticks (%lld..%lld)",
                    ticks, cstart, cend);
            return;
        }
    }
    /* Keep the player page and the last decoded VRAM surface: the picture
     * stays up while the replacement stream is negotiated. */
    port_video_close();
    nw_video_release(a->worker);
    a->video_state = 2;

    a->playback_state = LOADING;
    memset(&a->playback, 0, sizeof(a->playback));
    a->status[0] = 0;
    a->playback_req = app_next_req(a);
    nw_set_config(a->worker, &a->cfg, 0);
    nw_request_playback(a->worker, a->playback_req, a->player_item.id,
                        a->cfg.bitrate_kbps, ticks,
                        a->play_audio_stream, a->server_sub_stream);
    pf_logf("playback: seeking to %lld ticks", ticks);
}

static int find_image_slot(App *a, const char *key)
{
    int i;
    for (i = 0; i < NW_POSTER_SLOTS; i++)
        if (a->imgs[i].state && !strcmp(a->imgs[i].key, key)) return i;
    return -1;
}

int app_poster_slot(App *a, const Item *item, int frame)
{
    char key[80];
    int idx, victim = -1, best = 0x7FFFFFFF, i;
    if (!a || !item || !item->image_tag[0] || !item->image_id[0]) return -1;
    snprintf(key, sizeof(key), "%s:%s:p", item->image_id, item->image_tag);
    idx = find_image_slot(a, key);
    if (idx >= 0) {
        if (a->imgs[idx].state == 2) {
            a->imgs[idx].last_used = frame;
            return idx;
        }
        if (a->imgs[idx].state == 3 &&
            (int32_t)(port_now_ms() - a->imgs[idx].retry_at) >= 0) {
            a->imgs[idx].state = 1;
            a->imgs[idx].last_used = frame;
            a->imgs[idx].req = ++a->img_req_counter;
            a->imgs[idx].dirty = 0;
            a->imgs[idx].retry_at = 0;
            if (a->worker)
                nw_request_image(a->worker, a->imgs[idx].req, item->image_id, 0,
                                 item->image_tag, idx);
        }
        return -1;
    }
    for (i = 0; i < NW_POSTER_SLOTS; i++) {
        if (a->imgs[i].state == 0) { victim = i; break; }
        if (a->imgs[i].state == 3 &&
            (int32_t)(port_now_ms() - a->imgs[i].retry_at) >= 0) {
            victim = i;
            break;
        }
        if (a->imgs[i].state == 2 && a->imgs[i].last_used != frame &&
            a->imgs[i].last_used < best) {
            best = a->imgs[i].last_used;
            victim = i;
        }
    }
    if (victim < 0) return -1;
    pf_strlcpy(a->imgs[victim].key, key, sizeof(a->imgs[victim].key));
    a->imgs[victim].state = 1;
    a->imgs[victim].last_used = frame;
    a->imgs[victim].req = ++a->img_req_counter;
    a->imgs[victim].dirty = 0;
    a->imgs[victim].retry_at = 0;
    if (a->worker)
        nw_request_image(a->worker, a->imgs[victim].req, item->image_id, 0,
                         item->image_tag, victim);
    return -1;
}

int app_backdrop_slot(App *a, const ItemDetail *d, int frame)
{
    char key[80];
    int req;
    if (!a || !d || !d->item.backdrop_tag[0] || !d->item.backdrop_id[0]) return -1;
    snprintf(key, sizeof(key), "%s:%s:b", d->item.backdrop_id, d->item.backdrop_tag);
    if (a->backdrop_img.state && !strcmp(a->backdrop_img.key, key)) {
        if (a->backdrop_img.state == 2) {
            a->backdrop_img.last_used = frame;
            return 0;
        }
        if (a->backdrop_img.state == 3 &&
            (int32_t)(port_now_ms() - a->backdrop_img.retry_at) >= 0) {
            a->backdrop_img.state = 1;
            a->backdrop_img.last_used = frame;
            a->backdrop_img.req = ++a->img_req_counter;
            a->backdrop_img.dirty = 0;
            a->backdrop_img.retry_at = 0;
            if (a->worker)
                nw_request_image(a->worker, a->backdrop_img.req,
                                 d->item.backdrop_id, 1,
                                 d->item.backdrop_tag, -1);
        }
        return -1;
    }
    if (a->backdrop_img.state == 3 &&
        (int32_t)(port_now_ms() - a->backdrop_img.retry_at) < 0)
        return -1;
    pf_strlcpy(a->backdrop_img.key, key, sizeof(a->backdrop_img.key));
    a->backdrop_img.state = 1;
    a->backdrop_img.last_used = frame;
    a->backdrop_img.req = ++a->img_req_counter;
    a->backdrop_img.dirty = 0;
    a->backdrop_img.retry_at = 0;
    req = a->backdrop_img.req;
    if (a->worker)
        nw_request_image(a->worker, req, d->item.backdrop_id, 1,
                         d->item.backdrop_tag, -1);
    return -1;
}

void app_upload_textures(App *a)
{
    int i;
    a->uploads_this_frame = 0;
    for (i = 0; i < NW_POSTER_SLOTS && a->uploads_this_frame < 2; i++) {
        if (a->imgs[i].state == 2 && a->imgs[i].dirty) {
            port_tex_upload(PORT_TEX_POSTER0 + i, a->poster_px[i],
                            NW_POSTER_W, NW_POSTER_TEX_H, PORT_FMT_RGB565);
            a->imgs[i].dirty = 0;
            a->uploads_this_frame++;
        }
    }
    if (a->backdrop_img.state == 2 && a->backdrop_img.dirty &&
        a->uploads_this_frame < 3) {
        port_tex_upload(PORT_TEX_BACKDROP, a->backdrop_px, NW_BACKDROP_TEX_W,
                        NW_BACKDROP_H, PORT_FMT_RGB565);
        a->backdrop_img.dirty = 0;
        a->uploads_this_frame++;
    }
}

static void app_handle_image(App *a, const NwImageEvent *ev)
{
    int i;
    for (i = 0; i < NW_POSTER_SLOTS; i++) {
        if (a->imgs[i].state == 1 && a->imgs[i].req == ev->req) {
            a->imgs[i].state = ev->ok ? 2 : 3;
            a->imgs[i].dirty = ev->ok;
            if (!ev->ok) a->imgs[i].retry_at = port_now_ms() + 15000;
            return;
        }
    }
    if (a->backdrop_img.state == 1 && a->backdrop_img.req == ev->req) {
        a->backdrop_img.state = ev->ok ? 2 : 3;
        a->backdrop_img.dirty = ev->ok;
        if (!ev->ok) a->backdrop_img.retry_at = port_now_ms() + 15000;
    }
}

static void app_handle_mark(App *a, const NwMarkEvent *ev)
{
    if (ev->ok) {
        Page *p = app_page(a);
        app_update_item(a, ev->id, ev->favorite ? -1 : ev->value,
                        ev->favorite ? ev->value : -1,
                        (!ev->favorite && ev->value) ? 0 : -1);
        /* A watched change moves the next episode (Jellyfin derives it from
         * watch state), so Play Next has to be resolved again. */
        if (!ev->favorite && p && p->id == PAGE_DETAIL &&
            (a->detail.item.type == PF_ITEM_SERIES ||
             a->detail.item.type == PF_ITEM_SEASON))
            app_load_play_next(a, a->detail.item.id, a->detail.item.type);
        if (ev->favorite)
            app_toast(a, ev->value ? "Added to favourites" : "Removed from favourites", 0);
        else
            app_toast(a, ev->value ? "Marked as watched" : "Marked as unwatched", 0);
    } else {
        app_toast(a, ev->err[0] ? ev->err : "Could not update the item", 1);
    }
}

static void app_begin_stream(App *a)
{
    char safe[192];
    size_t n;
    if (!a || !a->worker || !a->playback.url[0]) return;
    a->subtitle_pending = 0;
    nw_request_stream(a->worker, a->video_req, a->playback.url,
                      a->playback.start_ticks);
    /* The stream URL carries the API key in its query string; never put that
     * in the log. */
    n = strcspn(a->playback.url, "?");
    if (n >= sizeof(safe)) n = sizeof(safe) - 1;
    memcpy(safe, a->playback.url, n);
    safe[n] = 0;
    pf_logf("playback: stream %s", safe);
}

/* PlaybackInfo is the first place a "Play next" or home-resume playback gets
 * a track list.  With local rendering, pick the matching text track there so
 * the server is never asked to burn subtitles. */
static void app_auto_local_subtitle(App *a)
{
    const Track *tracks;
    int count = 0, i, match = -1, first = -1;
    if (!a || a->cfg.sub_render != PF_SUB_RENDER_LOCAL) return;
    if (!strcasecmp(a->cfg.sub_lang, "off")) return;
    if (a->sub_local_active || a->play_sub_stream >= 0) return;
    tracks = app_player_tracks(a, &count);
    for (i = 0; i < count; i++) {
        if (tracks[i].type != 1) continue;
        if (!track_is_text_subtitle(&tracks[i])) continue;
        if (first < 0) first = tracks[i].index;
        if (a->cfg.sub_lang[0] &&
            !strcasecmp(tracks[i].language, a->cfg.sub_lang)) {
            match = tracks[i].index;
            break;
        }
    }
    if (a->cfg.sub_lang[0]) {
        if (match < 0) return;
    } else {
        match = first;
    }
    if (match < 0) return;
    a->play_sub_stream = match;
    a->server_sub_stream = -1;
    a->sub_local_active = 1;
    a->playback.sub_stream = match;
    pf_logf("subtitles: local rendering auto-picked track %d", match);
}

static void app_poll_worker(App *a)
{
    NwImageEvent ie;
    NwMarkEvent me;
    NwSessionEvent se;
    NwError er;
    if (!a->worker) return;
    while (nw_take_image(a->worker, &ie)) app_handle_image(a, &ie);
    while (nw_take_mark(a->worker, &me)) {
        if (me.req != a->mark_req) continue;
        app_handle_mark(a, &me);
        a->mark_req = 0;
    }
    while (nw_take_session(a->worker, &se)) app_handle_session(a, &se);
    while (nw_take_error(a->worker, &er)) app_handle_error(a, &er);
    {
        NwVpnTestEvent te;
        while (nw_take_vpn_test(a->worker, &te)) {
            if (te.req != a->vpn_test_req) continue;
            a->vpn_test_state = te.ok ? 2 : 3;
            a->vpn_test_status = te.status;
            pf_strlcpy(a->vpn_test_msg, te.msg, sizeof(a->vpn_test_msg));
            app_toast(a, te.ok ? "Jellyfin test passed" : te.msg,
                      te.ok ? 0 : 1);
        }
    }

    {
        HomeData h;
        ListData l;
        ItemDetail d;
        int req;
        if (nw_take_home(a->worker, &req, &h) && req == a->home_req) {
            a->home = h;
            a->home_state = LOADED;
            a->vpn_home_retry_pending = 0;
            a->had_network = 1;
            if (app_page(a) && app_page(a)->id == PAGE_HOME) app_page(a)->load = LOADED;
            pf_logf("home: loaded %d/%d/%d/%d", h.library_count, h.resume_count,
                    h.nextup_count, h.latest_count);
        }
        if (nw_take_list(a->worker, &req, &l)) {
            Page *p = app_page(a);
            if (req == a->season_req) {
                int i;
                a->season_count = l.count < PF_SEASON_ITEMS ? l.count : PF_SEASON_ITEMS;
                for (i = 0; i < a->season_count; i++) a->seasons[i] = l.items[i];
                a->season_state = LOADED;
                a->had_network = 1;
                pf_logf("seasons: loaded %d", a->season_count);
            } else if (req == a->episode_req) {
                int i;
                a->episode_count = l.count < PF_EPISODE_ITEMS ? l.count : PF_EPISODE_ITEMS;
                for (i = 0; i < a->episode_count; i++) a->episodes[i] = l.items[i];
                a->episode_state = LOADED;
                a->had_network = 1;
                pf_logf("episodes: loaded %d", a->episode_count);
            } else if (p && p->id == PAGE_LIBRARY && req == p->req) {
                int accepted = 1;
                if (p->fetch_keep) {
                    int vis = page_library_page_size(a);
                    if (p->scroll < l.start ||
                        p->scroll + vis > l.start + l.count) {
                        int retry = PF_MAXV(0, p->scroll - vis / 2);
                        accepted = 0;
                        p->load = LOADED;
                        p->fetch_keep = 0;
                        app_load_list_window(a, retry);
                    }
                }
                if (accepted) {
                    a->list = l;
                    a->list_state = LOADED;
                    p->load = LOADED;
                    p->start = l.start;
                    p->total = l.total;
                    p->fetch_keep = 0;
                    a->had_network = 1;
                    pf_logf("list: loaded %d at %d (total %d)", l.count,
                            l.start, l.total);
                }
            }
        }
        {
            NwPlaybackEvent pe;
            while (nw_take_playback(a->worker, &pe)) {
                if (pe.req != a->playback_req) continue;
                if (!app_page(a) || app_page(a)->id != PAGE_PLAYER) continue;
                if (pe.ok && pe.src.url[0]) {
                    a->playback = pe.src;
                    /* The server was asked for -1 so it does not burn in the
                     * track we render locally; reports still name it. */
                    if (a->sub_local_active && a->play_sub_stream >= 0)
                        a->playback.sub_stream = a->play_sub_stream;
                    else
                        app_auto_local_subtitle(a);
                    a->playback_state = LOADED;
                    a->video_req = app_next_req(a);
                    /* During a seek the player keeps showing the last decoded
                     * picture with its own overlay; switching to the buffering
                     * page here would throw that frame away. */
                    if (!a->video_seeking) {
                        a->video_state = 1;
                        a->video_ms = a->video_target = 0;
                    }
                    a->video_err[0] = 0;
                    if (a->sub_local_active && a->play_sub_stream >= 0 &&
                        !(a->subtitle_loaded &&
                          a->subtitle_index == a->play_sub_stream)) {
                        if (!app_player_fetch_sub(a, a->play_sub_stream))
                            app_begin_stream(a);
                    } else {
                        app_begin_stream(a);
                    }
                } else {
                    app_report_stop(a, 1);
                    a->playback_state = ERROR;
                    a->video_state = 4;
                    a->video_seek_pending = 0;
                    a->video_seeking = 0;
                    a->video_restart_pending = 0;
                    a->video_restart_paused = 0;
                    a->video_restart_osd = 0;
                    memset(&a->playback, 0, sizeof(a->playback));
                }
            }
        }
        {
            NwSubtitleEvent se;
            while (nw_take_subtitle(a->worker, &se)) {
                if (se.req != a->subtitle_req) {
                    if (se.data) pf_mem_free((void *)se.data);
                    continue;
                }
                a->subtitle_pending = 0;
                {
                    int index = a->subtitle_pending_index;
                    int live = a->video_state == 2;
                    pf_subtitle_free(&a->subtitle);
                    a->subtitle_loaded = 0;
                    a->subtitle_index = -1;
                    if (se.ok && se.data && se.len &&
                        pf_subtitle_parse(&a->subtitle, se.data, se.len) == PF_OK) {
                        a->subtitle_loaded = 1;
                        a->subtitle_index = index;
                        text_prewarm(a->subtitle.text);
                        pf_logf("subtitles: %d cues loaded for track %d",
                                a->subtitle.count, index);
                    } else {
                        pf_logf("subtitles: local track unavailable; no overlay");
                        app_toast(a, "Subtitles unavailable", 1);
                    }
                    if (se.data) pf_mem_free((void *)se.data);
                    /* A swap while the film is running must not start a second
                     * stream job; only the initial fetch gates playback. */
                    if (!live) app_begin_stream(a);
                }
            }
        }
        {
            NwVideoEvent ve;
            while (nw_take_video(a->worker, &ve)) {
                if (ve.req != a->video_req) continue;
                if (ve.ok) {
                    int was_seeking = a->video_seeking;
                    if (port_video_open(ve.data, ve.audio, ve.len,
                                        ve.seek_ms) == PF_OK) {
                        a->playback.start_ticks = ve.start_ticks;
                        a->video_state = 2;
                        a->video_frames = 0;
                        if (!was_seeking) a->video_paused = 0;
                        a->video_seeking = 0;
                        if (!was_seeking) a->video_osd = 0;
                        a->video_pos_ms = (int)(ve.start_ticks / 10000) +
                                          port_video_position_ms();
                        if (a->video_restart_pending) {
                            a->video_restart_pending = 0;
                            a->video_paused = a->video_restart_paused ? 1 : 0;
                            a->video_restart_paused = 0;
                            if (a->video_restart_osd) {
                                a->video_osd = 1;
                                a->video_osd_sel = PF_OSD_VIDEO;
                                a->video_osd_panel = PF_OSD_PANEL_NONE;
                                a->video_osd_at = port_now_ms();
                                a->video_restart_osd = 0;
                            }
                        }
                        if (a->video_paused) port_video_pause(1);
                        if (was_seeking && a->report_active) {
                            app_report_update_source(a);
                            /* The seek commit already reported the target;
                             * wait for the next periodic check-in. */
                            a->report_at = port_now_ms() + 10000;
                        } else {
                            app_report_begin(a);
                        }
                        pf_logf("video: playing %dx%d, %d frames%s", ve.width,
                                ve.height, ve.frames,
                                ve.from_cache ? " (cache)" : "");
                    } else {
                        app_report_stop(a, 1);
                        a->video_state = 4;
                        a->video_seeking = 0;
                        a->video_seek_pending = 0;
                        a->video_restart_pending = 0;
                        a->video_restart_paused = 0;
                        a->video_restart_osd = 0;
                        pf_strlcpy(a->video_err, port_video_error(),
                                   sizeof(a->video_err));
                    }
                } else {
                    if (a->video_state == 2)
                        a->report_position = app_video_position_ticks(a);
                    app_report_stop(a, 1);
                    a->video_state = 4;
                    a->video_seeking = 0;
                    a->video_seek_pending = 0;
                    a->video_restart_pending = 0;
                    a->video_restart_paused = 0;
                    a->video_restart_osd = 0;
                    pf_strlcpy(a->video_err, ve.err, sizeof(a->video_err));
                }
            }
            if ((a->video_state == 1 || a->video_seeking) && a->worker) {
                static uint32_t last_log;
                uint32_t now = port_now_ms();
                int stage = 0;
                nw_video_progress(a->worker, &a->video_ms, &a->video_target,
                                  &stage, NULL, 0);
                if (pf_deadline_reached(last_log, now, 2000)) {
                    last_log = now;
                    pf_logf("player: buffering %d/%d ms, stage %d",
                            a->video_ms, a->video_target, stage);
                }
            }
            if (a->video_state == 2) {
                a->video_frames = port_video_frames();
                if (!a->video_seeking)
                    a->video_pos_ms = (int)(a->playback.start_ticks / 10000) +
                                      port_video_position_ms();
                if (port_video_failed()) {
                    a->report_position = app_video_position_ticks(a);
                    app_report_stop(a, 1);
                    a->video_state = 4;
                    pf_strlcpy(a->video_err, port_video_error(),
                               sizeof(a->video_err));
                } else if (port_video_finished()) {
                    a->video_state = 3;
                    app_report_stop(a, 0);
                    pf_logf("video: finished after %d frames", a->video_frames);
                }
            }
        }
        {
            NwItemEvent ie;
            while (nw_take_play_next(a->worker, &ie)) {
                if (ie.req != a->play_next_req) continue;
                a->play_next_ok = ie.ok;
                if (ie.ok) a->play_next = ie.item;
                else item_clear(&a->play_next);
                a->play_next_state = LOADED;
                if (ie.ok) pf_logf("play next: %s", a->play_next.name);
            }
        }
        if (nw_take_detail(a->worker, &req, &d)) {
            Page *p = app_page(a);
            if (p && p->id == PAGE_DETAIL && req == p->req) {
                a->detail = d;
                a->detail_state = LOADED;
                p->load = LOADED;
                a->had_network = 1;
                page_detail_default_tracks(a, p, &a->detail);
                pf_logf("detail: loaded %s (%d tracks)", d.item.name, d.track_count);
            }
        }
    }
}

static void app_osk_start(App *a, int target)
{
    PortOskDesc desc;
    char initial[256] = "";
    const char *title = "";
    int numeric = 0;
    a->osk_out[0] = 0;
    switch (target) {
    case OSK_HOST:
        pf_strlcpy(initial, a->cfg.conn.host, sizeof(initial));
        title = "Jellyfin server address";
        break;
    case OSK_PORT:
        snprintf(initial, sizeof(initial), "%d", a->cfg.conn.port);
        title = "Server port";
        numeric = 1;
        break;
    case OSK_USER:
        pf_strlcpy(initial, a->cfg.conn.user, sizeof(initial));
        title = "Username (empty for open servers)";
        break;
    case OSK_PASSWORD:
        title = "Password (leave blank to keep)";
        break;
    case OSK_DEVICE:
        pf_strlcpy(initial, a->cfg.conn.device_name, sizeof(initial));
        title = "Device name";
        break;
    case OSK_SEARCH: {
        Page *p = app_page(a);
        pf_strlcpy(initial, p ? p->query : "", sizeof(initial));
        title = "Search this library";
        break;
    }
    default:
        return;
    }
    memset(&desc, 0, sizeof(desc));
    desc.title = title;
    desc.initial = initial;
    desc.numeric = numeric;
    desc.password = target == OSK_PASSWORD;
    desc.max_chars = 120;
    if (port_osk_open(&desc) == PF_OK) {
        a->osk_active = 1;
        a->osk_target = target;
        pf_logf("osk: opened for target %d", target);
    } else {
        app_toast(a, "The system keyboard is only available on the PSP", 1);
    }
}

static void app_osk_apply(App *a, const char *text)
{
    int port;
    switch (a->osk_target) {
    case OSK_HOST:
        if (strstr(text, "://")) {
            PfConnConfig tmp = a->cfg.conn;
            if (pf_conn_set_url(&tmp, text) == PF_OK) {
                a->cfg.conn = tmp;
                app_toast(a, "Server address updated", 0);
            } else if (tmp.tls) {
                app_toast(a, "HTTPS is not supported; use an http:// address", 1);
                break;
            } else {
                app_toast(a, "That address is not valid", 1);
                break;
            }
        } else {
            pf_strlcpy(a->cfg.conn.host, text, sizeof(a->cfg.conn.host));
        }
        a->cfg.dirty = 1;
        break;
    case OSK_PORT:
        port = pf_parse_int(text, 0);
        if (port > 0 && port <= 65535) {
            a->cfg.conn.port = port;
            a->cfg.dirty = 1;
        } else {
            app_toast(a, "Port must be 1..65535", 1);
        }
        break;
    case OSK_USER:
        pf_strlcpy(a->cfg.conn.user, text, sizeof(a->cfg.conn.user));
        a->cfg.dirty = 1;
        break;
    case OSK_PASSWORD:
        if (text[0]) {
            pf_strlcpy(a->cfg.conn.password, text, sizeof(a->cfg.conn.password));
            a->cfg.remember_password = 1;
            a->cfg.dirty = 1;
            app_toast(a, "Password saved", 0);
        }
        break;
    case OSK_DEVICE:
        if (text[0]) {
            pf_strlcpy(a->cfg.conn.device_name, text, sizeof(a->cfg.conn.device_name));
            a->cfg.dirty = 1;
        }
        break;
    case OSK_SEARCH: {
        Page *p = app_page(a);
        if (p && p->id == PAGE_LIBRARY) {
            pf_strlcpy(p->query, text, sizeof(p->query));
            p->start = 0;
            p->scroll = 0;
            p->focus = 0;
            p->fetch_keep = 0;
            p->view = a->cfg.library_view;
            p->load = LOAD_IDLE;
            app_load_list(a);
        }
        break;
    }
    default:
        break;
    }
    memset(a->osk_out, 0, sizeof(a->osk_out));
}

static void app_poll_osk(App *a)
{
    int r;
    if (!a->osk_active) return;
    r = port_osk_poll(a->osk_out, sizeof(a->osk_out));
    if (r == 1) {
        app_osk_apply(a, a->osk_out);
        a->osk_active = 0;
        a->osk_target = OSK_NONE;
    } else if (r == PF_E_CANCEL || r == PF_E_UNSUPPORTED || r < 0) {
        a->osk_active = 0;
        a->osk_target = OSK_NONE;
        if (r != PF_E_CANCEL) app_toast(a, "Keyboard closed", 0);
    }
}

static void app_suspend_check(App *a)
{
    if (port_suspend_resumed()) app_suspend_resume(a);
}

static void app_net_poll(App *a)
{
    uint32_t now = port_now_ms();
    int was_vpn_up = a->vpn_up;
    if (a->startup_wifi_pending || a->startup_wifi_waiting) return;
    if (a->netconf_save_profile && !a->netconf_active &&
        port_net_state() == PORT_NET_CONNECTED) {
        a->netconf_save_profile = 0;
        app_save_connected_profile(a);
    }
    if (!pf_deadline_reached(a->last_net_poll, now, NET_POLL_MS)) return;
    a->last_net_poll = now;
    if (a->worker) {
        NwStats st;
        nw_get_stats(a->worker, &st);
        a->vpn_enabled = st.vpn_enabled;
        a->vpn_up = st.vpn_up;
        a->vpn_error = st.vpn_error[0] && !st.vpn_up;
    }
    if (!a->vpn_enabled || !a->vpn_up) {
        a->vpn_home_retry_pending = 0;
    } else if (a->vpn_up && !was_vpn_up) {
        Page *p = app_page(a);
        if (p && p->id == PAGE_HOME && a->home_state != LOADED) {
            if (a->home_state == LOADING) {
                a->vpn_home_retry_pending = 1;
            } else {
                a->vpn_home_retry_pending = 0;
                a->home_state = LOAD_IDLE;
                p->load = LOAD_IDLE;
                pf_logf("home: retry after VPN connected");
                app_load_home(a);
            }
        }
    }
    if (a->had_network && port_net_state() != PORT_NET_CONNECTED) {
        if (!a->net_down) {
            a->net_down = 1;
            pf_logf("net: disconnected");
        }
        /* Sleep and Wi-Fi drops leave APCTL idle; kick the connection again.
         * The worker is often the only other thread and cannot do it while
         * it is serving playback. */
        if (pf_deadline_reached(a->last_net_retry, now, 2000)) {
            a->last_net_retry = now;
            port_net_ensure(0);
        }
    } else if (a->net_down && port_net_state() == PORT_NET_CONNECTED) {
        a->net_down = 0;
        if (!app_playback_active(a))
            app_toast(a, "Network reconnected", 0);
        app_retry_current(a);
    }
    /* Idle PSP links drop after tens of seconds without traffic.  Streaming
     * and playback progress already carry traffic; this covers browsing. */
    if (a->worker && a->cfg.conn.host[0] && !a->net_down &&
        a->video_state != 1 && a->video_state != 2 &&
        pf_deadline_reached(a->last_ping_ms, now, KEEPALIVE_MS)) {
        a->last_ping_ms = now;
        nw_request_ping(a->worker);
    }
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
    memset(a, 0, sizeof(*a));
    a->held_dir = -1;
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
    pf_log_init(path, a->cfg.logging);
    pf_logf("Aglantha %s on %s (%s)", PF_VERSION, port_platform_name(),
            port_on_psp() ? "PSP" : "host");
    pf_logf("data dir: %s", a->data_dir);
    if (!paths_ok) pf_logf("warning: data dir too long, some paths were dropped");

    port_cpu_set(a->cfg.cpu_mhz);
    pf_logf("cpu: %d MHz", port_cpu_mhz());
    font_init();
    if (a->cfg.ui_font[0]) font_select(a->cfg.ui_font);
    ui_icons_init();
    a->startup_wifi_pending = port_on_psp() && a->cfg.network_profile == 0;
    a->startup_wifi_waiting = a->startup_wifi_pending;
    a->startup_wifi_at = port_now_ms() + 500u;
    if (a->cfg.network_profile > 0)
        pf_logf("net: startup profile %d (network dialog skipped)",
                a->cfg.network_profile);
    a->worker = nw_start(&a->cfg, &a->poster_px[0][0], a->backdrop_px);
    if (!a->worker) {
        pf_logf("fatal: network worker could not start");
        return PF_E_MEM;
    }
    port_set_suspend_hook(app_suspend_hook, a);
    {
        uint32_t freemem = 0, maxblock = 0;
        port_memory_info(&freemem, &maxblock);
        pf_logf("memory: free %u KB, largest %u KB, heap %llu KB",
                (unsigned)(freemem / 1024), (unsigned)(maxblock / 1024),
                pf_mem_stats().peak_bytes / 1024ull);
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
        Page *p = app_push(a, PAGE_HOME, "Home");
        app_enter_page(a, p);
        if (!a->startup_wifi_pending) {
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
    if (!a) return;
    port_memory_info(&freemem, &maxblock);
    pf_logf("memory at exit: free %u KB, largest %u KB, heap peak %llu KB",
            (unsigned)(freemem / 1024), (unsigned)(maxblock / 1024),
            pf_mem_stats().peak_bytes / 1024ull);
    pf_logf("exit: saving settings");
    pf_log_flush();
    app_save_settings(a);
    pf_logf("exit: stopping video");
    pf_log_flush();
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

static void app_input(App *a, const PortInput *in)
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
            case PAGE_CONNECT: page_connect_input(a, dir); break;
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
                case PAGE_CONNECT: page_connect_input(a, dir); break;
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
            case PAGE_CONNECT: page_connect_input(a, dir); break;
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
            if (p->id == PAGE_VPN && p->vpn_modal) {
                p->vpn_modal = 0;
                continue;
            }
            if (p->id == PAGE_SETTINGS || p->id == PAGE_DIAGNOSTICS ||
                p->id == PAGE_VPN) app_pop(a);
            else if (p->id != PAGE_CONNECT) {
                Page *sp = app_push(a, PAGE_SETTINGS, "Settings");
                app_enter_page(a, sp);
            }
            continue;
        }
        if (k == PFK_START) {
            if (p->id == PAGE_PLAYER) { page_player_input(a, k); continue; }
            if (p->id == PAGE_LIBRARY) {
                page_library_search(a);
            } else if (p->id != PAGE_CONNECT) {
                app_toast(a, "Refreshing", 0);
                app_retry_current(a);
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
        case PAGE_CONNECT: page_connect_input(a, k); break;
        default: break;
        }
    }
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
    a->buffer_valid = a->worker &&
        nw_buffer_range(a->worker, &a->buffer_start_ticks,
                        &a->buffer_end_ticks);
    a->ram_buffer_ms = a->worker ? nw_ram_buffer_ms(a->worker) : 0;
    a->cache_used_bytes = 0;
    a->cache_cap_bytes = 0;
    if (a->worker)
        nw_cache_usage(a->worker, &a->cache_used_bytes, &a->cache_cap_bytes);
    app_report_tick(a);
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
                            a->startup_wifi_selected = 1;
                            app_toast(a, "Connecting to Wi-Fi...", 0);
                        }
                    } else {
                        a->startup_wifi_selected = 0;
                        app_toast(a, "Could not initialize Wi-Fi", 1);
                    }
                } else {
                    app_toast(a, "Network settings updated", 0);
                    app_retry_current(a);
                }
            }
        }
        port_gfx_present();
        port_sleep_ms(16);
    } else if (a->osk_active) {
        app_poll_osk(a);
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
        app_upload_textures(a);
        port_gfx_begin();
        p = app_page(a);
        /* A running film paints every pixel itself, so the shared backdrop
         * and status chip would only be overdrawn. */
        if (!(p && p->id == PAGE_PLAYER && a->video_state == 2)) {
            port_clear(t->bg);
            ui_background(t, frame);
            ui_status_vpn(a->vpn_enabled ? (a->vpn_up ? 2 : (a->vpn_error ? 3 : 1)) : 0);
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
            case PAGE_CONNECT: page_connect_draw(a); break;
            default: break;
            }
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
        if (a->net_down || (a->vpn_enabled && !a->vpn_up)) {
            if (p && p->id == PAGE_PLAYER && a->video_state == 2)
                ui_link_lost(t);
            else if (a->net_down)
                ui_offline(t);
        }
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
