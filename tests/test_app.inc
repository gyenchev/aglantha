/* SPDX-License-Identifier: GPL-3.0-or-later */
/* End-to-end tests of the portable app, driven headlessly through the same
 * frame loop as the PSP: navigation, auth, images, marks, restart, offline and
 * the playback stub. */
#include "app/app.h"
#include "app/app_internal.h"
#include "page/page.h"
#include "port/host_api.h"

static int g_app_port;

static void app_pump(App *a, int frames)
{
    PortInput in;
    int i;
    for (i = 0; i < frames; i++) {
        memset(&in, 0, sizeof(in));
        port_input_poll(&in);
        app_frame(a, &in);
        if (!a->run) return;
        port_sleep_ms(2);
    }
}

static void app_tap(App *a, PfKey key)
{
    PortInput in;
    memset(&in, 0, sizeof(in));
    in.pressed = PFK_BIT(key);
    app_frame(a, &in);
    port_sleep_ms(2);
    app_pump(a, 1);
}

static int app_wait(App *a, int (*pred)(App *), int timeout_ms)
{
    int waited = 0;
    while (waited < timeout_ms) {
        app_pump(a, 1);
        if (!a->run) return 0;
        if (pred(a)) return 1;
        waited += 2;
    }
    return pred(a);
}

static int pred_home_loaded(App *a) { return a->home_state == LOADED; }
static int pred_home_error(App *a) { return a->home_state == ERROR; }
static int pred_net_waiting(App *a) { return a->net_waiting; }
static int pred_list_loaded(App *a)
{
    Page *p = app_page(a);
    return p && p->id == PAGE_LIBRARY && p->load == LOADED;
}
static int pred_detail_loaded(App *a)
{
    Page *p = app_page(a);
    return p && p->id == PAGE_DETAIL && p->load == LOADED && a->detail.item.id[0];
}
static int pred_player(App *a)
{
    Page *p = app_page(a);
    return p && p->id == PAGE_PLAYER;
}
static int pred_search_loaded(App *a)
{
    Page *p = app_page(a);
    return p && p->id == PAGE_SEARCH && p->load == LOADED;
}
static int pred_search_page0(App *a)
{
    Page *p = app_page(a);
    return p && p->id == PAGE_SEARCH && p->load == LOADED && p->start == 0 &&
           a->search.start == 0;
}
static int pred_search_page1(App *a)
{
    Page *p = app_page(a);
    return p && p->id == PAGE_SEARCH && p->load == LOADED &&
           p->start == PF_SEARCH_ITEMS && a->search.start == PF_SEARCH_ITEMS;
}

static void fake_delay(int ms)
{
    PfConnConfig c;
    PfHttpResult hr;
    uint8_t buf[256];
    char err[80];
    char path[64];
    fake_conn(&c, g_fake_actual_port ? g_fake_actual_port : fake_port());
    snprintf(path, sizeof(path), "/__delay?ms=%d", ms);
    pf_http_request(&c, "GET", path, NULL, NULL, 0, buf, sizeof(buf), &hr, err,
                    sizeof(err));
}

static int wait_marks(int baseline, int timeout_ms)
{
    int waited = 0;
    while (waited < timeout_ms) {
        if (fake_stat("marks", baseline) > baseline) return 1;
        port_sleep_ms(20);
        waited += 20;
    }
    return 0;
}
static int pred_detail_played(App *a) { return a->detail.item.played == 1; }
static int pred_detail_unplayed(App *a) { return a->detail.item.played == 0; }
static int pred_detail_favorite(App *a) { return a->detail.item.favorite == 1; }

/* Drains queued reports and waits for the server's stop counter to stop
 * moving, so a late stop from earlier playback cannot land between a
 * baseline and the shutdown assertion.  Returns the settled count. */
static int settle_stopped(App *a)
{
    int last;
    int stable_ms = 0;
    int waited = 0;

    if (a->worker) nw_wait_reports(a->worker, 1000);
    last = fake_stat("stopped", 0);
    while (waited < 3000 && stable_ms < 200) {
        int now;
        app_pump(a, 1);
        if (a->worker) nw_wait_reports(a->worker, 1000);
        now = fake_stat("stopped", 0);
        if (now != last) {
            last = now;
            stable_ms = 0;
        } else {
            stable_ms += 20;
        }
        port_sleep_ms(20);
        waited += 20;
    }
    return last;
}

/* Puts the app in the state the player leaves it in while a film runs. */
static void app_test_playing(App *a, long long ticks)
{
    memset(&a->report, 0, sizeof(a->report));
    pf_strlcpy(a->report.item_id, "m1", sizeof(a->report.item_id));
    pf_strlcpy(a->report.media_source_id, "m1",
               sizeof(a->report.media_source_id));
    pf_strlcpy(a->report.play_session_id, "session-1",
               sizeof(a->report.play_session_id));
    a->report.direct = 0;
    a->report.audio_stream = 1;
    a->report.sub_stream = -1;
    a->report_active = 1;
    a->report_started = 1;
    a->report_position = ticks;
    a->report_runtime = 3600LL * 10000000LL;
    a->report_at = port_now_ms() + 100000;
    a->playback.start_ticks = ticks;
    a->video_state = 2;
    a->video_paused = 0;
    a->video_seek_pending = 0;
    a->video_seeking = 0;
}

static int g_exit_saved_stopped = -1;

static void record_exit_saved(void *ctx)
{
    (void)ctx;
    g_exit_saved_stopped = fake_stat("stopped", 0);
}

static void nav_fill(App *a, int start, int count, int limit, int total)
{
    int i;
    a->list.start = start;
    a->list.count = count;
    a->list.limit = limit;
    a->list.total = total;
    for (i = 0; i < count; i++) {
        snprintf(a->list.items[i].id, sizeof(a->list.items[i].id), "id%d",
                 start + i);
        snprintf(a->list.items[i].name, sizeof(a->list.items[i].name),
                 "Item %d", start + i);
    }
}

static void test_library_nav(void)
{
    static App a;
    Page *p;
    int page;
    int list_page;
    int i;

    memset(&a, 0, sizeof(a));
    settings_defaults(&a.cfg);
    a.depth = 1;
    p = &a.pages[0];
    p->id = PAGE_LIBRARY;
    p->load = LOADED;
    p->total = 100;
    p->view = 0;
    p->start = 0;
    p->scroll = 0;
    p->focus = 0;

    page = page_library_page_size(&a);
    CHECK_INT(page, 12);
    nav_fill(&a, 0, PF_LIST_ITEMS, PF_LIST_ITEMS, 100);

    /* Moving across a row keeps the viewport; crossing the bottom row
     * scrolls one row and starts a slide animation. */
    page_library_input(&a, PFK_DOWN);
    CHECK_INT(p->focus, 6);
    CHECK_INT(p->scroll, 0);
    page_library_input(&a, PFK_DOWN);
    CHECK_INT(p->focus, 12);
    CHECK_INT(p->scroll, 6);
    CHECK(p->anim_from > 0);
    page_library_input(&a, PFK_UP);
    CHECK_INT(p->focus, 6);
    CHECK_INT(p->scroll, 6);
    page_library_input(&a, PFK_UP);
    CHECK_INT(p->focus, 0);
    CHECK_INT(p->scroll, 0);

    /* First and last items stay put. */
    p->load = LOADED;
    p->focus = 99;
    p->scroll = 96;
    page_library_input(&a, PFK_DOWN);
    CHECK_INT(p->focus, 99);
    CHECK_INT(p->scroll, 96);
    p->focus = 0;
    p->scroll = 0;
    page_library_input(&a, PFK_UP);
    CHECK_INT(p->focus, 0);
    CHECK_INT(p->scroll, 0);

    /* Approaching the window end starts a view-preserving window load. */
    p->load = LOADED;
    p->total = 200;
    nav_fill(&a, 0, PF_LIST_ITEMS, PF_LIST_ITEMS, 200);
    p->start = 0;
    p->focus = 80;
    p->scroll = 74;
    p->fetch_keep = 0;
    page_library_input(&a, PFK_DOWN);
    CHECK_INT(p->focus, 86);
    CHECK_INT(p->scroll, 78);
    CHECK_INT(p->fetch_keep, 1);
    CHECK(p->fetch_start > 0);
    CHECK_INT(p->load, LOADING);

    /* List mode: one column, same viewport rules. */
    a.cfg.library_view = 1;
    list_page = page_library_page_size(&a);
    CHECK(list_page > 0);
    CHECK(list_page < page);
    p->view = 1;
    p->load = LOADED;
    p->fetch_keep = 0;
    p->anim_from = 0;
    p->anim_offset = 0;
    nav_fill(&a, 0, PF_LIST_ITEMS, PF_LIST_ITEMS, 100);
    p->start = 0;
    p->scroll = 0;
    p->focus = 0;
    for (i = 0; i < list_page; i++)
        page_library_input(&a, PFK_DOWN);
    CHECK_INT(p->focus, list_page);
    CHECK_INT(p->scroll, 1);
    CHECK(p->anim_from != 0);
    for (i = 0; i < list_page; i++)
        page_library_input(&a, PFK_UP);
    CHECK_INT(p->focus, 0);
    CHECK_INT(p->scroll, 0);

    /* Search groups: unsupported types are dropped, not left in an empty
     * group, and the supported hits keep their order inside a group. */
    {
        Item hits[4];
        int n;
        memset(hits, 0, sizeof(hits));
        hits[0].type = PF_ITEM_EPISODE;
        pf_strlcpy(hits[0].name, "Episode", sizeof(hits[0].name));
        hits[1].type = PF_ITEM_OTHER;
        pf_strlcpy(hits[1].name, "Audio", sizeof(hits[1].name));
        hits[2].type = PF_ITEM_MOVIE;
        pf_strlcpy(hits[2].name, "Movie", sizeof(hits[2].name));
        hits[3].type = PF_ITEM_SERIES;
        pf_strlcpy(hits[3].name, "Show", sizeof(hits[3].name));
        CHECK_INT(item_search_group(PF_ITEM_MOVIE), 0);
        CHECK_INT(item_search_group(PF_ITEM_SERIES), 1);
        CHECK_INT(item_search_group(PF_ITEM_SEASON), 1);
        CHECK_INT(item_search_group(PF_ITEM_EPISODE), 2);
        CHECK_INT(item_search_group(PF_ITEM_BOXSET), 3);
        CHECK_INT(item_search_group(PF_ITEM_OTHER), -1);
        CHECK_STR(item_search_group_name(2), "Episodes");
        n = item_search_group_items(hits, 4);
        CHECK_INT(n, 3);
        CHECK_INT(hits[0].type, PF_ITEM_MOVIE);
        CHECK_INT(hits[1].type, PF_ITEM_SERIES);
        CHECK_INT(hits[2].type, PF_ITEM_EPISODE);
    }
}

/* Series and season pages: Down reaches the seasons row / episode list, Up
 * reaches the description, and Cross expands it. */
static void test_detail_nav(void)
{
    static App a;
    Page *p;

    memset(&a, 0, sizeof(a));
    settings_defaults(&a.cfg);
    a.depth = 1;
    p = &a.pages[0];
    p->id = PAGE_DETAIL;
    p->load = LOADED;
    a.detail.item.type = PF_ITEM_SERIES;
    pf_strlcpy(a.detail.item.id, "s1", sizeof(a.detail.item.id));
    pf_strlcpy(a.detail.item.name, "Northern Lights", sizeof(a.detail.item.name));
    pf_strlcpy(a.detail.item.overview, "A meteorologist returns home.",
               sizeof(a.detail.item.overview));
    a.season_count = 3;
    a.season_state = LOADED;

    page_detail_input(&a, PFK_DOWN);
    CHECK_INT(p->detail_zone, 1);
    page_detail_input(&a, PFK_RIGHT);
    CHECK_INT(p->season_focus, 1);
    page_detail_input(&a, PFK_DOWN);
    CHECK_INT(p->detail_zone, 1);
    page_detail_input(&a, PFK_UP);
    CHECK_INT(p->detail_zone, 0);
    page_detail_input(&a, PFK_UP);
    CHECK_INT(p->desc_focus, 1);
    page_detail_input(&a, PFK_CROSS);
    CHECK_INT(p->desc_open, 1);
    page_detail_input(&a, PFK_CROSS);
    CHECK_INT(p->desc_open, 0);
    page_detail_input(&a, PFK_DOWN);
    CHECK_INT(p->desc_focus, 0);

    /* Season page: the episode list is reachable and scrolls. */
    p->detail_zone = 0;
    a.detail.item.type = PF_ITEM_SEASON;
    a.episode_count = 8;
    a.episode_state = LOADED;
    page_detail_input(&a, PFK_DOWN);
    CHECK_INT(p->detail_zone, 1);
    page_detail_input(&a, PFK_DOWN);
    CHECK_INT(p->episode_focus, 1);
    page_detail_input(&a, PFK_UP);
    CHECK_INT(p->episode_focus, 0);
    page_detail_input(&a, PFK_UP);
    CHECK_INT(p->detail_zone, 0);
}

static void test_player_osd(void)
{
    static App a;
    memset(&a, 0, sizeof(a));
    a.video_state = 2;
    a.video_osd_sel = PF_OSD_PLAY;
    a.player_item.runtime_ticks = 3600LL * 10000000LL;
    a.cfg.sub_render = PF_SUB_RENDER_LOCAL;
    a.video_start_sub_render = PF_SUB_RENDER_LOCAL;
    a.playback.track_count = 2;
    a.playback.tracks[0].type = 0;
    a.playback.tracks[0].index = 1;
    pf_strlcpy(a.playback.tracks[0].language, "eng",
               sizeof(a.playback.tracks[0].language));
    a.playback.tracks[1].type = 1;
    a.playback.tracks[1].index = 2;
    pf_strlcpy(a.playback.tracks[1].language, "eng",
               sizeof(a.playback.tracks[1].language));
    pf_strlcpy(a.playback.tracks[1].codec, "subrip",
               sizeof(a.playback.tracks[1].codec));
    a.server_sub_stream = -1;
    a.sub_local_active = 1;
    a.play_sub_stream = 2;

    page_player_input(&a, PFK_TRIANGLE);
    CHECK_INT(a.video_osd, 1);
    CHECK_INT(a.video_osd_sel, PF_OSD_PLAY);
    page_player_input(&a, PFK_LEFT);
    CHECK_INT(a.video_osd_sel, PF_OSD_REW10);
    page_player_input(&a, PFK_RIGHT);
    CHECK_INT(a.video_osd_sel, PF_OSD_PLAY);
    page_player_input(&a, PFK_CROSS);
    CHECK_INT(a.video_paused, 1);

    /* Left/Right stay on the transport row and wrap; Up moves to the
     * function row at the nearest column without changing the volume.
     * Down returns to the nearest transport control. */
    page_player_input(&a, PFK_RIGHT);
    CHECK_INT(a.video_osd_sel, PF_OSD_FWD10);
    page_player_input(&a, PFK_RIGHT);
    CHECK_INT(a.video_osd_sel, PF_OSD_FWD30);
    page_player_input(&a, PFK_RIGHT);
    CHECK_INT(a.video_osd_sel, PF_OSD_REW30);
    page_player_input(&a, PFK_UP);
    {
        int boost0 = a.cfg.audio_boost_db;
        page_player_input(&a, PFK_UP);
        CHECK_INT(a.video_osd_sel, PF_OSD_SUBS);
        CHECK_INT(a.cfg.audio_boost_db, boost0);
        CHECK_INT(a.video_osd, 1);
    }
    page_player_input(&a, PFK_RIGHT);
    CHECK_INT(a.video_osd_sel, PF_OSD_VIDEO);
    page_player_input(&a, PFK_DOWN);
    CHECK_INT(a.video_osd_sel, PF_OSD_FWD10);
    page_player_input(&a, PFK_UP);
    CHECK_INT(a.video_osd_sel, PF_OSD_VIDEO);
    page_player_input(&a, PFK_LEFT);
    CHECK_INT(a.video_osd_sel, PF_OSD_SUBS);
    page_player_input(&a, PFK_DOWN);
    CHECK_INT(a.video_osd_sel, PF_OSD_REW10);
    page_player_input(&a, PFK_UP);
    CHECK_INT(a.video_osd_sel, PF_OSD_SUBS);
    page_player_input(&a, PFK_CROSS);
    CHECK_INT(a.video_osd_panel, PF_OSD_PANEL_SUBS);
    CHECK_INT(a.video_panel_focus, 0);   /* Track */

    /* The list is Off plus the media's tracks, with no Auto row.  Moving off
     * the active track only stages the change; the stream and its subtitle
     * fetch wait until the panel closes. */
    page_player_input(&a, PFK_LEFT);
    CHECK_INT(a.video_pending_sub_set, 1);
    CHECK_INT(a.video_pending_sub, -1);
    CHECK_INT(app_player_pending(&a), 1);
    CHECK_INT(a.sub_local_active, 1);
    CHECK_INT(app_player_active_sub(&a), 2);
    CHECK_INT(a.subtitle_pending, 0);
    /* Closing the panel applies the staged change; Off is live, so the
     * stream keeps running and no subtitle request is queued. */
    CHECK_INT(a.video_panel_focus, 0);   /* Track */
    page_player_input(&a, PFK_CIRCLE);
    CHECK_INT(a.video_osd_panel, PF_OSD_PANEL_NONE);
    CHECK_INT(a.video_osd, 1);
    CHECK_INT(a.sub_local_active, 0);
    CHECK_INT(app_player_active_sub(&a), -1);
    CHECK_INT(a.video_pending_sub_set, 0);
    CHECK_INT(a.subtitle_pending, 0);

    /* Style rows stay available with local render, even while the preferred
     * subtitle language is Off. */
    a.video_pending_sub_set = 0;
    a.video_osd_sel = PF_OSD_SUBS;
    page_player_input(&a, PFK_CROSS);
    CHECK_INT(a.video_panel_focus, 0);   /* Track */
    page_player_input(&a, PFK_DOWN);
    page_player_input(&a, PFK_DOWN);
    CHECK_INT(a.video_panel_focus, 2);   /* Size */
    {
        int size0 = a.cfg.sub_size;
        page_player_input(&a, PFK_RIGHT);
        CHECK(a.cfg.sub_size != size0);
        CHECK_INT(a.cfg.dirty, 1);
    }
    page_player_input(&a, PFK_CIRCLE);

    /* Quality changes are staged for automatic restart when the panel closes. */
    a.video_osd_sel = PF_OSD_VIDEO;
    page_player_input(&a, PFK_CROSS);
    CHECK_INT(a.video_osd_panel, PF_OSD_PANEL_VIDEO);
    CHECK_INT(a.video_panel_focus, 0);   /* Stream quality */
    {
        int rate0 = a.cfg.bitrate_kbps;
        page_player_input(&a, PFK_RIGHT);
        CHECK(a.cfg.bitrate_kbps != rate0);
        CHECK_INT(app_player_pending(&a), 1);
    }
    page_player_input(&a, PFK_CIRCLE);
    page_player_input(&a, PFK_CROSS);
    CHECK_INT(a.video_panel_focus, 0);   /* no separate Apply & restart row */
    page_player_input(&a, PFK_CIRCLE);
    page_player_input(&a, PFK_TRIANGLE);
    CHECK_INT(a.video_osd, 0);

    /* Square toggles local text subtitles without a restart. */
    a.cfg.bitrate_kbps = a.video_start_bitrate;
    a.cfg.video_buffer = a.video_start_buffer;
    a.cfg.video_cache_mb = a.video_start_cache;
    a.cfg.sub_render = a.video_start_sub_render;
    CHECK_INT(app_player_pending(&a), 0);
    a.sub_local_active = 1;
    a.play_sub_stream = 2;
    a.server_sub_stream = -1;
    a.video_osd = 0;
    page_player_input(&a, PFK_SQUARE);
    CHECK_INT(a.sub_local_active, 0);
    CHECK_INT(app_player_active_sub(&a), -1);
    page_player_input(&a, PFK_SQUARE);
    CHECK_INT(a.sub_local_active, 1);
    CHECK_INT(app_player_active_sub(&a), 2);

    /* Discarding pending restart changes restores the stream-start values. */
    a.video_start_bitrate = 2800;
    a.video_start_buffer = PF_BUFFER_RAM;
    a.video_start_cache = 512;
    a.video_start_sub_render = PF_SUB_RENDER_LOCAL;
    a.cfg.bitrate_kbps = 1500;
    a.cfg.video_buffer = PF_BUFFER_SD;
    a.cfg.video_cache_mb = 1024;
    a.cfg.sub_render = PF_SUB_RENDER_SERVER;
    a.video_pending_audio_set = 1;
    a.video_pending_audio = 1;
    app_player_discard_pending(&a);
    CHECK_INT(a.cfg.bitrate_kbps, 2800);
    CHECK_INT(a.cfg.video_buffer, PF_BUFFER_RAM);
    CHECK_INT(a.cfg.video_cache_mb, 512);
    CHECK_INT(a.cfg.sub_render, PF_SUB_RENDER_LOCAL);
    CHECK_INT(a.video_pending_audio_set, 0);
    CHECK_INT(app_player_pending(&a), 0);

    /* Volume boost is a live output change, so it never restarts the stream. */
    a.cfg.audio_boost_db = 6;
    CHECK_INT(app_player_pending(&a), 0);

    /* With the panel hidden, Up/Down change the boost in 3 dB steps up to
     * +18 (toast fallback here) and do not open the panel. */
    {
        int i;
        a.cfg.audio_boost_db = 0;
        a.video_boost_at = 0;
        a.video_osd = 0;
        a.toast[0] = 0;
        page_player_input(&a, PFK_UP);
        CHECK_INT(a.cfg.audio_boost_db, 3);
        CHECK_INT(a.video_osd, 0);
        CHECK(a.video_boost_at != 0);
        CHECK(a.toast[0] != 0);
        CHECK_INT(app_player_pending(&a), 0);
        for (i = 0; i < 10; i++) page_player_input(&a, PFK_UP);
        CHECK_INT(a.cfg.audio_boost_db, 18);
        page_player_input(&a, PFK_DOWN);
        CHECK_INT(a.cfg.audio_boost_db, 15);
    }

    /* The deck hides itself while playing, but not while paused. */
    a.video_osd = 1;
    a.video_paused = 0;
    a.video_osd_panel = PF_OSD_PANEL_NONE;
    a.video_seeking = 0;
    a.video_seek_pending = 0;
    a.video_osd_at = port_now_ms() - 5000;
    page_player_tick(&a);
    CHECK_INT(a.video_osd, 0);
    a.video_paused = 1;
    a.video_osd = 1;
    a.video_osd_at = port_now_ms() - 5000;
    page_player_tick(&a);
    CHECK_INT(a.video_osd, 1);

    /* Chapters panel: Video -> Chapters, then a chapter jump (PLY-4). */
    a.video_paused = 0;
    a.chapter_count = 3;
    a.chapters[0].start_ticks = 0;
    pf_strlcpy(a.chapters[0].name, "Opening", sizeof(a.chapters[0].name));
    a.chapters[1].start_ticks = 300 * 10000000LL;
    pf_strlcpy(a.chapters[1].name, "The harbour", sizeof(a.chapters[1].name));
    a.chapters[2].start_ticks = 900 * 10000000LL;
    pf_strlcpy(a.chapters[2].name, "Credits", sizeof(a.chapters[2].name));
    a.video_osd = 1;
    a.video_osd_sel = PF_OSD_VIDEO;
    page_player_input(&a, PFK_CROSS);
    CHECK_INT(a.video_osd_panel, PF_OSD_PANEL_VIDEO);
    page_player_input(&a, PFK_DOWN);   /* Audio */
    page_player_input(&a, PFK_DOWN);   /* Chapters */
    CHECK_INT(a.video_panel_focus, 2);   /* Chapters */
    page_player_input(&a, PFK_CROSS);
    CHECK_INT(a.video_osd_panel, PF_OSD_PANEL_CHAPTERS);
    CHECK_INT(a.chapter_focus, 0);
    page_player_input(&a, PFK_DOWN);
    page_player_input(&a, PFK_DOWN);
    CHECK_INT(a.chapter_focus, 2);     /* first chapter row */
    page_player_input(&a, PFK_CROSS);  /* jump */
    CHECK_INT(a.video_osd_panel, PF_OSD_PANEL_NONE);

    /* An active intro offers Square as Skip; skipping clears the chip. */
    a.segment_count = 1;
    a.segments[0].start_ticks = 0;
    a.segments[0].end_ticks = 1000000000;
    a.segments[0].type = PF_SEG_INTRO;
    a.video_segment = 0;
    a.video_osd = 0;
    page_player_input(&a, PFK_SQUARE);
    CHECK_INT(a.video_segment, -1);

    /* Autoplay countdown: Circle cancels, Cross starts immediately. */
    a.video_state = 3;
    a.autoplay_state = 2;
    a.autoplay_ok = 1;
    a.autoplay_at = port_now_ms() + 8000;
    pf_strlcpy(a.autoplay_item.id, "e2", sizeof(a.autoplay_item.id));
    pf_strlcpy(a.autoplay_item.name, "Sister City", sizeof(a.autoplay_item.name));
    CHECK(app_autoplay_remaining(&a) > 0);
    page_player_input(&a, PFK_CIRCLE);
    CHECK_INT(a.autoplay_state, 0);
    CHECK_INT(app_autoplay_remaining(&a), 0);
    a.autoplay_state = 2;
    a.autoplay_at = port_now_ms() + 8000;
    page_player_input(&a, PFK_CROSS);
    CHECK_INT(a.autoplay_state, 0);
    CHECK_STR(a.player_item.id, "e2");

    /* Outer transport skip: jump to the next chapter when one exists,
     * otherwise fall back to 30 seconds. */
    {
        static int worker_dummy;
        a.worker = (NetWorker *)&worker_dummy;
        pf_strlcpy(a.player_item.id, "m1", sizeof(a.player_item.id));
        a.player_item.runtime_ticks = 3600LL * 10000000LL;
        a.chapter_count = 3;
        a.chapters[0].start_ticks = 0;
        a.chapters[1].start_ticks = 300LL * 10000000LL;
        a.chapters[2].start_ticks = 900LL * 10000000LL;
        a.video_state = 2;
        a.video_osd_panel = PF_OSD_PANEL_NONE;
        a.video_osd = 1;
        a.video_osd_sel = PF_OSD_FWD30;
        a.video_seeking = 0;
        a.video_seek_pending = 1;
        a.video_seek_ticks = 100LL * 10000000LL;
        page_player_input(&a, PFK_CROSS);
        CHECK_INT(a.video_seek_pending, 1);
        CHECK_INT(a.video_seek_ticks, 300LL * 10000000LL);

        a.chapter_count = 1;
        a.chapters[0].start_ticks = 0;
        a.video_osd_sel = PF_OSD_FWD30;
        a.video_seek_pending = 1;
        a.video_seek_ticks = 100LL * 10000000LL;
        page_player_input(&a, PFK_CROSS);
        CHECK_INT(a.video_seek_ticks, 130LL * 10000000LL);
        a.worker = NULL;
    }
}

/* Reconnection notices stay off the picture while playback is active. */
static void test_network_toast(void)
{
    static App a;
    memset(&a, 0, sizeof(a));

    a.net_down = 1;
    a.video_state = 2;
    app_signal_network_ok(&a);
    CHECK_INT(a.net_down, 0);
    CHECK_INT(a.toast[0], 0);

    a.net_down = 1;
    a.video_state = 1;
    app_signal_network_ok(&a);
    CHECK_INT(a.toast[0], 0);

    a.net_down = 1;
    a.video_state = 0;
    app_signal_network_ok(&a);
    CHECK_STR(a.toast, "Network reconnected");
}

static void test_input_repeat(void)
{
    static App a;
    Page *p;
    PortInput in;

    memset(&a, 0, sizeof(a));
    settings_defaults(&a.cfg);
    a.cfg.button_repeat_ms = 150;
    a.held_dir = -1;
    a.held_aux = -1;
    a.depth = 1;
    p = &a.pages[0];
    p->id = PAGE_SETTINGS;
    p->load = LOADED;

    /* Shoulder tabs: the first press acts once, then the held key repeats. */
    memset(&in, 0, sizeof(in));
    in.pressed = PFK_BIT(PFK_R);
    in.held = PFK_BIT(PFK_R);
    app_input(&a, &in);
    CHECK_INT(a.settings_tab, 1);
    a.aux_repeat_at = port_now_ms() - 1;
    memset(&in, 0, sizeof(in));
    in.held = PFK_BIT(PFK_R);
    app_input(&a, &in);
    CHECK_INT(a.settings_tab, 2);

    /* D-pad rows use the same setting. */
    p->detail_focus = 0;
    memset(&in, 0, sizeof(in));
    in.pressed = PFK_BIT(PFK_DOWN);
    in.held = PFK_BIT(PFK_DOWN);
    app_input(&a, &in);
    CHECK_INT(p->detail_focus, 1);
    a.repeat_at = port_now_ms() - 1;
    memset(&in, 0, sizeof(in));
    in.held = PFK_BIT(PFK_DOWN);
    app_input(&a, &in);
    CHECK_INT(p->detail_focus, 2);

    /* The player's Up/Down volume steps repeat too, even with the deck
     * closed (only the volume overlay is on screen). */
    host_volume_enable(20);
    memset(&a.vol_ratchet, 0, sizeof(a.vol_ratchet));
    a.vol_ratchet.ok = 1;
    a.vol_ratchet.last = 20;
    a.vol_seen = 20;
    a.video_state = 2;
    a.video_osd = 0;
    p->id = PAGE_PLAYER;
    a.held_dir = PFK_DOWN;
    a.repeat_at = port_now_ms() - 1;
    memset(&in, 0, sizeof(in));
    in.held = PFK_BIT(PFK_DOWN);
    app_input(&a, &in);
    CHECK_INT(port_volume_get(), 19);
    host_volume_enable(-1);
    a.video_state = 0;
    p->id = PAGE_SETTINGS;

    /* Off stops both repeats; a fresh press still acts. */
    a.cfg.button_repeat_ms = 0;
    a.aux_repeat_at = port_now_ms() - 1;
    memset(&in, 0, sizeof(in));
    in.held = PFK_BIT(PFK_R);
    app_input(&a, &in);
    CHECK_INT(a.settings_tab, 2);
    p->detail_focus = 1;
    a.held_dir = PFK_DOWN;
    a.repeat_at = port_now_ms() - 1;
    memset(&in, 0, sizeof(in));
    in.held = PFK_BIT(PFK_DOWN);
    app_input(&a, &in);
    CHECK_INT(p->detail_focus, 1);
    memset(&in, 0, sizeof(in));
    in.pressed = PFK_BIT(PFK_R);
    in.held = PFK_BIT(PFK_R);
    app_input(&a, &in);
    CHECK_INT(a.settings_tab, 3);

    /* Settings tab pills are focusable: Up from the first row enters the tab
     * bar, Left/Right moves between tabs, Down returns to the rows. */
    a.settings_tab = 0;
    a.settings_tab_focus = 0;
    p->detail_focus = 0;
    page_settings_input(&a, PFK_UP);
    CHECK_INT(a.settings_tab_focus, 1);
    page_settings_input(&a, PFK_RIGHT);
    CHECK_INT(a.settings_tab, 1);
    CHECK_INT(a.settings_tab_focus, 1);
    page_settings_input(&a, PFK_LEFT);
    CHECK_INT(a.settings_tab, 0);
    page_settings_input(&a, PFK_DOWN);
    CHECK_INT(a.settings_tab_focus, 0);
    CHECK_INT(a.settings_tab, 0);
    page_settings_input(&a, PFK_UP);
    CHECK_INT(a.settings_tab_focus, 1);
    page_settings_input(&a, PFK_CROSS);
    CHECK_INT(a.settings_tab_focus, 0);
    a.settings_tab = 0;
    a.settings_tab_focus = 0;
    p->detail_focus = 1;
    page_settings_input(&a, PFK_UP);
    CHECK_INT(a.settings_tab_focus, 0);
    CHECK_INT(p->detail_focus, 0);
}

static void test_refresh(void)
{
    static App a;
    Page *p;
    PortInput in;

    /* L+R reloads a browsing page and leaves the selection alone. */
    memset(&a, 0, sizeof(a));
    settings_defaults(&a.cfg);
    a.depth = 1;
    p = &a.pages[0];
    p->id = PAGE_LIBRARY;
    p->load = LOADED;
    p->start = 24;
    p->scroll = 30;
    p->focus = 31;
    a.list_state = LOADED;

    memset(&in, 0, sizeof(in));
    in.held = PFK_BIT(PFK_L) | PFK_BIT(PFK_R);
    in.pressed = in.held;
    app_input(&a, &in);
    CHECK_INT(p->load, LOADING);
    CHECK_INT(p->focus, 31);
    CHECK_INT(p->scroll, 30);
    CHECK_INT(a.refresh_latch, 1);

    /* Keeping the chord held does not start a second request. */
    p->load = LOADED;
    a.list_state = LOADED;
    memset(&in, 0, sizeof(in));
    in.held = PFK_BIT(PFK_L) | PFK_BIT(PFK_R);
    app_input(&a, &in);
    CHECK_INT(p->load, LOADED);

    /* Releasing both shoulders re-arms it. */
    memset(&in, 0, sizeof(in));
    app_input(&a, &in);
    CHECK_INT(a.refresh_latch, 0);

    /* Going back reloads the page underneath in place. */
    memset(&a, 0, sizeof(a));
    settings_defaults(&a.cfg);
    a.depth = 2;
    p = &a.pages[0];
    p->id = PAGE_LIBRARY;
    p->load = LOADED;
    p->start = 12;
    p->scroll = 12;
    p->focus = 12;
    a.list_state = LOADED;
    a.pages[1].id = PAGE_SEARCH;
    a.pages[1].load = LOADED;
    app_pop(&a);
    CHECK_INT(a.depth, 1);
    CHECK_INT(p->load, LOADING);
    CHECK_INT(p->focus, 12);
    CHECK_INT(p->scroll, 12);

    /* Home and detail refresh through the same helper. */
    memset(&a, 0, sizeof(a));
    settings_defaults(&a.cfg);
    pf_strlcpy(a.cfg.conn.host, "127.0.0.1", sizeof(a.cfg.conn.host));
    pf_strlcpy(a.cfg.token, "token", sizeof(a.cfg.token));
    a.depth = 1;
    a.pages[0].id = PAGE_HOME;
    a.pages[0].load = LOADING;
    a.home_state = ERROR;
    app_refresh_page(&a);
    CHECK_INT(a.home_state, LOADING);

    memset(&a, 0, sizeof(a));
    settings_defaults(&a.cfg);
    a.depth = 1;
    p = &a.pages[0];
    p->id = PAGE_DETAIL;
    p->load = LOADED;
    p->detail_type = PF_ITEM_MOVIE;
    pf_strlcpy(p->parent_id, "movie-1", sizeof(p->parent_id));
    app_refresh_page(&a);
    CHECK_INT(p->load, LOADING);
    CHECK_INT(a.detail_state, LOADING);
}

static void test_font_bundle(void)
{
    static App a;
    char dir[400], path[400], src_path[400];
    char buf[4096];
    int in, out, n;

    font_init();
    memset(&a, 0, sizeof(a));
    settings_defaults(&a.cfg);
    a.depth = 1;
    a.pages[0].id = PAGE_SETTINGS;
    a.pages[0].load = LOADED;
    a.settings_tab = 4;             /* System */
    a.pages[0].detail_focus = 3;    /* Font */
    snprintf(dir, sizeof(dir), "%s/fonts", port_data_dir());
    port_fs_mkdir(dir);

    /* A font file with the bundled default's name is hidden from the
     * settings picker, even in a different case, so the default appears once. */
    snprintf(path, sizeof(path), "%s/dejavusans.ttf", dir);
    CHECK_INT(port_fs_write_file_atomic(path, "x", 1), PF_OK);
    page_settings_enter(&a);
    font_select("");
    page_settings_input(&a, PFK_RIGHT);
    CHECK_STR(a.cfg.ui_font, "");
    CHECK_STR(font_selected(), font_default_name());
    CHECK_INT(port_fs_remove(path), 0);

    /* With no font files at all the only choice is the bundled default. */
    a.pages[0].detail_focus = 3;
    page_settings_enter(&a);
    page_settings_input(&a, PFK_LEFT);
    CHECK_STR(a.cfg.ui_font, "");
    CHECK_STR(font_selected(), font_default_name());
    CHECK(font_has_glyph('A'));

    /* One optional face replaces the default and the next step returns to
     * the bundled default, not a missing file. */
    snprintf(path, sizeof(path), "%s/NotoSans-Regular.ttf", dir);
    snprintf(src_path, sizeof(src_path),
             "third_party/fonts/NotoSans-Regular.ttf");
    in = port_fs_open(src_path, PORT_OPEN_READ, 0);
    out = port_fs_open(path, PORT_OPEN_WRITE | PORT_OPEN_CREATE |
                             PORT_OPEN_TRUNC, 0644);
    CHECK(in >= 0 && out >= 0);
    if (in >= 0 && out >= 0) {
        while ((n = port_fs_read(in, buf, sizeof(buf))) > 0)
            CHECK_INT(port_fs_write(out, buf, n), n);
    }
    if (in >= 0) port_fs_close(in);
    if (out >= 0) port_fs_close(out);
    a.pages[0].detail_focus = 3;
    page_settings_enter(&a);
    page_settings_input(&a, PFK_RIGHT);
    CHECK_STR(a.cfg.ui_font, "NotoSans-Regular.ttf");
    CHECK_STR(font_selected(), "NotoSans-Regular.ttf");
    CHECK(font_has_glyph('A'));
    page_settings_input(&a, PFK_RIGHT);
    CHECK_STR(a.cfg.ui_font, "");
    CHECK_STR(font_selected(), font_default_name());
    CHECK(font_has_glyph('A'));

    /* A selected face that disappeared falls back to the bundled default. */
    CHECK_INT(font_select("missing-face.ttf"), -1);
    CHECK_STR(font_selected(), font_default_name());

    port_fs_remove(path);
    port_fs_rmdir(dir);
    font_select("");
}

static void test_app(void)
{
    static App app;
    int port = fake_port() + 2;
    char host[64];
    int marks0, auths0;
    int requests0;
    long long resume0;
    uint32_t seek_deadline;
    int i;

    g_app_port = port;
    if (fake_start(port, "normal") != 0) { CHECK(0); return; }
    system("rm -rf build/test-app");
    snprintf(host, sizeof(host), "http://127.0.0.1:%d", port);
    setenv("JELLYFIN_HOST", host, 1);
    setenv("JELLYFIN_USER", "admin", 1);
    setenv("JELLYFIN_PASSWORD", "secret", 1);
    unsetenv("AGLANTHA_NO_AUTOCONN");
    unsetenv("AGLANTHA_OSK_TEXT");

    CHECK_INT(port_gfx_init(), PF_OK);
    CHECK_INT(app_init(&app, "build/test-app"), PF_OK);
    CHECK(app_wait(&app, pred_home_loaded, 12000));
    CHECK_INT(app.home.library_count, 3);
    CHECK_INT(app.home.resume_count, 2);
    CHECK_INT(app.home.nextup_count, 1);
    CHECK_INT(app.home.latest_count, 5);
    CHECK(strlen(app.cfg.token) > 0);

    /* A reload after the library list changed prunes stale saved ids. */
    settings_library_set_visible(&app.cfg, "removed-library", 0);
    settings_library_set_recent(&app.cfg, "removed-recent", 0);
    app_tap(&app, PFK_SQUARE);
    CHECK(app_wait(&app, pred_home_loaded, 12000));
    CHECK_INT(settings_library_visible(&app.cfg, "removed-library"), 1);
    CHECK_INT(settings_library_recent_shown(&app.cfg, "removed-recent"), 1);

    /* Home lanes: Libraries, Continue watching, Next up, then one Recently
     * added lane per library; the two visibility submenus are independent. */
    {
        const Item *items = NULL;
        const char *label = NULL;
        int i;
        CHECK_INT(page_home_section_count(&app), 6);
        CHECK_INT(page_home_section_items(&app, 0, &items, &label), 3);
        CHECK_STR(label, "Libraries");
        CHECK_INT(page_home_section_items(&app, 1, &items, &label), 2);
        CHECK_STR(label, "Continue watching");
        CHECK_INT(page_home_section_items(&app, 2, &items, &label), 1);
        CHECK_STR(label, "Next up");
        CHECK_INT(page_home_section_items(&app, 3, &items, &label), 1);
        CHECK_STR(label, "Recently added in Movies");
        CHECK_STR(items[0].name, "Night Train");
        CHECK_INT(page_home_section_items(&app, 4, &items, &label), 3);
        CHECK_STR(label, "Recently added in Shows");
        CHECK_STR(items[0].name, "Northern Lights");
        CHECK_INT(page_home_section_items(&app, 5, &items, &label), 1);
        CHECK_STR(label, "Recently added in Music");
        CHECK_STR(items[0].name, "Winter Signals");

        /* Settings -> Library -> Visible libraries: hiding Shows removes its
         * chip and its Recently added lane. */
        app_tap(&app, PFK_SELECT);
        CHECK_INT(app_page(&app)->id, PAGE_SETTINGS);
        app_tap(&app, PFK_R);
        app_tap(&app, PFK_R);
        CHECK_INT(app.settings_tab, 2);
        CHECK_INT(app_page(&app)->detail_focus, 0);
        app_tap(&app, PFK_CROSS);
        CHECK_INT(app.settings_lib_menu, 1);
        app_tap(&app, PFK_DOWN);
        CHECK_INT(app.settings_lib_focus, 1);
        app_tap(&app, PFK_CROSS);
        CHECK_INT(settings_library_visible(&app.cfg, "lib-shows"), 0);
        CHECK_INT(settings_library_recent_shown(&app.cfg, "lib-shows"), 0);
        CHECK_INT(page_home_section_count(&app), 5);
        CHECK_INT(page_home_section_items(&app, 3, &items, &label), 1);
        CHECK_STR(label, "Recently added in Movies");
        CHECK_INT(page_home_section_items(&app, 4, &items, &label), 1);
        CHECK_STR(label, "Recently added in Music");

        /* Circle closes the submenu back to Settings, not the page. */
        app_tap(&app, PFK_CIRCLE);
        CHECK_INT(app.settings_lib_menu, 0);
        CHECK_INT(app_page(&app)->id, PAGE_SETTINGS);
        app_tap(&app, PFK_CROSS);
        CHECK_INT(app.settings_lib_menu, 1);
        app_tap(&app, PFK_DOWN);
        app_tap(&app, PFK_CROSS);
        CHECK_INT(settings_library_visible(&app.cfg, "lib-shows"), 1);
        app_tap(&app, PFK_CIRCLE);
        CHECK_INT(app_page(&app)->id, PAGE_SETTINGS);

        /* Home: recently added hides only the lane, leaving the Libraries
         * chip and the library's visibility setting alone. */
        for (i = 0; i < 3; i++) app_tap(&app, PFK_DOWN);
        CHECK_INT(app_page(&app)->detail_focus, 3);
        app_tap(&app, PFK_CROSS);
        CHECK_INT(app.settings_lib_menu, 2);
        app_tap(&app, PFK_DOWN);
        app_tap(&app, PFK_CROSS);
        CHECK_INT(settings_library_recent_shown(&app.cfg, "lib-shows"), 0);
        CHECK_INT(settings_library_visible(&app.cfg, "lib-shows"), 1);
        CHECK_INT(page_home_section_count(&app), 5);
        CHECK_INT(page_home_section_items(&app, 0, &items, &label), 3);
        CHECK_STR(label, "Libraries");
        CHECK_INT(page_home_section_items(&app, 3, &items, &label), 1);
        CHECK_STR(label, "Recently added in Movies");
        CHECK_INT(page_home_section_items(&app, 4, &items, &label), 1);
        CHECK_STR(label, "Recently added in Music");
        app_tap(&app, PFK_CROSS);
        CHECK_INT(settings_library_recent_shown(&app.cfg, "lib-shows"), 1);
        app_tap(&app, PFK_CIRCLE);
        CHECK_INT(app_page(&app)->id, PAGE_SETTINGS);
        app_tap(&app, PFK_L);
        app_tap(&app, PFK_L);
        CHECK_INT(app.settings_tab, 0);
        app_tap(&app, PFK_CIRCLE);
        CHECK_INT(app_page(&app)->id, PAGE_HOME);
        CHECK_INT(page_home_section_count(&app), 6);
    }

    /* The reconnect screen uses the SSID, falling back to generic Wi-Fi. */
    {
        char wifi[64];
        host_net_set_name("Home Wi-Fi");
        CHECK_INT(port_net_connection_name(wifi, sizeof(wifi)), 1);
        CHECK_STR(wifi, "Home Wi-Fi");
        host_net_set_name("");
        CHECK_INT(port_net_connection_name(wifi, sizeof(wifi)), 0);
        host_net_set_name("Home Wi-Fi");
    }

    /* Diagnostics log follows the newest lines on open, pauses when the
     * user scrolls up, and resumes following at the bottom. */
    {
        int i, bottom;
        for (i = 0; i < 30; i++) pf_logf("diag scroll seed %d", i);
        app_push(&app, PAGE_DIAGNOSTICS, "Diagnostics");
        app_enter_page(&app, app_page(&app));
        app_pump(&app, 1);
        CHECK_INT(app.diag_follow, 1);
        CHECK(app.diag_max_scroll > 0);
        CHECK_INT(app.diag_scroll, app.diag_max_scroll);
        bottom = app.diag_scroll;
        app_tap(&app, PFK_UP);
        CHECK_INT(app.diag_follow, 0);
        CHECK_INT(app.diag_scroll, bottom - 1);
        for (i = 0; i < 4; i++) pf_logf("diag scroll extra %d", i);
        app_pump(&app, 1);
        CHECK_INT(app.diag_follow, 0);
        CHECK_INT(app.diag_scroll, bottom - 1);
        CHECK(app.diag_max_scroll > bottom);
        while (app.diag_scroll < app.diag_max_scroll)
            app_tap(&app, PFK_DOWN);
        CHECK_INT(app.diag_follow, 1);
        CHECK_INT(app.diag_scroll, app.diag_max_scroll);
        pf_logf("diag scroll latest");
        app_pump(&app, 1);
        CHECK_INT(app.diag_scroll, app.diag_max_scroll);
        app_tap(&app, PFK_CIRCLE);
        CHECK_INT(app_page(&app)->id, PAGE_HOME);
    }

    /* A dead link is a reconnect screen, not a Jellyfin failure: the failed
     * load enters the wait and the page reloads when the link returns. */
    host_net_set(PORT_NET_DOWN);
    app.home_state = LOAD_IDLE;
    app_load_home(&app);
    CHECK(app_wait(&app, pred_net_waiting, 4000));
    CHECK_INT(app.home_state != ERROR, 1);
    host_net_set(PORT_NET_CONNECTED);
    CHECK(app_wait(&app, pred_home_loaded, 5000));
    CHECK_INT(app.net_waiting, 0);

    /* Only the worker's exact offline text takes the reconnect path. */
    CHECK_INT(nw_error_is_offline(NW_ERR_OFFLINE), 1);
    CHECK_INT(nw_error_is_offline("Cannot reach 127.0.0.1:8096"), 0);
    CHECK_INT(nw_error_is_offline(NULL), 0);

    /* An APCTL state stuck in "connecting" must be reset instead of waiting
     * forever for a transition that never comes. */
    {
        int disconnects = host_net_disconnect_count();
        host_net_set(PORT_NET_CONNECTING);
        app.net_state_seen = 1;
        app.net_state = PORT_NET_CONNECTING;
        app.net_state_at = port_now_ms() - 20000u;
        app.net_link_reset_at = 0;
        app.last_net_poll = port_now_ms() - 5000u;
        app_pump(&app, 1);
        CHECK_INT(host_net_disconnect_count(), disconnects + 1);
        CHECK_INT(port_net_state(), PORT_NET_DOWN);
        host_net_set(PORT_NET_CONNECTED);
        app.last_net_poll = port_now_ms() - 5000u;
        app_pump(&app, 1);
    }

    /* A stream failing while APCTL still claims GOT_IP also resets the link. */
    {
        int disconnects = host_net_disconnect_count();
        uint32_t now = port_now_ms();
        host_net_set(PORT_NET_CONNECTED);
        app.net_state_seen = 1;
        app.net_state = PORT_NET_CONNECTED;
        app.net_state_at = now;
        app.net_link_reset_at = 0;
        app.last_net_poll = now - 5000u;
        nw_lock(app.worker);
        app.worker->stream_fail_at = now - 11000u;
        app.worker->stream_fail_count = 3;
        nw_unlock(app.worker);
        app_pump(&app, 1);
        CHECK_INT(host_net_disconnect_count(), disconnects + 1);
        CHECK_INT(port_net_state(), PORT_NET_DOWN);
        nw_lock(app.worker);
        app.worker->stream_fail_at = 0;
        app.worker->stream_fail_count = 0;
        nw_unlock(app.worker);
        host_net_set(PORT_NET_CONNECTED);
        app.last_net_poll = port_now_ms() - 5000u;
        app_pump(&app, 1);
    }

    /* Poster preload pages through the server's items and fills the pack.
     * It runs in batches behind browsing work, so pump the frame loop while
     * waiting for it to finish. */
    {
        NwStats before, st;
        int waited = 0;
        memset(&st, 0, sizeof(st));
        nw_get_stats(app.worker, &before);
        nw_preload_toggle(app.worker);
        for (;;) {
            app_pump(&app, 1);
            nw_get_stats(app.worker, &st);
            if (!st.preload_active || waited >= 20000) break;
            port_sleep_ms(5);
            waited += 5;
        }
        CHECK_INT(st.preload_active, 0);
        CHECK(st.preload_total > 0);
        CHECK_INT(st.preload_done, st.preload_total);
        CHECK(st.cache_entries > before.cache_entries);
    }

    marks0 = fake_stat("marks", 0);
    resume0 = fake_resume("m1");
    CHECK(resume0 > 0);

    /* Global search from Home: Start opens the screen, the OSK seam types a
     * query, and the hits span both libraries, grouped by type. */
    app_tap(&app, PFK_START);
    CHECK_INT(app_page(&app)->id, PAGE_SEARCH);
    CHECK_INT(app_page(&app)->query[0], 0);
    setenv("AGLANTHA_OSK_TEXT", "night", 1);
    app_tap(&app, PFK_START);
    CHECK(app_wait(&app, pred_search_loaded, 12000));
    CHECK_INT(app.search.count, PF_SEARCH_ITEMS);
    CHECK_INT(app.search.total, 20);
    CHECK_INT(app_page(&app)->start, 0);
    CHECK_STR(app.cfg.recent_searches[0], "night");
    CHECK_INT(item_search_group(app.search.items[0].type), 0);   /* Movies first */
    CHECK_INT(app_page(&app)->total, 20);
    for (i = 0; i < 9; i++) app_tap(&app, PFK_DOWN);
    CHECK(app_page(&app)->focus > 0);
    CHECK(app_page(&app)->scroll > 0);
    app_tap(&app, PFK_R);
    CHECK(app_wait(&app, pred_search_page1, 12000));
    CHECK_INT(app.search.count, 4);
    CHECK_INT(app.search.start, PF_SEARCH_ITEMS);
    app_tap(&app, PFK_L);
    CHECK(app_wait(&app, pred_search_page0, 12000));
    CHECK_INT(app.search.count, PF_SEARCH_ITEMS);

    /* Cross opens the focused hit; Circle returns to the results. */
    app_page(&app)->focus = 0;
    app_tap(&app, PFK_CROSS);
    CHECK(app_wait(&app, pred_detail_loaded, 12000));
    CHECK_INT(app.detail.item.type, PF_ITEM_MOVIE);
    app_tap(&app, PFK_CIRCLE);
    CHECK_INT(app_page(&app)->id, PAGE_SEARCH);

    /* Square edits; an empty query returns to the recent-search list and a
     * recent entry loads it again. */
    setenv("AGLANTHA_OSK_TEXT", "", 1);
    app_tap(&app, PFK_SQUARE);
    app_pump(&app, 3);
    CHECK_INT(app_page(&app)->query[0], 0);
    app_tap(&app, PFK_CROSS);
    CHECK(app_wait(&app, pred_search_loaded, 12000));
    CHECK_STR(app_page(&app)->query, "night");
    unsetenv("AGLANTHA_OSK_TEXT");
    app_tap(&app, PFK_CIRCLE);
    CHECK_INT(app_page(&app)->id, PAGE_HOME);

    /* Open the Movies library. */
    app_tap(&app, PFK_CROSS);
    CHECK(app_wait(&app, pred_list_loaded, 12000));
    CHECK_INT(app_page(&app)->id, PAGE_LIBRARY);
    CHECK_INT(app.list.count, 3);

    /* Per-library search stays available from Triangle > Search this
     * library; clearing it restores the list. */
    setenv("AGLANTHA_OSK_TEXT", "Quiet", 1);
    app_tap(&app, PFK_TRIANGLE);
    CHECK_INT(app_page(&app)->menu, 2);
    for (i = 0; i < PF_FILTER_COUNT; i++) app_tap(&app, PFK_DOWN);
    CHECK_INT(app_page(&app)->menu_focus, PF_FILTER_COUNT);
    app_tap(&app, PFK_CROSS);
    for (i = 0; i < 300; i++) {
        app_pump(&app, 1);
        if (app.list_state == LOADED && app.list.count == 1 &&
            !strcmp(app_page(&app)->query, "Quiet")) break;
    }
    CHECK_INT(app.list.count, 1);
    CHECK_STR(app.list.items[0].name, "The Quiet Harbour");
    setenv("AGLANTHA_OSK_TEXT", "", 1);
    app_tap(&app, PFK_TRIANGLE);
    for (i = 0; i < PF_FILTER_COUNT; i++) app_tap(&app, PFK_DOWN);
    app_tap(&app, PFK_CROSS);
    for (i = 0; i < 300; i++) {
        app_pump(&app, 1);
        if (app.list_state == LOADED && app.list.count == 3 &&
            !app_page(&app)->query[0]) break;
    }
    CHECK_INT(app.list.count, 3);
    unsetenv("AGLANTHA_OSK_TEXT");

    /* Start from a library opens the same screen scoped to that library, and
     * Triangle switches to all libraries. */
    app_tap(&app, PFK_START);
    CHECK_INT(app_page(&app)->id, PAGE_SEARCH);
    CHECK_STR(app_page(&app)->scope_name, "Movies");
    CHECK_INT(app_page(&app)->search_scope, 0);
    app_tap(&app, PFK_TRIANGLE);
    CHECK_INT(app_page(&app)->search_scope, 1);
    setenv("AGLANTHA_OSK_TEXT", "night", 1);
    app_tap(&app, PFK_START);
    CHECK(app_wait(&app, pred_search_loaded, 12000));
    CHECK(app.search.total >= 9);
    for (i = 0; i < app.search.count; i++)
        CHECK_INT(app.search.items[i].type, PF_ITEM_MOVIE);
    unsetenv("AGLANTHA_OSK_TEXT");
    app_tap(&app, PFK_CIRCLE);
    CHECK_INT(app_page(&app)->id, PAGE_LIBRARY);

    /* Move to The Quiet Harbour (index 2, has a resume point). */
    app_tap(&app, PFK_RIGHT);
    app_tap(&app, PFK_RIGHT);
    app_tap(&app, PFK_CROSS);
    CHECK(app_wait(&app, pred_detail_loaded, 12000));
    CHECK_STR(app.detail.item.name, "The Quiet Harbour");
    CHECK(app.detail.item.position_ticks > 0);

    /* Play with a saved position asks first; Continue resumes it.  The prompt
     * must not touch marks, resume or the decoders itself. */
    app_tap(&app, PFK_CROSS);
    CHECK_INT(app_page(&app)->resume_prompt, 1);
    CHECK(app_page(&app)->resume_ticks > 0);
    CHECK_INT(app_page(&app)->resume_focus, 0);
    app_tap(&app, PFK_CROSS);
    CHECK(app_wait(&app, pred_player, 1000));
    CHECK_INT(app_page(&app)->resume_prompt, 0);
    app_pump(&app, 5);
    CHECK_INT(fake_stat("marks", 0), marks0);
    CHECK_INT(fake_resume("m1"), resume0);
    CHECK_INT(app.detail.item.played, 0);
    CHECK_INT(port_decode_calls(), 0);
    CHECK_INT(port_audio_calls(), 0);
    app_tap(&app, PFK_CIRCLE);
    app_pump(&app, 3);
    CHECK_INT(app_page(&app)->id, PAGE_DETAIL);
    /* Returning from the player refreshes the detail asynchronously. */
    CHECK(app_wait(&app, pred_detail_loaded, 12000));

    /* There is a single Play button; a saved position moves the choice into
     * its popup, so Right goes straight to Watched. */
    CHECK_INT(app_page(&app)->detail_focus, 0);
    app_tap(&app, PFK_RIGHT);
    CHECK_INT(app_page(&app)->detail_focus, 3);   /* Watched */
    app_tap(&app, PFK_LEFT);
    CHECK_INT(app_page(&app)->detail_focus, 0);   /* Play / Resume */

    /* Watched and favourite marks (fake server only). */
    app_tap(&app, PFK_SQUARE);
    CHECK(wait_marks(marks0, 4000));
    CHECK(app_wait(&app, pred_detail_played, 4000));
    app_tap(&app, PFK_SQUARE);
    CHECK(wait_marks(marks0 + 1, 4000));
    CHECK(app_wait(&app, pred_detail_unplayed, 4000));
    app_tap(&app, PFK_TRIANGLE);
    CHECK(wait_marks(marks0 + 2, 4000));
    CHECK(app_wait(&app, pred_detail_favorite, 4000));
    app_tap(&app, PFK_TRIANGLE);
    CHECK(wait_marks(marks0 + 3, 4000));

    /* Arrow keys move through the action grid, skipping empty tiles. */
    CHECK_INT(app_page(&app)->detail_focus, 0);
    app_tap(&app, PFK_RIGHT);
    CHECK_INT(app_page(&app)->detail_focus, 3);   /* Watched */
    app_tap(&app, PFK_DOWN);
    CHECK_INT(app_page(&app)->detail_focus, 2);   /* Subtitles */
    app_tap(&app, PFK_UP);
    CHECK_INT(app_page(&app)->detail_focus, 3);   /* Watched */
    app_tap(&app, PFK_LEFT);
    CHECK_INT(app_page(&app)->detail_focus, 0);   /* Play */
    app_tap(&app, PFK_DOWN);
    CHECK_INT(app_page(&app)->detail_focus, 1);   /* Audio */

    /* Audio button opens a track popup with the server-selected track in
     * focus; confirming it keeps that track. */
    app_tap(&app, PFK_CROSS);
    CHECK_INT(app_page(&app)->menu, 1);
    CHECK_INT(app_page(&app)->menu_focus, 1);
    app_tap(&app, PFK_CROSS);
    CHECK_INT(app_page(&app)->menu, 0);
    CHECK(app.detail.track_count >= 2);
    CHECK_STR(app.cfg.audio_lang, "jpn");

    /* Subtitles button opens its own popup including an Off entry. */
    app_tap(&app, PFK_RIGHT);
    CHECK_INT(app_page(&app)->detail_focus, 2);   /* Subtitles */
    app_tap(&app, PFK_CROSS);
    CHECK_INT(app_page(&app)->menu, 2);
    CHECK_INT(app_page(&app)->menu_focus, 0);
    app_tap(&app, PFK_DOWN);
    CHECK_INT(app_page(&app)->menu_focus, 1);
    app_tap(&app, PFK_CROSS);
    CHECK_INT(app_page(&app)->menu, 0);
    CHECK_STR(app.cfg.sub_lang, "eng");

    /* Start over in the resume popup plays the same item from the top,
     * ignoring the saved position.  The marks above cleared it, so put one
     * back first. */
    app.detail.item.position_ticks = 10LL * 10000000LL;
    app_page(&app)->detail_focus = 0;
    app_tap(&app, PFK_CROSS);
    CHECK_INT(app_page(&app)->resume_prompt, 1);
    CHECK_INT(app_page(&app)->resume_focus, 0);
    app_tap(&app, PFK_DOWN);
    CHECK_INT(app_page(&app)->resume_focus, 1);
    app_tap(&app, PFK_CROSS);
    CHECK(app_wait(&app, pred_player, 1000));
    CHECK_INT(app.player_item.position_ticks, 0);
    app_tap(&app, PFK_CIRCLE);
    app_pump(&app, 3);
    CHECK_INT(app_page(&app)->id, PAGE_DETAIL);

    app_tap(&app, PFK_CIRCLE);
    CHECK_INT(app_page(&app)->id, PAGE_LIBRARY);

    /* Settings tabs: switch from Account to System and change the theme. */
    app_tap(&app, PFK_SELECT);
    CHECK_INT(app_page(&app)->id, PAGE_SETTINGS);
    CHECK_INT(app.settings_tab, 0);
    app_tap(&app, PFK_R);
    CHECK_INT(app.settings_tab, 1);
    app_tap(&app, PFK_R);
    CHECK_INT(app.settings_tab, 2);
    app_tap(&app, PFK_R);
    CHECK_INT(app.settings_tab, 3);
    app_tap(&app, PFK_R);
    CHECK_INT(app.settings_tab, 4);
    app_tap(&app, PFK_L);
    CHECK_INT(app.settings_tab, 3);
    app_tap(&app, PFK_R);
    app_tap(&app, PFK_RIGHT);
    CHECK_INT(app.cfg.theme, PF_THEME_MIDNIGHT);
    app_tap(&app, PFK_DOWN);
    app_tap(&app, PFK_RIGHT);
    CHECK_INT(app.cfg.ui_size, 1);
    app_tap(&app, PFK_RIGHT);
    CHECK_INT(app.cfg.ui_size, 2);
    app_tap(&app, PFK_RIGHT);
    CHECK_INT(app.cfg.ui_size, 0);
    app_pump(&app, 40);
    app_tap(&app, PFK_SELECT);
    CHECK_INT(app_page(&app)->id, PAGE_LIBRARY);
    app_pump(&app, 30);

    /* Restart the app from disk: theme, token and cache survive. */
    auths0 = fake_stat("auths", 0);
    app_shutdown(&app);
    CHECK_INT(port_thread_count(), 0);
    memset(&app, 0, sizeof(app));
    CHECK_INT(app_init(&app, "build/test-app"), PF_OK);
    CHECK_INT(app.cfg.theme, PF_THEME_MIDNIGHT);
    CHECK(strlen(app.cfg.token) > 0);
    CHECK_STR(app.cfg.recent_searches[0], "night");
    CHECK_STR(app.cfg.recent_searches[1], "Quiet");
    CHECK(app_wait(&app, pred_home_loaded, 12000));
    CHECK_INT(fake_stat("auths", 0), auths0);

    /* Suspend/resume refreshes the current screen. */
    host_suspend_simulate();
    app_pump(&app, 1);
    CHECK_INT(app.home_state, LOADING);
    CHECK(app_wait(&app, pred_home_loaded, 12000));

    /* In-app server editing through the system keyboard path. */
    app_tap(&app, PFK_SELECT);
    CHECK_INT(app_page(&app)->id, PAGE_SETTINGS);
    app_tap(&app, PFK_R);
    CHECK_INT(app.settings_tab, 1);
    setenv("AGLANTHA_OSK_TEXT", "10.9.8.7", 1);
    app_tap(&app, PFK_CROSS);
    app_pump(&app, 3);
    CHECK_STR(app.cfg.conn.host, "10.9.8.7");
    setenv("AGLANTHA_OSK_TEXT", "127.0.0.1", 1);
    app_tap(&app, PFK_CROSS);
    app_pump(&app, 3);
    CHECK_STR(app.cfg.conn.host, "127.0.0.1");
    unsetenv("AGLANTHA_OSK_TEXT");

    /* Save the edited server settings and reconnect from the same screen. */
    auths0 = fake_stat("auths", 0);
    app_tap(&app, PFK_L);
    CHECK_INT(app.settings_tab, 0);
    for (i = 0; i < 2; i++) app_tap(&app, PFK_DOWN);
    app_tap(&app, PFK_CROSS);
    for (i = 0; i < 300; i++) {
        app_pump(&app, 1);
        if (fake_stat("auths", 0) > auths0) break;
    }
    app_pump(&app, 5);
    CHECK(fake_stat("auths", 0) > auths0);
    CHECK(strlen(app.cfg.token) > 0);
    app_tap(&app, PFK_SELECT);
    CHECK_INT(app_page(&app)->id, PAGE_HOME);

    /* The UI stays responsive while a slow network request is in flight. */
    fake_delay(400);
    app.frame_ms_max = 0;
    app_tap(&app, PFK_SQUARE);
    CHECK_INT(app.home_state, LOADING);
    for (i = 0; i < 30; i++) app_pump(&app, 1);
    CHECK(app.frame_ms_max < 60);
    CHECK(app_wait(&app, pred_home_loaded, 12000));
    CHECK_INT(app.home.library_count, 3);
    fake_delay(0);

    /* Steady-state frames do not allocate. */
    app_pump(&app, 90);
    pf_mem_reset_stats();
    app_pump(&app, 60);
    CHECK_INT(pf_mem_stats().allocs, 0);

    /* Wi-Fi/server loss: a clear error, then a retry that re-authenticates. */
    fake_stop();
    app_tap(&app, PFK_SQUARE);
    CHECK(app_wait(&app, pred_home_error, 15000));
    CHECK_INT(app_page(&app)->id, PAGE_HOME);
    if (fake_start(port, "normal") != 0) { CHECK(0); app_shutdown(&app); return; }
    auths0 = fake_stat("auths", 0);
    app_tap(&app, PFK_CROSS);
    CHECK(app_wait(&app, pred_home_loaded, 15000));
    CHECK(fake_stat("auths", 0) > auths0);
    CHECK(strlen(app.cfg.token) > 0);

    CHECK_INT(port_decode_calls(), 0);
    CHECK_INT(port_audio_calls(), 0);

    /* Repeated seek presses update the preview target without restarting the
     * stream until the debounce interval has elapsed. */
    pf_strlcpy(app.player_item.id, "m1", sizeof(app.player_item.id));
    app.player_item.runtime_ticks = 3600LL * 10000000LL;
    app.video_state = 2;
    requests0 = fake_stat("requests", 0);
    app_seek_playback(&app, 10LL * 10000000LL);
    seek_deadline = app.video_seek_at;
    app_seek_playback(&app, 20LL * 10000000LL);
    CHECK_INT(app.video_seek_pending, 1);
    CHECK_INT(app.video_seeking, 0);
    CHECK_INT(app.video_seek_ticks, 20LL * 10000000LL);
    CHECK((int32_t)(app.video_seek_at - seek_deadline) >= 0);
    CHECK_INT(fake_stat("requests", 0), requests0);

    /* Playback reporting: start, periodic progress, and stop on leaving the
     * player all reach the server and update the resume point. */
    {
        int playing0 = fake_stat("playing", 0);
        int progress0 = fake_stat("progress", 0);
        int stopped0 = fake_stat("stopped", 0);

        memset(&app.report, 0, sizeof(app.report));
        pf_strlcpy(app.report.item_id, "m1", sizeof(app.report.item_id));
        pf_strlcpy(app.report.media_source_id, "m1",
                   sizeof(app.report.media_source_id));
        pf_strlcpy(app.report.play_session_id, "session-1",
                   sizeof(app.report.play_session_id));
        app.report.direct = 0;
        app.report.audio_stream = 1;
        app.report.sub_stream = -1;
        app.report_active = 1;
        app.report_started = 0;
        app.report_runtime = 3600LL * 10000000LL;
        app.report_at = port_now_ms();
        app.playback.start_ticks = 10LL * 10000000LL;
        app.video_state = 2;
        app.video_paused = 0;
        app.video_seek_pending = 0;
        app.video_seeking = 0;
        app_pump(&app, 2);
        for (i = 0; i < 250 && fake_stat("playing", 0) <= playing0; i++)
            port_sleep_ms(20);
        CHECK_INT(fake_stat("playing", 0), playing0 + 1);

        app.report_at = port_now_ms() - 1;
        app_pump(&app, 1);
        for (i = 0; i < 250 && fake_stat("progress", 0) <= progress0; i++)
            port_sleep_ms(20);
        CHECK_INT(fake_stat("progress", 0), progress0 + 1);

        app.playback.start_ticks = 20LL * 10000000LL;
        app.report_position = 20LL * 10000000LL;
        app_push(&app, PAGE_PLAYER, "Playback");
        app_pop(&app);
        for (i = 0; i < 250 && fake_stat("stopped", 0) <= stopped0; i++)
            port_sleep_ms(20);
        CHECK_INT(fake_stat("stopped", 0), stopped0 + 1);
        CHECK_INT(fake_resume("m1"), 20LL * 10000000LL);
        CHECK_INT(app.report_active, 0);
        CHECK_INT(app.video_state, 0);
    }

    /* Suspending clears Now Playing before the console sleeps; resuming brings
     * the item back with a progress report and keeps the report state. */
    {
        int stopped0 = fake_stat("stopped", 0);
        int progress0 = fake_stat("progress", 0);

        app_push(&app, PAGE_PLAYER, "Playback");
        app_test_playing(&app, 40LL * 10000000LL);
        app_pump(&app, 1);
        host_suspend_before();
        CHECK_INT(fake_stat("stopped", 0), stopped0 + 1);
        CHECK_INT(app.report_active, 1);
        CHECK_INT(app.report_started, 1);

        host_suspend_simulate();
        app_pump(&app, 1);
        for (i = 0; i < 250 && fake_stat("progress", 0) <= progress0; i++)
            port_sleep_ms(20);
        CHECK_INT(fake_stat("progress", 0), progress0 + 1);
        app_pop(&app);
        CHECK_INT(app.report_active, 0);
    }

    /* Quitting while playing must reach the server before the port may end the
     * process: the PSP exit callback leaves the moment port_exit_saved() runs. */
    {
        int stopped0 = settle_stopped(&app);

        app_push(&app, PAGE_PLAYER, "Playback");
        app_test_playing(&app, 50LL * 10000000LL);
        app_pump(&app, 1);
        g_exit_saved_stopped = -1;
        host_set_exit_saved_hook(record_exit_saved, NULL);
        app_shutdown(&app);
        host_set_exit_saved_hook(NULL, NULL);
        CHECK_INT(g_exit_saved_stopped, stopped0 + 1);
        CHECK_INT(fake_stat("stopped", 0), stopped0 + 1);
        CHECK_INT(port_thread_count(), 0);
    }

    fake_stop();
    unsetenv("JELLYFIN_HOST");
    unsetenv("JELLYFIN_USER");
    unsetenv("JELLYFIN_PASSWORD");
}

static int pred_music_list(App *a)
{
    Page *p = app_page(a);
    return p && p->id == PAGE_LIBRARY && p->load == LOADED && a->list.count > 0;
}

static int pred_music_ready(App *a)
{
    return a->music_track_state == LOADED && a->music_track_count > 0;
}

static int pred_audio_ready(App *a)
{
    return a->music_audio_state == 2;
}

static void test_music_app(void)
{
    static App app;
    int port = fake_port() + 3;
    char host[64];
    int i;

    if (fake_start(port, "normal") != 0) { CHECK(0); return; }
    system("rm -rf build/test-music-app");
    snprintf(host, sizeof(host), "http://127.0.0.1:%d", port);
    setenv("JELLYFIN_HOST", host, 1);
    setenv("JELLYFIN_USER", "admin", 1);
    setenv("JELLYFIN_PASSWORD", "secret", 1);
    unsetenv("AGLANTHA_NO_AUTOCONN");
    unsetenv("AGLANTHA_OSK_TEXT");
    CHECK_INT(port_gfx_init(), PF_OK);
    CHECK_INT(app_init(&app, "build/test-music-app"), PF_OK);
    CHECK(app_wait(&app, pred_home_loaded, 12000));
    CHECK_INT(app.home.library_count, 3);

    /* Open the music library and the first artist. */
    app_open_library(&app, &app.home.libraries[2]);
    CHECK(app_wait(&app, pred_music_list, 12000));
    CHECK_INT(app.list.count, 2);
    CHECK_INT(app.list.items[0].type, PF_ITEM_ARTIST);
    app_open_detail(&app, &app.list.items[0]);
    CHECK(app_wait(&app, pred_detail_loaded, 12000));
    for (i = 0; i < 400 && app.music_album_state != LOADED; i++)
        app_pump(&app, 1);
    CHECK_INT(app.music_album_state, LOADED);
    CHECK_INT(app.music_album_count, 1);

    /* Open the album and play its tracks through the audio worker. */
    app_open_detail(&app, &app.music_albums[0]);
    CHECK(app_wait(&app, pred_detail_loaded, 12000));
    CHECK(app_wait(&app, pred_music_ready, 12000));
    CHECK_INT(app.music_track_count, 3);
    CHECK_INT(app.music_tracks[0].track_number, 1);
    app_music_play_list(&app, app.music_tracks, app.music_track_count, 0);
    CHECK(app_wait(&app, pred_audio_ready, 12000));
    CHECK_INT(app.music_queue_count, 3);
    CHECK_INT(app.music_queue_index, 0);
    CHECK(app_music_current(&app) != NULL);
    CHECK(strlen(app.music_item.name) > 0);
    CHECK_INT(port_audio_playing(), 1);
    CHECK(app.music_pos_ticks >= 0);

    /* The bar opens the now-playing page; transport and queue controls work. */
    app_tap(&app, PFK_SELECT);
    CHECK_INT(app_page(&app)->id, PAGE_NOW_PLAYING);
    app_tap(&app, PFK_CROSS);
    CHECK_INT(app.music_paused, 1);
    app_tap(&app, PFK_CROSS);
    CHECK_INT(app.music_paused, 0);
    app_tap(&app, PFK_RIGHT);
    CHECK(app.music_pos_ticks > 0);
    app_tap(&app, PFK_SQUARE);
    CHECK_INT(app.music_shuffle, 1);
    app_tap(&app, PFK_TRIANGLE);
    CHECK_INT(app.music_repeat, MUSIC_REPEAT_ALL);
    app_tap(&app, PFK_DOWN);
    CHECK_INT(app_page(&app)->menu, 3);
    app_tap(&app, PFK_LEFT);
    CHECK_INT(app_page(&app)->music_focus, 0);
    app_tap(&app, PFK_CIRCLE);
    CHECK_INT(app_page(&app)->menu, 0);
    app_tap(&app, PFK_R);
    CHECK(app.music_queue_index >= 0);
    app_tap(&app, PFK_L);
    CHECK(app.music_audio_state == 1 || app.music_audio_state == 2);
    app_tap(&app, PFK_CIRCLE);
    CHECK_INT(app_page(&app)->id, PAGE_DETAIL);

    app_music_stop(&app);
    CHECK_INT(port_audio_playing(), 0);
    app_shutdown(&app);
    CHECK_INT(port_thread_count(), 0);
    fake_stop();
    unsetenv("JELLYFIN_HOST");
    unsetenv("JELLYFIN_USER");
    unsetenv("JELLYFIN_PASSWORD");
}

static void test_integration(void)
{
    PfConnConfig c;
    const char *const files[] = { "run/jellyfin.txt", ".jellyfin", "jellyfin.txt" };
    const char *source = NULL;
    const char *enabled = getenv("AGLANTHA_RUN_INTEGRATION");
    Settings s;
    ApiCtx ctx;
    char err[API_ERR_MAX];
    HomeData home;
    ListData list;
    ItemDetail detail;

    if (!enabled || strcmp(enabled, "1") != 0) {
        printf("integration: skipped (set AGLANTHA_RUN_INTEGRATION=1 to run)\n");
        return;
    }
    if (pf_conn_load_auto(&c, files, 3, &source) != PF_OK) {
        printf("integration: skipped (no JELLYFIN_HOST or connection file)\n");
        return;
    }
    settings_defaults(&s);
    s.conn = c;
    pf_strlcpy(s.conn.device_name, "aglantha-integration", sizeof(s.conn.device_name));
    /* A stable id: every run must reuse one Jellyfin device instead of
     * creating a new random one in the account each `make test`. */
    pf_strlcpy(s.device_id, "aglantha-integration", sizeof(s.device_id));
    api_init(&ctx, &s);
    err[0] = 0;
    CHECK_INT(api_public_info(&ctx, err, sizeof(err)), PF_OK);
    printf("integration: %s %s (%s)\n", ctx.session.server_name, ctx.session.server_version,
           source ? source : "environment");
    CHECK_INT(api_authenticate(&ctx, err, sizeof(err)), PF_OK);
    CHECK(ctx.session.token[0] != 0);
    {
        PfResult hr = api_home(&ctx, &home, API_HOME_LIBS | API_HOME_RESUME |
                               API_HOME_NEXTUP | API_HOME_LATEST, err, sizeof(err));
        if (hr != PF_OK) fprintf(stderr, "integration home error: %s\n", err);
        CHECK_INT(hr, PF_OK);
    }
    printf("integration: %d libraries, %d resume, %d next up, %d latest\n",
           home.library_count, home.resume_count, home.nextup_count, home.latest_count);
    CHECK(home.library_count > 0);
    if (home.library_count > 0) {
        CHECK_INT(api_list(&ctx, home.libraries[0].id, 1, "Movie,Series", NULL,
                           0, 8, PF_SORT_NAME, PF_FILTER_ALL, &list, err,
                           sizeof(err)), PF_OK);
        printf("integration: %d items in %s\n", list.count, home.libraries[0].name);
    }
    if (home.resume_count > 0) {
        CHECK_INT(api_detail(&ctx, home.resume[0].id, &detail, err, sizeof(err)), PF_OK);
        CHECK(detail.item.id[0] != 0);
        printf("integration: detail '%s' with %d tracks\n", detail.item.name,
               detail.track_count);
    }
    CHECK_INT(port_decode_calls(), 0);
    CHECK_INT(port_audio_calls(), 0);
}
