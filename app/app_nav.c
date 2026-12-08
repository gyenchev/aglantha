/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app_internal.h"
#include "base/config.h"
#include "base/log.h"
#include "port/port.h"
#include "view/widget.h"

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
    case PAGE_SEARCH: return "search";
    case PAGE_NOW_PLAYING: return "now-playing";
    case PAGE_UPDATE: return "update";
    case PAGE_UPDATE_NOTES: return "update-notes";
    default: return "none";
    }
}

Page *app_page(App *a)
{
    if (!a || a->depth <= 0) return NULL;
    return &a->pages[a->depth - 1];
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
    case PAGE_SEARCH: page_search_enter(a); break;
    case PAGE_NOW_PLAYING: page_now_playing_enter(a); break;
    case PAGE_UPDATE: page_update_enter(a); break;
    case PAGE_UPDATE_NOTES: page_update_notes_enter(a); break;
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

/* a->detail is shared by every detail page.  A page whose item is no longer
 * loaded (series -> season -> back) has to fetch it again, otherwise it would
 * draw the item we just came from. */
static void app_refresh_detail(App *a, Page *p)
{
    int changed;
    if (!p || p->id != PAGE_DETAIL) return;
    changed = !a->detail.item.id[0] || strcmp(a->detail.item.id, p->parent_id);
    if (changed) {
        p->detail_zone = 0;
        p->desc_focus = 0;
        p->desc_open = 0;
    }
    p->load = LOAD_IDLE;
    if (p->detail_type == PF_ITEM_SERIES) {
        app_load_seasons(a, p->parent_id);
        app_load_play_next(a, p->parent_id, p->detail_type);
    } else if (p->detail_type == PF_ITEM_SEASON) {
        app_load_episodes(a, p->parent_id);
        app_load_play_next(a, p->parent_id, p->detail_type);
    } else if (p->detail_type == PF_ITEM_ARTIST) {
        app_load_music_albums(a, p->parent_id);
    } else if (p->detail_type == PF_ITEM_ALBUM) {
        app_load_music_tracks(a, p->parent_id, 0);
    }
    app_load_detail(a);
}

void app_refresh_page(App *a)
{
    Page *p = app_page(a);
    if (!a || !p) return;
    switch (p->id) {
    case PAGE_HOME:
        if (a->home_state == LOADING) return;
        a->home_state = LOAD_IDLE;
        app_load_home(a);
        break;
    case PAGE_LIBRARY:
        if (p->load == LOADING) return;
        p->load = LOAD_IDLE;
        app_load_list(a);
        break;
    case PAGE_SEARCH:
        if (p->load == LOADING || !p->query[0]) return;
        p->load = LOAD_IDLE;
        app_load_search(a);
        break;
    case PAGE_DETAIL:
        if (p->load == LOADING) return;
        app_refresh_detail(a, p);
        break;
    default:
        break;
    }
}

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
        app_refresh_page(a);
    }
}

void app_replace_bottom(App *a, PageId id)
{
    Page *p;
    a->depth = 0;
    p = app_push(a, id, id == PAGE_HOME ? "Home" : "");
    app_enter_page(a, p);
}

void app_retry_current(App *a)
{
    Page *p = app_page(a);
    if (a->startup_wifi_pending || a->startup_wifi_waiting) return;
    if (!p) return;
    switch (p->id) {
    case PAGE_HOME: app_load_home(a); break;
    case PAGE_LIBRARY: p->load = LOAD_IDLE; app_load_list(a); break;
    case PAGE_SEARCH: p->load = LOAD_IDLE; app_load_search(a); break;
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
    case PAGE_UPDATE: app_update_check(a); break;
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
    p->music_zone = 0;
    p->music_focus = 0;
    p->music_scroll = 0;
    p->lyrics_open = 0;
    p->season_focus = 0;
    p->season_scroll = 0;
    a->music_album_count = 0;
    a->music_album_state = LOAD_IDLE;
    a->music_album_req = 0;
    a->music_track_count = 0;
    a->music_track_state = LOAD_IDLE;
    a->music_track_req = 0;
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
    } else if (item->type == PF_ITEM_ARTIST) {
        app_load_music_albums(a, item->id);
    } else if (item->type == PF_ITEM_ALBUM) {
        app_load_music_tracks(a, item->id, 0);
    }
    if (item->type == PF_ITEM_MOVIE || item->type == PF_ITEM_SERIES ||
        item->type == PF_ITEM_ALBUM || item->type == PF_ITEM_ARTIST)
        app_music_theme_start(a, item->id);
}

void app_open_playlist(App *a, const Item *playlist)
{
    Page *p;
    if (!playlist || !playlist->id[0]) return;
    p = app_push(a, PAGE_LIBRARY, playlist->name);
    pf_strlcpy(p->parent_id, playlist->id, sizeof(p->parent_id));
    pf_strlcpy(p->playlist_id, playlist->id, sizeof(p->playlist_id));
    pf_strlcpy(p->title, playlist->name, sizeof(p->title));
    p->collection = PF_COLL_PLAYLISTS;
    p->music_tab = MUSIC_TAB_PLAYLISTS;
    p->recursive = 0;
    pf_strlcpy(p->include, "Audio", sizeof(p->include));
    memset(&a->list, 0, sizeof(a->list));
    a->list_state = LOAD_IDLE;
    app_enter_page(a, p);
    app_load_list(a);
}

/* Opens the search screen from Home or any browsing page.  A library page
 * supplies the scope alternative (Triangle switches between all libraries
 * and that one); the screen still starts on "all libraries". */
void app_open_search(App *a)
{
    Page *src = app_page(a);
    Page *p;
    if (!a) return;
    p = app_push(a, PAGE_SEARCH, "Search");
    if (!p || p->id != PAGE_SEARCH) return;
    if (src && src->id == PAGE_LIBRARY) {
        pf_strlcpy(p->scope_id, src->parent_id, sizeof(p->scope_id));
        pf_strlcpy(p->scope_name, src->title, sizeof(p->scope_name));
    }
    p->search_scope = 0;
    p->focus = 0;
    p->scroll = 0;
    p->recent_focus = 0;
    p->start = 0;
    p->total = 0;
    p->query[0] = 0;
    a->search_state = LOAD_IDLE;
    a->search_req = 0;
    app_enter_page(a, p);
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
    case PF_COLL_MUSIC:
        p->music_tab = MUSIC_TAB_ARTISTS;
        pf_strlcpy(p->include, "MusicArtist", sizeof(p->include));
        break;
    case PF_COLL_BOOKS:
    case PF_COLL_PODCASTS:
        p->music_tab = MUSIC_TAB_TRACKS;
        pf_strlcpy(p->include, "Audio,AudioBook", sizeof(p->include));
        break;
    case PF_COLL_PLAYLISTS:
        p->music_tab = MUSIC_TAB_PLAYLISTS;
        pf_strlcpy(p->include, "Playlist", sizeof(p->include));
        break;
    default: pf_strlcpy(p->include, "Movie,Series,Episode,Video,BoxSet",
                        sizeof(p->include)); break;
    }
    p->start = 0;
    memset(&a->list, 0, sizeof(a->list));
    a->list_state = LOAD_IDLE;
    app_enter_page(a, p);
    app_load_list(a);
}
