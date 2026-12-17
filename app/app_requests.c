/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app_internal.h"
#include "base/config.h"
#include "base/log.h"
#include "model/bandwidth.h"
#include "port/port.h"

static unsigned home_flags(const Settings *c)
{
    /* Libraries and per-library recent data load regardless of visibility
     * toggles so changing them updates Home without another request. */
    unsigned f = API_HOME_LIBS | API_HOME_LATEST;
    if (c->home_resume) f |= API_HOME_RESUME;
    if (c->home_nextup) f |= API_HOME_NEXTUP;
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
    if (a->startup_wifi_pending || a->startup_wifi_waiting || a->net_waiting)
        return;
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
    if (p->playlist_id[0]) {
        a->playlist_req = p->req;
        nw_request_playlist(a->worker, p->req, NW_PLAYLIST_ITEMS,
                            p->playlist_id, NULL, NULL, NULL);
    } else if (p->music_tab == MUSIC_TAB_PLAYLISTS) {
        a->playlist_req = p->req;
        nw_request_playlist(a->worker, p->req, NW_PLAYLIST_LIST, NULL, NULL,
                            NULL, NULL);
    } else if (p->collection == PF_COLL_MUSIC ||
               p->collection == PF_COLL_BOOKS ||
               p->collection == PF_COLL_PODCASTS) {
        nw_request_music(a->worker, p->req, p->parent_id, p->recursive,
                         p->include, p->fetch_start, PF_MUSIC_TRACKS,
                         (a->cfg.sort_mode == PF_SORT_NAME &&
                          (pf_strcasestr(p->include, "Audio")))
                             ? API_SORT_TRACK : a->cfg.sort_mode, 0);
    } else {
        nw_request_list(a->worker, p->req, p->parent_id, p->recursive, p->include,
                        p->query, p->fetch_start, PF_LIST_ITEMS, a->cfg.sort_mode,
                        a->cfg.filter_mode);
    }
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

/* Global search: the page owns query/scope/offset, the worker does the
 * request.  A new query clears the old hits; a page turn keeps them visible
 * until the replacement window arrives. */
void app_load_search(App *a)
{
    Page *p = app_page(a);
    if (!p || p->id != PAGE_SEARCH) return;
    if (!p->query[0]) {
        p->load = LOAD_IDLE;
        return;
    }
    if (p->load == LOADING) return;
    if (p->start == 0) memset(&a->search, 0, sizeof(a->search));
    p->load = LOADING;
    p->req = app_next_req(a);
    a->search_state = LOADING;
    a->search_req = p->req;
    if (!a->worker) return;
    nw_set_config(a->worker, &a->cfg, 0);
    nw_request_search(a->worker, p->req, p->query,
                      p->search_scope ? p->scope_id : "",
                      p->start, PF_SEARCH_ITEMS);
    pf_logf("search: req %d '%s' scope %s start %d", p->req, p->query,
            p->search_scope ? p->scope_name : "all", p->start);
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

void app_load_music_albums(App *a, const char *artist_id)
{
    if (!a || !artist_id || !artist_id[0]) return;
    a->music_album_count = 0;
    a->music_album_state = LOADING;
    a->music_album_req = app_next_req(a);
    if (!a->worker) return;
    nw_set_config(a->worker, &a->cfg, 0);
    nw_request_music(a->worker, a->music_album_req, artist_id, 1, "MusicAlbum",
                     0, PF_MUSIC_ALBUMS, PF_SORT_NAME, 1);
    pf_logf("music: albums req %d artist %s", a->music_album_req, artist_id);
}

void app_load_music_tracks(App *a, const char *parent_id, int artist_mode)
{
    if (!a || !parent_id || !parent_id[0]) return;
    a->music_track_count = 0;
    a->music_track_state = LOADING;
    a->music_track_req = app_next_req(a);
    if (!a->worker) return;
    nw_set_config(a->worker, &a->cfg, 0);
    nw_request_music(a->worker, a->music_track_req, parent_id, 1, "Audio",
                     0, PF_MUSIC_TRACKS,
                     artist_mode ? PF_SORT_NAME : API_SORT_TRACK,
                     artist_mode ? 2 : 0);
    pf_logf("music: tracks req %d parent %s%s", a->music_track_req, parent_id,
            artist_mode ? " (artist top)" : "");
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

/* A mark reply updates every row that shows the same item.  Item ids are
 * unique inside a list, so the first match is the only match. */
static void app_mark_list(Item *items, int count, const char *id, int played,
                          int favorite, long long position)
{
    int i = item_find(items, count, id);
    if (i >= 0) item_apply_mark(&items[i], played, favorite, position);
}

static void app_update_item(App *a, const char *id, int played, int favorite,
                            long long position)
{
    int i;
    if (!id) return;
    if (a->detail.item.id[0] && !strcmp(a->detail.item.id, id))
        item_apply_mark(&a->detail.item, played, favorite, position);
    app_mark_list(a->home.resume, a->home.resume_count, id, played, favorite,
                  position);
    app_mark_list(a->home.nextup, a->home.nextup_count, id, played, favorite,
                  position);
    app_mark_list(a->home.latest, a->home.latest_count, id, played, favorite,
                  position);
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
    /* Season rows have no playback position. */
    app_mark_list(a->seasons, a->season_count, id, played, favorite, -1);
    app_mark_list(a->episodes, a->episode_count, id, played, favorite, position);
    app_mark_list(a->list.items, a->list.count, id, played, favorite, position);
    app_mark_list(a->search.items, a->search.count, id, played, favorite, position);
    app_mark_list(a->music_queue, a->music_queue_count, id, played, favorite,
                  position);
    app_mark_list(a->music_albums, a->music_album_count, id, played, favorite,
                  position);
    app_mark_list(a->music_tracks, a->music_track_count, id, played, favorite,
                  position);
}

static int bandwidth_item_usable(const Item *it)
{
    return it && it->id[0] &&
           (it->type == PF_ITEM_MOVIE || it->type == PF_ITEM_EPISODE ||
            it->type == PF_ITEM_VIDEO);
}

/* The fallback only runs when a server lacks Playback/BitrateTest.  Prefer a
 * real video item so its Download endpoint has bytes to sample. */
static const char *app_bandwidth_item(const App *a)
{
    int i;
    if (!a) return "";
    for (i = 0; i < a->home.resume_count; i++)
        if (bandwidth_item_usable(&a->home.resume[i]))
            return a->home.resume[i].id;
    for (i = 0; i < a->home.latest_count; i++)
        if (bandwidth_item_usable(&a->home.latest[i]))
            return a->home.latest[i].id;
    for (i = 0; i < a->home.nextup_count; i++)
        if (bandwidth_item_usable(&a->home.nextup[i]))
            return a->home.nextup[i].id;
    if (bandwidth_item_usable(&a->detail.item)) return a->detail.item.id;
    for (i = 0; i < a->list.count; i++)
        if (bandwidth_item_usable(&a->list.items[i]))
            return a->list.items[i].id;
    return "";
}

void app_start_bandwidth(App *a)
{
    const char *fallback;
    if (!a) return;
    if (a->bw_state == APP_BW_RUNNING) {
        app_toast(a, "The bandwidth test is already running", 0);
        return;
    }
    if (a->video_state == 1 || a->video_state == 2 ||
        a->playback_state == LOADING) {
        app_toast(a, "Stop playback before testing the link speed", 1);
        return;
    }
    if (!a->worker || !a->cfg.token[0]) {
        app_toast(a, "Sign in before testing the link speed", 1);
        return;
    }
    fallback = app_bandwidth_item(a);
    a->bw_state = APP_BW_RUNNING;
    a->bw_kbps = 0;
    a->bw_suggested_kbps = 0;
    a->bw_quality = PF_BW_POOR;
    a->bw_fallback = 0;
    a->bw_via_vpn = 0;
    a->bw_msg[0] = 0;
    a->bw_req = app_next_req(a);
    nw_set_config(a->worker, &a->cfg, 0);
    nw_request_bandwidth(a->worker, a->bw_req, fallback);
    pf_logf("bandwidth: request %d%s%s", a->bw_req,
            fallback[0] ? " fallback item " : "",
            fallback[0] ? fallback : "");
}

void app_apply_bandwidth(App *a)
{
    char msg[160];
    if (!a) return;
    if (a->bw_state != APP_BW_DONE || a->bw_suggested_kbps <= 0) {
        app_toast(a, "Run the bandwidth test first", 1);
        return;
    }
    a->cfg.bitrate_kbps = a->bw_suggested_kbps;
    a->cfg.dirty = 1;
    snprintf(msg, sizeof(msg), "Playback bitrate set to %d kbps",
             a->cfg.bitrate_kbps);
    app_toast(a, msg, 0);
    pf_logf("bandwidth: applied %d kbps", a->cfg.bitrate_kbps);
}

void app_take_bandwidth(App *a)
{
    NwBandwidthEvent ev;
    char msg[180];
    while (nw_take_bandwidth(a->worker, &ev)) {
        if (ev.req != a->bw_req) continue;
        a->bw_kbps = ev.kbps;
        a->bw_suggested_kbps = ev.suggested_kbps;
        a->bw_quality = ev.quality;
        a->bw_fallback = ev.fallback;
        a->bw_via_vpn = ev.via_vpn;
        if (ev.ok) {
            a->bw_state = APP_BW_DONE;
            snprintf(msg, sizeof(msg),
                     "Link %d.%d Mbps%s · %s · suggest %d kbps%s",
                     ev.kbps / 1000, (ev.kbps % 1000) / 100,
                     ev.via_vpn ? " via VPN" : "",
                     pf_bandwidth_quality_name(ev.quality),
                     ev.suggested_kbps,
                     ev.fallback ? " (download fallback)" : "");
            pf_strlcpy(a->bw_msg, msg, sizeof(a->bw_msg));
            app_toast(a, msg, 0);
            pf_logf("bandwidth: %d kbps, suggest %d kbps", ev.kbps,
                    ev.suggested_kbps);
        } else {
            a->bw_state = APP_BW_FAILED;
            pf_strlcpy(a->bw_msg,
                       ev.err[0] ? ev.err : "Bandwidth test failed",
                       sizeof(a->bw_msg));
            app_toast(a, a->bw_msg, 1);
            pf_logf("bandwidth: failed: %s", a->bw_msg);
        }
    }
}

/* Browsing jobs that app_retry_current() can restart once the link returns. */
static int job_is_browse(int kind)
{
    return kind == NW_JOB_HOME || kind == NW_JOB_LIST || kind == NW_JOB_SEARCH ||
           kind == NW_JOB_DETAIL || kind == NW_JOB_MUSIC;
}

void app_handle_error(App *a, const NwError *e)
{
    Page *p = app_page(a);
    pf_logf("worker error (%d) req %d: %s", e->kind, e->req, e->msg);
    if (strstr(e->msg, "Session expired") || strstr(e->msg, "Not signed in")) {
        app_go_connect(a, e->msg);
        return;
    }
    /* A dead link is not a Jellyfin failure: keep the page on its loader and
     * let app_net_poll reload it when APCTL comes up.  The worker's exact
     * offline text is enough: if the link just returned, the retry is one
     * frame away. */
    if (job_is_browse(e->kind) && nw_error_is_offline(e->msg)) {
        app_net_wait_start(a);
        if (e->kind == NW_JOB_HOME && e->req == a->home_req) {
            a->home_state = LOAD_IDLE;
            if (p && p->id == PAGE_HOME) p->load = LOAD_IDLE;
        }
        pf_logf("worker: link is down; waiting instead of an error");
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
    case NW_JOB_SEARCH:
        if (e->req == a->search_req) {
            a->search_state = ERROR;
            if (p && p->id == PAGE_SEARCH && e->req == p->req) {
                p->load = ERROR;
                pf_strlcpy(p->err, e->msg, sizeof(p->err));
            }
        }
        break;
    case NW_JOB_PLAY_NEXT:
        if (e->req == a->play_next_req) {
            a->play_next_state = ERROR;
            app_toast(a, e->msg, 1);
        }
        break;
    case NW_JOB_BANDWIDTH:
        if (e->req == a->bw_req) {
            a->bw_state = APP_BW_FAILED;
            pf_strlcpy(a->bw_msg, e->msg, sizeof(a->bw_msg));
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
    case NW_JOB_MUSIC:
        if (e->req == a->music_mix_req) a->music_mix_req = 0;
        else if (e->req == a->music_album_req) a->music_album_state = ERROR;
        else if (e->req == a->music_track_req) a->music_track_state = ERROR;
        else if (p && p->id == PAGE_LIBRARY && e->req == p->req) {
            p->load = ERROR;
            pf_strlcpy(p->err, e->msg, sizeof(p->err));
        }
        app_toast(a, e->msg, 1);
        break;
    case NW_JOB_AUDIO:
        if (e->req == a->music_audio_req) {
            a->music_audio_state = 4;
            app_toast(a, e->msg, 1);
        }
        break;
    case NW_JOB_LYRICS:
        if (e->req == a->music_lyrics_req) a->music_lyrics_state = ERROR;
        break;
    case NW_JOB_PLAYLIST:
        if (e->req == a->playlist_req) {
            if (p && p->id == PAGE_LIBRARY) p->load = LOADED;
            app_toast(a, e->msg, 1);
        }
        break;
    case NW_JOB_THEME:
        if (e->req == a->music_theme_req) a->music_theme_state = ERROR;
        break;
    case NW_JOB_ISSUE:
        if (e->req == a->issue_req) {
            a->issue_state = 3;
            pf_strlcpy(a->issue_err, e->msg, sizeof(a->issue_err));
            app_toast(a, e->msg, 1);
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
        const char *ids[PF_HOME_ITEMS];
        int i;
        for (i = 0; i < h.library_count && i < PF_HOME_ITEMS; i++)
            ids[i] = h.libraries[i].id;
        if (h.library_count > 0)
            settings_library_prune(&a->cfg, ids, h.library_count);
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

void app_take_search(App *a)
{
    SearchData sd;
    int req;
    while (nw_take_search(a->worker, &req, &sd)) {
        Page *p = app_page(a);
        if (!p || p->id != PAGE_SEARCH || req != p->req) continue;
        a->search = sd;
        a->search_state = LOADED;
        p->load = LOADED;
        p->start = sd.start;
        p->total = sd.total;
        if (p->focus >= sd.count) p->focus = sd.count > 0 ? sd.count - 1 : 0;
        if (p->focus < 0) p->focus = 0;
        if (p->scroll > sd.count - 1) p->scroll = sd.count > 0 ? sd.count - 1 : 0;
        if (p->scroll < 0) p->scroll = 0;
        a->had_network = 1;
        pf_logf("search: loaded %d at %d (total %d)", sd.count, sd.start, sd.total);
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
        if (ie.req == a->autoplay_req) {
            a->autoplay_ok = ie.ok;
            if (ie.ok) {
                a->autoplay_item = ie.item;
            } else {
                a->autoplay_state = 0;
                item_clear(&a->autoplay_item);
                pf_logf("autoplay: no next episode");
            }
            continue;
        }
        if (ie.req != a->play_next_req) continue;
        a->play_next_ok = ie.ok;
        if (ie.ok) a->play_next = ie.item;
        else item_clear(&a->play_next);
        a->play_next_state = LOADED;
        if (ie.ok) pf_logf("play next: %s", a->play_next.name);
    }
}

void app_take_music(App *a)
{
    ListData l;
    int req;
    while (a->worker && nw_take_music(a->worker, &req, &l)) {
        Page *p = app_page(a);
        if (req == a->music_mix_req) {
            if (l.count > 0) {
                if (a->music_mix_shuffle) a->music_shuffle = 1;
                app_music_play_list(a, l.items, l.count, 0);
                a->music_mix_shuffle = 0;
                app_toast(a, "Instant mix ready", 0);
            } else {
                app_toast(a, "No mix available", 1);
            }
            a->music_mix_req = 0;
        } else if (req == a->music_album_req) {
            int i;
            a->music_album_count = l.count < PF_MUSIC_ALBUMS
                                 ? l.count : PF_MUSIC_ALBUMS;
            for (i = 0; i < a->music_album_count; i++)
                a->music_albums[i] = l.items[i];
            a->music_album_state = LOADED;
            /* Artist pages show albums first, then the top tracks. */
            if (p && p->id == PAGE_DETAIL &&
                a->detail.item.type == PF_ITEM_ARTIST &&
                a->music_track_state == LOAD_IDLE)
                app_load_music_tracks(a, p->parent_id, 1);
            pf_logf("music: %d albums", a->music_album_count);
        } else if (req == a->music_track_req) {
            int i;
            a->music_track_count = l.count < PF_MUSIC_TRACKS
                                 ? l.count : PF_MUSIC_TRACKS;
            for (i = 0; i < a->music_track_count; i++)
                a->music_tracks[i] = l.items[i];
            a->music_track_state = LOADED;
            pf_logf("music: %d tracks", a->music_track_count);
        } else if (p && p->id == PAGE_LIBRARY && req == p->req) {
            a->list = l;
            a->list_state = LOADED;
            p->load = LOADED;
            p->start = l.start;
            p->total = l.total;
            p->fetch_keep = 0;
            a->had_network = 1;
            pf_logf("music: library %d items (total %d)", l.count, l.total);
        }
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
