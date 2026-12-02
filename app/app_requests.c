/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app_internal.h"
#include "base/config.h"
#include "base/log.h"
#include "port/port.h"

static unsigned home_flags(const Settings *c)
{
    unsigned f = 0;
    if (c->home_libraries) f |= API_HOME_LIBS;
    if (c->home_resume) f |= API_HOME_RESUME;
    if (c->home_nextup) f |= API_HOME_NEXTUP;
    if (c->home_latest) f |= API_HOME_LATEST;
    return f;
}

int app_next_req(App *a)
{
    a->req_counter++;
    if (a->req_counter <= 0) a->req_counter = 1;
    return a->req_counter;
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

void app_take_home(App *a)
{
    HomeData h;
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
}

void app_take_list(App *a)
{
    ListData l;
    int req;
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
}

void app_take_detail(App *a)
{
    ItemDetail d;
    int req;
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

void app_take_play_next(App *a)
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

void app_take_mark(App *a)
{
    NwMarkEvent me;
    while (nw_take_mark(a->worker, &me)) {
        if (me.req != a->mark_req) continue;
        app_handle_mark(a, &me);
        a->mark_req = 0;
    }
}

void app_take_errors(App *a)
{
    NwError er;
    while (nw_take_error(a->worker, &er)) app_handle_error(a, &er);
}
