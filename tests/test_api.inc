/* SPDX-License-Identifier: GPL-3.0-or-later */
/* API, HTTP and worker integration tests against the fake Jellyfin server. */
#include "io/http.h"
#include "model/worker.h"
#include "model/nw_internal.h"
#include "jelly/api.h"
#include "jelly/videostream.h"
#include "base/log.h"
#include "base/json.h"
#include "port/host_api.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

static pid_t g_fake_pid;
static int g_fake_actual_port;

static int fake_port(void)
{
    const char *env = getenv("AGLANTHA_FAKE_PORT");
    if (env) return pf_parse_int(env, 18096);
    /* A per-process base avoids a stale test server from an earlier run. */
    return 20000 + (int)(getpid() % 2000);
}

static void fake_stop(void)
{
    pf_http_close_idle();
    if (g_fake_pid <= 0) return;
    {
        PfConnConfig c;
        PfHttpResult hr;
        uint8_t buf[256];
        char err[80];
        pf_conn_defaults(&c);
        pf_strlcpy(c.host, "127.0.0.1", sizeof(c.host));
        c.port = g_fake_actual_port ? g_fake_actual_port : fake_port();
        pf_http_request(&c, "GET", "/__shutdown", NULL, NULL, 0, buf, sizeof(buf),
                        &hr, err, sizeof(err));
    }
    {
        int waited = 0;
        int status = 0;
        while (waited < 2000) {
            pid_t r = waitpid(g_fake_pid, &status, WNOHANG);
            if (r == g_fake_pid) { g_fake_pid = 0; return; }
            port_sleep_ms(20);
            waited += 20;
        }
        kill(g_fake_pid, SIGTERM);
        waitpid(g_fake_pid, &status, 0);
        g_fake_pid = 0;
    }
}

static int fake_start(int port, const char *mode)
{
    pid_t pid;
    int waited = 0;
    char pbuf[16];
    fake_stop();
    snprintf(pbuf, sizeof(pbuf), "%d", port);
    pid = fork();
    if (pid == 0) {
        int fd;
        freopen(test_path("fake.log"), "w", stderr);
        fd = open("/dev/null", 1);
        if (fd >= 0) { dup2(fd, 1); close(fd); }
        execlp("python3", "python3", "tests/fake_jellyfin.py", "--port", pbuf,
               "--mode", mode, (char *)NULL);
        _exit(127);
    }
    if (pid < 0) return -1;
    g_fake_pid = pid;
    g_fake_actual_port = port;
    while (waited < 8000) {
        int fd = port_tcp_connect("127.0.0.1", port, 100, NULL, 0);
        if (fd >= 0) {
            port_tcp_close(fd);
            return 0;
        }
        port_sleep_ms(50);
        waited += 50;
    }
    fprintf(stderr, "fake server failed to start; see %s\n", test_path("fake.log"));
    fake_stop();
    return -1;
}

static void fake_conn(PfConnConfig *c, int port)
{
    pf_conn_defaults(c);
    pf_strlcpy(c->host, "127.0.0.1", sizeof(c->host));
    c->port = port;
    pf_strlcpy(c->user, "admin", sizeof(c->user));
    pf_strlcpy(c->password, "secret", sizeof(c->password));
    pf_strlcpy(c->device_name, "Test PSP", sizeof(c->device_name));
}

static int fake_stat(const char *name, long long def)
{
    PfConnConfig c;
    PfHttpResult hr;
    uint8_t buf[4096];
    char err[80];
    static uint8_t arena_mem[8192];
    PfArena a;
    PfJson *root = NULL;
    long long v = def;
    fake_conn(&c, g_fake_actual_port ? g_fake_actual_port : fake_port());
    if (pf_http_request(&c, "GET", "/__stats", NULL, NULL, 0, buf, sizeof(buf),
                        &hr, err, sizeof(err)) != PF_OK)
        return (int)def;
    pf_arena_init(&a, arena_mem, sizeof(arena_mem));
    if (pf_json_parse((const char *)buf, hr.body_len, &a, &root) == PF_OK)
        v = pf_json_int(pf_json_get(root, name), def);
    return (int)v;
}

static long long fake_resume(const char *item)
{
    PfConnConfig c;
    PfHttpResult hr;
    uint8_t buf[4096];
    char err[80];
    static uint8_t mem[8192];
    PfArena a;
    PfJson *root = NULL;
    long long v = -1;
    fake_conn(&c, g_fake_actual_port ? g_fake_actual_port : fake_port());
    if (pf_http_request(&c, "GET", "/__stats", NULL, NULL, 0, buf, sizeof(buf),
                        &hr, err, sizeof(err)) != PF_OK)
        return -1;
    pf_arena_init(&a, mem, sizeof(mem));
    if (pf_json_parse((const char *)buf, hr.body_len, &a, &root) == PF_OK)
        v = pf_json_int(pf_json_get(pf_json_get(root, "resume"), item), -1);
    return v;
}

static void fake_set_delay(int ms)
{
    PfConnConfig c;
    PfHttpResult hr;
    uint8_t buf[128];
    char path[64], err[80];
    fake_conn(&c, g_fake_actual_port ? g_fake_actual_port : fake_port());
    snprintf(path, sizeof(path), "/__delay?ms=%d", ms);
    pf_http_request(&c, "GET", path, NULL, NULL, 0, buf, sizeof(buf), &hr,
                    err, sizeof(err));
}

static void test_http(void)
{
    PfConnConfig c;
    PfHttpResult hr;
    static uint8_t buf[4096];
    char err[160];

    if (fake_start(fake_port(), "normal") != 0) {
        CHECK(0);
        return;
    }
    fake_conn(&c, g_fake_actual_port ? g_fake_actual_port : fake_port());

    /* Sequential responses reuse one keep-alive connection, including a
     * chunked body. */
    {
        int conns = fake_stat("connections", 0);
        CHECK_INT(pf_http_request(&c, "GET", "/System/Info/Public", NULL, NULL, 0,
                                  buf, sizeof(buf), &hr, err, sizeof(err)), PF_OK);
        CHECK_INT(pf_http_request(&c, "GET", "/__chunked", NULL, NULL, 0,
                                  buf, sizeof(buf), &hr, err, sizeof(err)), PF_OK);
        CHECK_INT(fake_stat("connections", 0), conns);
    }

    memset(buf, 0, sizeof(buf));
    CHECK_INT(pf_http_request(&c, "GET", "/System/Info/Public", NULL, NULL, 0,
                              buf, sizeof(buf), &hr, err, sizeof(err)), PF_OK);
    CHECK_INT(hr.status, 200);
    CHECK(strstr((char *)buf, "Test Jellyfin") != NULL);

    memset(buf, 0, sizeof(buf));
    CHECK_INT(pf_http_request(&c, "GET", "/__chunked", NULL, NULL, 0,
                              buf, sizeof(buf), &hr, err, sizeof(err)), PF_OK);
    CHECK(strstr((char *)buf, "\"chunked\": true") != NULL);

    memset(buf, 0, sizeof(buf));
    CHECK_INT(pf_http_request(&c, "GET", "/__redirect", NULL, NULL, 0,
                              buf, sizeof(buf), &hr, err, sizeof(err)), PF_OK);
    CHECK_INT(hr.status, 200);
    CHECK(strstr((char *)buf, "ProductName") != NULL);

    memset(buf, 0, sizeof(buf));
    CHECK_INT(pf_http_request(&c, "GET", "/__redirect_external",
                              "Authorization: secret-token\r\n"
                              "Cookie: secret-cookie\r\n"
                              "X-Test: keep\r\n",
                              NULL, 0, buf, sizeof(buf), &hr, err,
                              sizeof(err)), PF_OK);
    CHECK(strstr((char *)buf, "\"authorization\": \"\"") != NULL);
    CHECK(strstr((char *)buf, "\"cookie\": \"\"") != NULL);
    CHECK(strstr((char *)buf, "\"x_test\": \"\"") != NULL);

    memset(buf, 0, sizeof(buf));
    CHECK_INT(pf_http_request(&c, "GET", "/Items/nope/Images/Primary", NULL, NULL, 0,
                              buf, sizeof(buf), &hr, err, sizeof(err)), PF_E_HTTP);
    CHECK_INT(hr.status, 404);

    memset(buf, 0, sizeof(buf));
    CHECK_INT(pf_http_request(&c, "GET", "/__chunked", NULL, NULL, 0,
                              buf, 10, &hr, err, sizeof(err)), PF_E_MEM);
    CHECK_INT(hr.truncated, 1);

    /* A silently dropped idle socket is replaced once for a GET. */
    {
        int conns = fake_stat("connections", 0);
        CHECK_INT(pf_http_request(&c, "GET", "/__drop_after", NULL, NULL, 0,
                                  buf, sizeof(buf), &hr, err, sizeof(err)), PF_OK);
        memset(buf, 0, sizeof(buf));
        CHECK_INT(pf_http_request(&c, "GET", "/System/Info/Public", NULL, NULL, 0,
                                  buf, sizeof(buf), &hr, err, sizeof(err)), PF_OK);
        CHECK(strstr((char *)buf, "Test Jellyfin") != NULL);
        CHECK_INT(fake_stat("connections", 0), conns + 1);
    }

    /* A Connection: close response must not go back into the pool. */
    {
        int conns = fake_stat("connections", 0);
        CHECK_INT(pf_http_request(&c, "GET", "/__conn_close", NULL, NULL, 0,
                                  buf, sizeof(buf), &hr, err, sizeof(err)), PF_OK);
        CHECK_INT(fake_stat("connections", 0), conns + 1);
    }

    c.port = 1;
    CHECK(pf_http_request(&c, "GET", "/x", NULL, NULL, 0, buf, sizeof(buf), &hr,
                          err, sizeof(err)) == PF_E_NET);
    fake_stop();
}

static void test_api(void)
{
    PfConnConfig c;
    Settings s;
    ApiCtx ctx;
    char err[API_ERR_MAX];
    HomeData home;
    ListData list;
    ItemDetail detail;
    MarkResult mr;
    static uint8_t img[300 * 1024];
    size_t img_len = 0;
    int auth_calls = 0;

    if (fake_start(fake_port(), "normal") != 0) { CHECK(0); return; }

    settings_defaults(&s);
    fake_conn(&s.conn, fake_port());
    pf_strlcpy(s.device_id, "test-device-1", sizeof(s.device_id));
    s.cache_mb = 4;
    api_init(&ctx, &s);
    ctx.on_auth = NULL;

    err[0] = 0;
    CHECK_INT(api_public_info(&ctx, err, sizeof(err)), PF_OK);
    CHECK_STR(ctx.session.server_name, "Test Jellyfin");
    CHECK_STR(ctx.session.server_version, "10.9.9");

    err[0] = 0;
    CHECK_INT(api_authenticate(&ctx, err, sizeof(err)), PF_OK);
    CHECK(ctx.session.token[0] != 0);
    CHECK_STR(ctx.session.user_id, "user-1");
    CHECK_STR(ctx.conn.user, "admin");

    err[0] = 0;
    CHECK_INT(api_home(&ctx, &home, API_HOME_LIBS | API_HOME_RESUME |
                       API_HOME_NEXTUP | API_HOME_LATEST, err, sizeof(err)), PF_OK);
    if (err[0]) fprintf(stderr, "home err: %s\n", err);
    CHECK_INT(home.library_count, 3);
    CHECK_INT(home.resume_count, 2);
    CHECK_INT(home.nextup_count, 1);
    CHECK_INT(home.latest_count, 5);
    CHECK_INT(home.latest_off[0], 0);
    CHECK_INT(home.latest_n[0], 1);
    CHECK_INT(home.latest_off[1], 1);
    CHECK_INT(home.latest_n[1], 3);
    CHECK_INT(home.latest_off[2], 4);
    CHECK_INT(home.latest_n[2], 1);
    CHECK_INT(home.latest[0].type, PF_ITEM_MOVIE);
    CHECK_STR(home.latest[0].name, "Night Train");
    CHECK_INT(home.latest[1].type, PF_ITEM_SERIES);
    CHECK_STR(home.latest[1].name, "Northern Lights");
    CHECK_INT(home.latest[2].type, PF_ITEM_EPISODE);
    CHECK_STR(home.latest[2].name, "Sister City");
    CHECK_INT(home.latest[3].type, PF_ITEM_EPISODE);
    CHECK_STR(home.latest[3].name, "First Light");
    CHECK_INT(home.latest[4].type, PF_ITEM_ALBUM);
    CHECK_STR(home.latest[4].name, "Winter Signals");
    CHECK_STR(home.libraries[0].name, "Movies");
    CHECK_INT(home.libraries[0].collection, PF_COLL_MOVIES);
    CHECK_INT(home.resume[0].position_ticks > 0, 1);
    CHECK_INT(home.nextup[0].type, PF_ITEM_EPISODE);
    CHECK_STR(home.nextup[0].series_name, "Northern Lights");

    err[0] = 0;
    CHECK_INT(api_list(&ctx, "lib-movies", 1, "Movie", NULL, 0, 48, PF_SORT_NAME,
                       PF_FILTER_ALL, &list, err, sizeof(err)), PF_OK);
    CHECK_INT(list.count, 3);
    CHECK_INT(list.total, 3);
    CHECK_STR(list.items[0].name, "Night Train");
    CHECK_STR(list.items[2].name, "The Quiet Harbour");
    CHECK_INT(list.items[2].year, 2019);
    CHECK_INT(list.items[2].runtime_ticks, 67200000000LL);

    err[0] = 0;
    CHECK_INT(api_list(&ctx, "lib-movies", 1, "Movie", NULL, 1, 1, PF_SORT_NAME,
                       PF_FILTER_ALL, &list, err, sizeof(err)), PF_OK);
    CHECK_INT(list.count, 1);
    CHECK_INT(list.total, 3);

    err[0] = 0;
    CHECK_INT(api_list(&ctx, "s1", 0, "Season", NULL, 0, 48, PF_SORT_NAME,
                       PF_FILTER_ALL, &list, err, sizeof(err)), PF_OK);
    CHECK_INT(list.count, 1);
    CHECK_STR(list.items[0].name, "Season 1");

    /* A 96-item page with long overviews decodes: the DOM needs more than the
     * old 256 KB arena, which made the poster preload stop with a JSON error. */
    err[0] = 0;
    CHECK_INT(api_list(&ctx, "big-list", 1, "Movie", NULL, 0, 96, PF_SORT_NAME,
                       PF_FILTER_ALL, &list, err, sizeof(err)), PF_OK);
    CHECK_INT(list.count, 96);
    CHECK_INT(list.total, 96);
    CHECK_STR(list.items[95].name, "Big 095");

    /* Global search spans both libraries and returns full items. */
    {
        SearchData sr;
        int i, groups_ok = 1, prev_group = -1;
        err[0] = 0;
        CHECK_INT(api_search(&ctx, "night", NULL, 0, PF_SEARCH_ITEMS, &sr, err,
                             sizeof(err)), PF_OK);
        CHECK_INT(sr.total, 20);
        CHECK_INT(sr.count, PF_SEARCH_ITEMS);
        CHECK_INT(sr.start, 0);
        for (i = 0; i < sr.count; i++) {
            int g = item_search_group(sr.items[i].type);
            CHECK(g >= 0);
            if (g < prev_group) groups_ok = 0;
            prev_group = g;
        }
        CHECK_INT(groups_ok, 1);
        CHECK_STR(sr.items[0].name, "Night Bus");   /* Movies first */
        CHECK_INT(sr.items[0].type, PF_ITEM_MOVIE);

        err[0] = 0;
        CHECK_INT(api_search(&ctx, "night", NULL, PF_SEARCH_ITEMS,
                             PF_SEARCH_ITEMS, &sr, err, sizeof(err)), PF_OK);
        CHECK_INT(sr.count, 4);
        CHECK_INT(sr.start, PF_SEARCH_ITEMS);

        /* Scoping keeps the old per-library search semantics. */
        err[0] = 0;
        CHECK_INT(api_search(&ctx, "night", "lib-movies", 0, PF_SEARCH_ITEMS,
                             &sr, err, sizeof(err)), PF_OK);
        CHECK(sr.total >= 9);
        CHECK(sr.count > 0);
        for (i = 0; i < sr.count; i++)
            CHECK_INT(sr.items[i].type, PF_ITEM_MOVIE);

        err[0] = 0;
        CHECK_INT(api_search(&ctx, "no-such-title", NULL, 0, PF_SEARCH_ITEMS,
                             &sr, err, sizeof(err)), PF_OK);
        CHECK_INT(sr.count, 0);
        CHECK_INT(sr.total, 0);
    }

    /* Play next: the series next-up episode, or the season's first unwatched. */
    err[0] = 0;
    {
        Item next;
        CHECK_INT(api_play_next(&ctx, "s1", PF_ITEM_SERIES, &next, err,
                                sizeof(err)), PF_OK);
        CHECK_STR(next.name, "Sister City");
        CHECK_INT(next.type, PF_ITEM_EPISODE);
        CHECK_INT(next.season_number, 1);
        CHECK_INT(next.episode_number, 2);
        CHECK_INT(api_play_next(&ctx, "se1", PF_ITEM_SEASON, &next, err,
                                sizeof(err)), PF_OK);
        CHECK_STR(next.name, "First Light");
    }

    err[0] = 0;
    /* Images are requested at their on-device resolution, not originals. */
    {
        char path[900];
        api_image_path(&ctx, "m1", 0, "tag-m1", path, sizeof(path));
        CHECK(strstr(path, "maxWidth=128&maxHeight=192") != NULL);
        CHECK(strstr(path, "tag=tag-m1") != NULL);
        api_image_path(&ctx, "m1", 1, "tag-b", path, sizeof(path));
        CHECK(strstr(path, "maxWidth=480&maxHeight=256") != NULL);
    }
    CHECK_INT(api_detail(&ctx, "m1", &detail, err, sizeof(err)), PF_OK);
    CHECK_STR(detail.item.name, "The Quiet Harbour");
    CHECK_INT(detail.track_count, 4);
    CHECK_STR(detail.container, "mkv");
    CHECK_INT(detail.width, 1920);
    CHECK_INT(detail.default_audio_index, 2);
    /* With no client language preference the detail page shows the track the
     * server will start, not the first stream in the file. */
    CHECK_INT(detail_audio_index(&detail, ""), 1);
    CHECK_INT(detail_audio_index(&detail, "jpn") >= 0, 1);
    CHECK_INT(detail_sub_index(&detail, "eng") >= 0, 1);
    CHECK_INT(detail.chapter_count, 5);
    CHECK_STR(detail.chapters[1].name, "The harbour");
    CHECK_INT(detail.chapters[2].start_ticks, 900 * 10000000LL);
    {
        char label[80];
        detail_track_label(&detail, 0, detail_audio_index(&detail, "eng"), label, sizeof(label));
        CHECK(strstr(label, "eng") != NULL);
    }

    /* Playback preparation: the server returns a transcode URL. */
    {
        PfPlaybackSource pb;
        Item item;
        memset(&item, 0, sizeof(item));
        pf_strlcpy(item.id, "m1", sizeof(item.id));
        err[0] = 0;
        CHECK_INT(api_playback_info(&ctx, &item, 1500, 0, -2, -2, NULL, &pb, err,
                                    sizeof(err)), PF_OK);
        CHECK_INT(pb.direct, 0);
        CHECK(strstr(pb.url, "/stream.mp4") != NULL);
        /* 1 MB segment buffer: cap each HLS segment near 512 KB. */
        CHECK(strstr(pb.url, "SegmentLength=2") != NULL);
        CHECK_STR(pb.play_session_id, "session-1");
        CHECK_INT(pb.bitrate, 1500000);
        CHECK_INT(pb.width, 480);
        CHECK_INT(pb.height, 272);
        /* The player OSD reads tracks from PlaybackInfo, not the detail page. */
        CHECK_INT(pb.track_count, 2);
        CHECK_INT(pb.tracks[0].index, 1);
        CHECK_INT(pb.tracks[0].type, 0);
        CHECK_INT(pb.tracks[1].index, 2);
        CHECK_INT(pb.tracks[1].type, 1);
        CHECK_INT(track_is_text_subtitle(&pb.tracks[1]), 1);
        /* Media-source facts for the playback info sheet (PLY-16). */
        CHECK_STR(pb.container, "mkv");
        CHECK_INT(pb.source_bitrate, 8120000);
        CHECK_STR(pb.video_codec, "hevc");
        CHECK_STR(pb.audio_codec, "aac");
        CHECK_INT(pb.audio_channels, 2);
        CHECK_INT(pb.audio_rate, 48000);
        CHECK_STR(pb.reason, "VideoCodecNotSupported");
        /* Trickplay geometry for seek previews (PLY-5). */
        CHECK_INT(pb.tp_width, 240);
        CHECK_INT(pb.tp_tile_w, 2);
        CHECK_INT(pb.tp_tile_h, 2);
        CHECK_INT(pb.tp_thumb_count, 48);
        CHECK_INT(pb.tp_interval_ms, 10000);
        /* The fake source is HEVC in MKV: direct play must be refused. */
        CHECK_INT(pf_direct_play_supported(pb.container, pb.video_codec,
                                            pb.audio_codec), 0);
        CHECK_INT(pf_direct_play_supported("mp4", "h264", "aac"), 1);
        CHECK_INT(pf_direct_play_supported("mov", "h264", ""), 1);
        CHECK_INT(pf_direct_play_supported("mp4", "hevc", "aac"), 0);
        CHECK_INT(pf_direct_play_supported("mp4", "h264", "ac3"), 0);
        CHECK_INT(pf_direct_play_supported("mkv", "h264", "aac"), 0);
        /* At the top bitrate a one-second segment still fits the buffer. */
        CHECK_INT(api_playback_info(&ctx, &item, 3500, 0, -2, -2, NULL, &pb, err,
                                    sizeof(err)), PF_OK);
        CHECK(strstr(pb.url, "SegmentLength=1") != NULL);
    }

    /* Media segments and chapters for the player extras job (PLY-2/3/4). */
    {
        PfSegment seg[PF_SEGMENT_MAX];
        Chapter ch[PF_CHAPTER_MAX];
        int n = 0;
        err[0] = 0;
        CHECK_INT(api_media_segments(&ctx, "m1", seg, PF_SEGMENT_MAX, &n, err,
                                     sizeof(err)), PF_OK);
        CHECK_INT(n, 2);
        CHECK_INT(seg[0].type, PF_SEG_INTRO);
        CHECK_INT(seg[0].start_ticks, 600000000);
        CHECK_INT(seg[1].type, PF_SEG_OUTRO);
        err[0] = 0;
        n = -1;
        CHECK_INT(api_media_segments(&ctx, "s1", seg, PF_SEGMENT_MAX, &n, err,
                                     sizeof(err)), PF_OK);
        CHECK_INT(n, 0);              /* 404 = server has no segments */
        CHECK_INT(api_chapters(&ctx, "m1", ch, PF_CHAPTER_MAX, &n, err,
                               sizeof(err)), PF_OK);
        CHECK_INT(n, 5);
        CHECK_STR(ch[4].name, "Credits");

        /* Next episode comes from the series list, independent of watched
         * state: e1 -> e2, and e3 is the last one. */
        {
            Item next;
            CHECK_INT(api_next_episode(&ctx, "e1", "se1", "s1", &next, err,
                                       sizeof(err)), PF_OK);
            CHECK_STR(next.name, "Sister City");
            CHECK_INT(next.episode_number, 2);
            CHECK_INT(api_next_episode(&ctx, "e3", "se1", "s1", &next, err,
                                       sizeof(err)), PF_E_NOTFOUND);
        }
    }

    err[0] = 0;
    CHECK_INT(api_fetch_image(&ctx, "m1", 0, "tag-m1", img, sizeof(img), &img_len,
                              err, sizeof(err)), PF_OK);
    CHECK(img_len > 500);
    CHECK_INT(img[0], 0xFF);
    CHECK_INT(img[1], 0xD8);
#ifdef PF_HAVE_JPEG
    {
        const uint8_t *rgba = NULL;
        int iw = 0, ih = 0;
        CHECK_INT(port_jpeg_decode(img, img_len, &rgba, &iw, &ih), PF_OK);
        CHECK(iw > 0 && ih > 0);
    }
#endif

    err[0] = 0;
    CHECK_INT(api_set_favorite(&ctx, "m1", 1, &mr, err, sizeof(err)), PF_OK);
    CHECK_STR(mr.id, "m1");
    CHECK_INT(api_list(&ctx, "lib-movies", 1, "Movie", NULL, 0, 48, PF_SORT_NAME,
                       PF_FILTER_FAVORITES, &list, err, sizeof(err)), PF_OK);
    CHECK_INT(list.count, 1);
    CHECK_STR(list.items[0].id, "m1");
    CHECK_INT(api_set_favorite(&ctx, "m1", 0, &mr, err, sizeof(err)), PF_OK);
    CHECK_INT(api_list(&ctx, "lib-movies", 1, "Movie", NULL, 0, 48, PF_SORT_NAME,
                       PF_FILTER_FAVORITES, &list, err, sizeof(err)), PF_OK);
    CHECK_INT(list.count, 0);

    err[0] = 0;
    CHECK_INT(api_set_played(&ctx, "m1", 1, &mr, err, sizeof(err)), PF_OK);
    /* Images are requested at their on-device resolution, not originals. */
    {
        char path[900];
        api_image_path(&ctx, "m1", 0, "tag-m1", path, sizeof(path));
        CHECK(strstr(path, "maxWidth=128&maxHeight=192") != NULL);
        CHECK(strstr(path, "tag=tag-m1") != NULL);
        api_image_path(&ctx, "m1", 1, "tag-b", path, sizeof(path));
        CHECK(strstr(path, "maxWidth=480&maxHeight=256") != NULL);
    }
    CHECK_INT(api_detail(&ctx, "m1", &detail, err, sizeof(err)), PF_OK);
    CHECK_INT(detail.item.played, 1);
    CHECK_INT(api_set_played(&ctx, "m1", 0, &mr, err, sizeof(err)), PF_OK);

    /* transparent re-authentication once */
    auth_calls = fake_stat("auths", 0);
    pf_strlcpy(ctx.session.token, "not-a-token", sizeof(ctx.session.token));
    err[0] = 0;
    CHECK_INT(api_home(&ctx, &home, API_HOME_LIBS, err, sizeof(err)), PF_OK);
    CHECK(fake_stat("auths", 0) >= auth_calls + 1);
    CHECK(strcmp(ctx.session.token, "not-a-token") != 0);

    /* wrong credentials */
    {
        ApiCtx bad;
        pf_conn_defaults(&c);
        pf_strlcpy(c.host, "127.0.0.1", sizeof(c.host));
        c.port = fake_port();
        pf_strlcpy(c.user, "admin", sizeof(c.user));
        pf_strlcpy(c.password, "wrong", sizeof(c.password));
        memset(&bad, 0, sizeof(bad));
        bad.conn = c;
        pf_strlcpy(bad.session.device_id, "test-device-2", sizeof(bad.session.device_id));
        err[0] = 0;
        CHECK_INT(api_authenticate(&bad, err, sizeof(err)), PF_E_AUTH);
        CHECK(strstr(err, "password") != NULL || strstr(err, "Wrong") != NULL);
    }

    /* empty credentials on a server without anonymous users */
    {
        ApiCtx anon;
        memset(&anon, 0, sizeof(anon));
        anon.conn = c;
        anon.conn.user[0] = 0;
        anon.conn.password[0] = 0;
        pf_strlcpy(anon.session.device_id, "test-device-3", sizeof(anon.session.device_id));
        err[0] = 0;
        CHECK_INT(api_authenticate(&anon, err, sizeof(err)), PF_E_AUTH);
    }

    /* unreachable server */
    {
        c.port = 1;
        api_set_conn(&ctx, &c);
        CHECK(api_home(&ctx, &home, API_HOME_LIBS, err, sizeof(err)) != PF_OK);
        fake_conn(&ctx.conn, fake_port());
    }

    fake_stop();

    /* Non-Jellyfin endpoint */
    if (fake_start(fake_port() + 1, "html") == 0) {
        PfConnConfig hc;
        fake_conn(&hc, fake_port() + 1);
        memset(&ctx, 0, sizeof(ctx));
        ctx.conn = hc;
        pf_strlcpy(ctx.session.device_id, "test-device-4", sizeof(ctx.session.device_id));
        err[0] = 0;
        CHECK_INT(api_authenticate(&ctx, err, sizeof(err)), PF_E_NOT_JELLYFIN);
        fake_stop();
    }
}

static void test_music_api(void)
{
    Settings s;
    ApiCtx ctx;
    char err[API_ERR_MAX];
    HomeData home;
    ListData list, items;
    PfPlaybackSource pb;
    PfLyrics lyrics;
    Item theme;
    Item item;
    char pl_id[PF_ID_MAX] = "";
    int i;

    if (fake_start(fake_port(), "normal") != 0) { CHECK(0); return; }
    settings_defaults(&s);
    fake_conn(&s.conn, fake_port());
    pf_strlcpy(s.device_id, "test-music", sizeof(s.device_id));
    api_init(&ctx, &s);
    err[0] = 0;
    CHECK_INT(api_authenticate(&ctx, err, sizeof(err)), PF_OK);

    /* Music libraries are no longer filtered out of the home view. */
    err[0] = 0;
    CHECK_INT(api_home(&ctx, &home, API_HOME_LIBS, err, sizeof(err)), PF_OK);
    CHECK_INT(home.library_count, 3);
    CHECK_INT(home.libraries[2].collection, PF_COLL_MUSIC);

    err[0] = 0;
    CHECK_INT(api_list(&ctx, "lib-music", 1, "MusicArtist", NULL, 0, 48,
                       PF_SORT_NAME, PF_FILTER_ALL, &list, err, sizeof(err)), PF_OK);
    CHECK_INT(list.count, 2);
    CHECK_STR(list.items[0].name, "Aurora Field");
    CHECK_INT(list.items[0].type, PF_ITEM_ARTIST);

    CHECK_INT(api_artist_albums(&ctx, "ar1", 0, 48, &list, err, sizeof(err)), PF_OK);
    CHECK_INT(list.count, 1);
    CHECK_STR(list.items[0].name, "Winter Signals");
    CHECK_STR(list.items[0].artist_name, "Aurora Field");
    CHECK(list.items[0].backdrop_tag[0] != 0);

    CHECK_INT(api_artist_tracks(&ctx, "ar1", 20, &list, err, sizeof(err)), PF_OK);
    CHECK(list.count >= 1);

    err[0] = 0;
    CHECK_INT(api_list(&ctx, "al1", 1, "Audio", NULL, 0, 48, API_SORT_TRACK,
                       PF_FILTER_ALL, &list, err, sizeof(err)), PF_OK);
    CHECK_INT(list.count, 3);
    CHECK_STR(list.items[0].name, "First Snow");
    CHECK_INT(list.items[0].type, PF_ITEM_AUDIO);
    CHECK_INT(list.items[0].track_number, 1);
    CHECK_INT(list.items[0].disc_number, 1);
    CHECK_STR(list.items[0].album_name, "Winter Signals");
    CHECK_STR(list.items[0].artist_name, "Aurora Field");
    CHECK_INT(list.items[0].play_count, 12);
    CHECK_INT(list.items[0].runtime_ticks, 2140000000LL);
    CHECK_STR(list.items[0].image_id, "al1");

    memset(&item, 0, sizeof(item));
    pf_strlcpy(item.id, "t1", sizeof(item.id));
    err[0] = 0;
    CHECK_INT(api_audio_playback_info(&ctx, &item, 0, &pb, err, sizeof(err)), PF_OK);
    CHECK_INT(pb.audio_only, 1);
    CHECK(strstr(pb.url, "/Audio/t1/stream.mp3") != NULL);
    CHECK_STR(pb.play_session_id, "audio-session-1");

    CHECK_INT(api_instant_mix(&ctx, "al1", 5, &list, err, sizeof(err)), PF_OK);
    CHECK_INT(list.count, 5);
    CHECK_INT(list.items[0].type, PF_ITEM_AUDIO);

    err[0] = 0;
    CHECK_INT(api_lyrics(&ctx, "t1", &lyrics, err, sizeof(err)), PF_OK);
    CHECK_INT(lyrics.count, 4);
    CHECK_INT(lyrics.timed, 1);
    CHECK(strstr(lyrics.lines[0].text, "first snow") != NULL);
    CHECK_INT(lyrics.lines[1].start_ticks, 50000000LL);

    err[0] = 0;
    CHECK_INT(api_theme_song(&ctx, "al1", &theme, err, sizeof(err)), PF_OK);
    CHECK_STR(theme.id, "theme-aurora");
    CHECK_INT(theme.type, PF_ITEM_AUDIO);

    err[0] = 0;
    CHECK_INT(api_playlist_list(&ctx, &list, err, sizeof(err)), PF_OK);
    CHECK_INT(list.count, 1);
    CHECK_STR(list.items[0].name, "Quiet Evenings");
    CHECK_INT(api_playlist_items(&ctx, "pl1", &items, err, sizeof(err)), PF_OK);
    CHECK_INT(items.count, 2);
    CHECK_INT(items.items[0].playlist_item_id[0] != 0, 1);

    err[0] = 0;
    CHECK_INT(api_playlist_create(&ctx, "Road Trip", "t1", pl_id, sizeof(pl_id),
                                  err, sizeof(err)), PF_OK);
    CHECK(pl_id[0] != 0);
    CHECK_INT(api_playlist_add(&ctx, pl_id, "t2", err, sizeof(err)), PF_OK);
    CHECK_INT(api_playlist_items(&ctx, pl_id, &items, err, sizeof(err)), PF_OK);
    CHECK_INT(items.count, 2);
    {
        char entry[PF_ID_MAX];
        pf_strlcpy(entry, items.items[0].playlist_item_id, sizeof(entry));
        CHECK_INT(api_playlist_remove(&ctx, pl_id, entry, err, sizeof(err)), PF_OK);
    }
    CHECK_INT(api_playlist_items(&ctx, pl_id, &items, err, sizeof(err)), PF_OK);
    CHECK_INT(items.count, 1);
    CHECK_INT(api_playlist_rename(&ctx, pl_id, "Long Drive", err, sizeof(err)), PF_OK);
    CHECK_INT(api_playlist_delete(&ctx, pl_id, err, sizeof(err)), PF_OK);
    CHECK_INT(api_playlist_list(&ctx, &list, err, sizeof(err)), PF_OK);
    CHECK_INT(list.count, 1);

    /* Live rows carried the server's entry ids. */
    for (i = 0; i < items.count; i++)
        CHECK(items.items[i].type == PF_ITEM_AUDIO);
    fake_stop();
}

static void test_stream_feed_reservation(void)
{
    static Settings s;
    static uint16_t posters[NW_POSTER_SLOTS * NW_POSTER_W * NW_POSTER_TEX_H];
    static uint16_t backdrop[NW_BACKDROP_TEX_W * NW_BACKDROP_H];
    NetWorker *w;

    settings_defaults(&s);
    s.cache_mb = 4;
    s.video_buffer = PF_BUFFER_SD;
    s.video_cache_mb = 128;
    w = nw_start(&s, posters, backdrop);
    CHECK(w != NULL);
    if (w) {
        /* The feeder buffer must be reserved before browsing can fragment the
         * heap, not left until the first stream job. */
        CHECK(w->fseg != NULL);
        nw_stop(w);
    }

    settings_defaults(&s);
    s.cache_mb = 4;
    s.video_buffer = PF_BUFFER_RAM;
    w = nw_start(&s, posters, backdrop);
    CHECK(w != NULL);
    if (w) {
        CHECK(w->fseg == NULL);
        nw_stop(w);
    }
}

static void test_worker(void)
{
    static Settings s;
    static uint16_t posters[NW_POSTER_SLOTS * NW_POSTER_W * NW_POSTER_TEX_H];
    static uint16_t backdrop[NW_BACKDROP_TEX_W * NW_BACKDROP_H];
    NetWorker *w;
    NwSessionEvent se;
    NwImageEvent ie;
    NwMarkEvent me;
    NwError ee;
    NwStats st;
    HomeData home;
    ItemDetail detail;
    static ListData slow_list;
    int req = 1000, got;
    int waited;

    if (fake_start(fake_port(), "normal") != 0) { CHECK(0); return; }
    settings_defaults(&s);
    fake_conn(&s.conn, fake_port());
    pf_strlcpy(s.device_id, "worker-test", sizeof(s.device_id));
    s.cache_mb = 4;
    s.token[0] = 0;
    port_fs_remove(test_path("cache/posters.pak"));

    w = nw_start(&s, posters, backdrop);
    CHECK(w != NULL);
    if (!w) { fake_stop(); return; }

    nw_request_auth(w, ++req);
    memset(&se, 0, sizeof(se));
    got = 0;
    for (waited = 0; waited < 5000; waited += 20) {
        if (nw_take_session(w, &se)) { got = 1; break; }
        port_sleep_ms(20);
    }
    CHECK_INT(got, 1);
    CHECK_INT(se.ok, 1);
    CHECK(se.session.token[0] != 0);
    CHECK_STR(se.session.user_id, "user-1");
    pf_strlcpy(s.token, se.session.token, sizeof(s.token));
    pf_strlcpy(s.user_id, se.session.user_id, sizeof(s.user_id));

    /* A slow API request must not hold the image lane: the poster finishes
     * while the list is still sleeping in the fake server. */
    {
        int list_req = ++req;
        uint32_t started = port_now_ms();
        nw_request_list(w, list_req, "slow-list", 1, "Movie", NULL, 0, 48,
                        PF_SORT_NAME, PF_FILTER_ALL);
        nw_request_image(w, ++req, "m1", 0, "tag-lane", 5);
        got = 0;
        for (waited = 0; waited < 1200; waited += 10) {
            if (nw_take_image(w, &ie)) { got = 1; break; }
            port_sleep_ms(10);
        }
        CHECK_INT(got, 1);
        CHECK_INT(ie.ok, 1);
        CHECK(port_now_ms() - started < 1200);
        memset(&slow_list, 0, sizeof(slow_list));
        got = 0;
        for (waited = 0; waited < 5000; waited += 20) {
            if (nw_take_list(w, &list_req, &slow_list)) { got = 1; break; }
            port_sleep_ms(20);
        }
        CHECK_INT(got, 1);
        CHECK_INT(slow_list.count, 0);
    }

    nw_request_home(w, ++req, API_HOME_LIBS | API_HOME_RESUME | API_HOME_NEXTUP | API_HOME_LATEST);
    memset(&home, 0, sizeof(home));
    got = 0;
    for (waited = 0; waited < 5000; waited += 20) {
        if (nw_take_home(w, &req, &home)) { got = 1; break; }
        port_sleep_ms(20);
    }
    CHECK_INT(got, 1);
    CHECK_INT(home.library_count, 3);

    /* The worker searches across libraries and reports stale request ids. */
    {
        SearchData sr;
        int search_req = ++req;
        int got_req = 0;
        int search_got = 0;
        memset(&sr, 0, sizeof(sr));
        nw_request_search(w, search_req, "night", "", 0, PF_SEARCH_ITEMS);
        for (waited = 0; waited < 5000; waited += 20) {
            if (nw_take_search(w, &got_req, &sr)) { search_got = 1; break; }
            port_sleep_ms(20);
        }
        CHECK_INT(search_got, 1);
        CHECK_INT(got_req, search_req);
        CHECK_INT(sr.total, 20);
        CHECK_INT(sr.count, PF_SEARCH_ITEMS);
        CHECK_STR(sr.items[0].name, "Night Bus");
    }

    /* Local subtitle fetch: a text track comes back as SRT.  A second fetch
     * (track switch) must work after the UI released the first event's copy,
     * whether the worker reused the playlist scratch buffer or used a
     * one-shot buffer. */
    {
        NwSubtitleEvent sube;
        int sub_req;
        int sub_got;
        int pass;
        for (pass = 0; pass < 2; pass++) {
            sub_req = ++req;
            sub_got = 0;
            memset(&sube, 0, sizeof(sube));
            nw_request_subtitle(w, sub_req, "m1", "m1", 3);
            for (waited = 0; waited < 5000; waited += 20) {
                if (nw_take_subtitle(w, &sube)) { sub_got = 1; break; }
                port_sleep_ms(20);
            }
            CHECK_INT(sub_got, 1);
            CHECK_INT(sube.req, sub_req);
            CHECK_INT(sube.ok, 1);
            CHECK_INT(sube.err[0], 0);
            CHECK(sube.len > 0);
            CHECK(sube.data != NULL && strstr(sube.data, "Hello from the server") != NULL);
            CHECK_INT(sube.data[sube.len], 0);
            /* The event now owns the text; the UI must release it. */
            pf_mem_free((void *)sube.data);
        }
    }

    /* Audio fetch keeps the 6 MB track buffer only while the event is in
     * use; releasing it returns the allocation to the user partition. */
    {
        NwAudioEvent ae;
        int areq = ++req;
        int agot = 0;
        memset(&ae, 0, sizeof(ae));
        nw_request_audio(w, areq, "t1", 0);
        for (waited = 0; waited < 5000; waited += 20) {
            if (nw_take_audio(w, &ae)) { agot = 1; break; }
            port_sleep_ms(20);
        }
        CHECK_INT(agot, 1);
        CHECK_INT(ae.req, areq);
        CHECK_INT(ae.ok, 1);
        CHECK(ae.data != NULL && ae.len > 0);
        CHECK(w->audio_file != NULL);
        nw_audio_release(w);
        CHECK(w->audio_file == NULL);
        CHECK(w->audio_file_cap == 0);

        /* Releasing while a fetch is still in flight defers the free until
         * the API lane returns, and drops the canceled result. */
        areq = ++req;
        agot = 0;
        fake_set_delay(300);
        nw_request_audio(w, areq, "t1", 0);
        for (waited = 0; waited < 1000 && !w->audio_busy; waited += 10)
            port_sleep_ms(10);
        CHECK(w->audio_busy);
        nw_audio_release(w);
        CHECK_INT(w->audio_release_pending, 1);
        fake_set_delay(0);
        for (waited = 0; waited < 5000 && w->audio_busy; waited += 20)
            port_sleep_ms(20);
        CHECK(!w->audio_busy);
        CHECK_INT(w->audio_release_pending, 0);
        CHECK(w->audio_file == NULL);
        CHECK(!nw_take_audio(w, &ae));
    }

    /* Player extras: chapters and media segments (PLY-2/3/4). */
    {
        NwExtrasEvent ex;
        int ereq = ++req;
        int egot = 0;
        memset(&ex, 0, sizeof(ex));
        nw_request_extras(w, ereq, "m1");
        for (waited = 0; waited < 5000; waited += 20) {
            if (nw_take_extras(w, &ex)) { egot = 1; break; }
            port_sleep_ms(20);
        }
        CHECK_INT(egot, 1);
        CHECK_INT(ex.req, ereq);
        CHECK_INT(ex.ok, 1);
        CHECK_INT(ex.chapter_count, 5);
        CHECK_INT(ex.segment_count, 2);
        CHECK_INT(ex.segments[0].type, PF_SEG_INTRO);
    }

    /* Trickplay: decode one tile, crop the still, cache the preview (PLY-5). */
    {
        NwTrickEvent te;
        int treq = ++req;
        int tgot = 0;
        int tile = 0, sx = 0, sy = 0, i, nonzero = 0;
        int hits0 = fake_stat("trickplay_requests", 0);
        CHECK_INT(pf_trick_locate(5, 2, 2, 240, 128, &tile, &sx, &sy), 1);
        memset(&te, 0, sizeof(te));
        nw_request_trickplay(w, treq, "m1", "m1", tile, 240, 2, 2, 240, 128,
                             sx, sy);
        for (waited = 0; waited < 5000; waited += 20) {
            if (nw_take_trickplay(w, &te)) { tgot = 1; break; }
            port_sleep_ms(20);
        }
        CHECK_INT(tgot, 1);
        CHECK_INT(te.req, treq);
        CHECK_INT(te.ok, 1);
        CHECK_INT(te.width, PF_TRICK_PREVIEW_W);
        CHECK_INT(te.height, PF_TRICK_PREVIEW_H);
        for (i = 0; i < PF_TRICK_PREVIEW_W * PF_TRICK_PREVIEW_H; i++)
            if (te.pixels[i]) { nonzero = 1; break; }
        CHECK_INT(nonzero, 1);
        CHECK_INT(fake_stat("trickplay_requests", 0), hits0 + 1);
        for (waited = 0; waited < 1000 && (w->trick_px || w->trick_buf);
             waited += 10)
            port_sleep_ms(10);
        CHECK(w->trick_px == NULL);
        CHECK(w->trick_buf == NULL);

        /* The same tile now comes from cache/posters.pak, not the server. */
        treq = ++req;
        tgot = 0;
        memset(&te, 0, sizeof(te));
        nw_request_trickplay(w, treq, "m1", "m1", tile, 240, 2, 2, 240, 128,
                             sx, sy);
        for (waited = 0; waited < 5000; waited += 20) {
            if (nw_take_trickplay(w, &te)) { tgot = 1; break; }
            port_sleep_ms(20);
        }
        CHECK_INT(tgot, 1);
        CHECK_INT(te.ok, 1);
        CHECK_INT(fake_stat("trickplay_requests", 0), hits0 + 1);
        for (waited = 0; waited < 1000 && (w->trick_px || w->trick_buf);
             waited += 10)
            port_sleep_ms(10);
        CHECK(w->trick_px == NULL);
        CHECK(w->trick_buf == NULL);
    }

    /* A stream job allocates its playlist/segment/video/audio scratch on
     * demand and returns it when the job ends. */
    {
        NwVideoEvent ve;
        int sreq = ++req;
        int vgot = 0;
        memset(&ve, 0, sizeof(ve));
        nw_request_stream(w, sreq, "/missing-playlist.m3u8", 0);
        for (waited = 0; waited < 5000; waited += 10) {
            if (nw_take_video(w, &ve)) vgot = 1;
            if (vgot && !w->stream_busy) break;
            port_sleep_ms(10);
        }
        CHECK_INT(vgot, 1);
        CHECK_INT(ve.req, sreq);
        CHECK_INT(ve.ok, 0);
        CHECK(!w->stream_busy);
        CHECK_INT(host_video_reserved(), 0);
        CHECK(w->text == NULL);
        CHECK(w->plist == NULL);
        CHECK(w->seg == NULL);
        CHECK(w->psmf == NULL);
        CHECK(w->abuf == NULL);
        CHECK(w->fseg == NULL);
    }

    /* Reserving the decoder is idempotent and released by close/release. */
    {
        CHECK_INT(port_video_reserve_decoder(), PF_OK);
        CHECK_INT(host_video_reserved(), 1);
        CHECK_INT(port_video_reserve_decoder(), PF_OK);
        CHECK_INT(host_video_reserved(), 1);
        CHECK_INT(port_video_open(NULL, NULL, 0, 0), PF_E_UNSUPPORTED);
        CHECK_INT(host_video_reserved(), 0);
        CHECK_INT(port_video_reserve_decoder(), PF_OK);
        CHECK_INT(host_video_reserved(), 1);
        port_video_release_reserved();
        CHECK_INT(host_video_reserved(), 0);
        CHECK_INT(port_video_reserve_decoder(), PF_OK);
        port_video_close();
        CHECK_INT(host_video_reserved(), 0);
    }

    /* Releasing the decoder rings also frees them when the stream lane is
     * idle. */
    {
        w->psmf = (uint8_t *)port_mem_alloc_large(PORT_MEM_VIDEO_WINDOW,
                                                   NW_VIDEO_CAP_MIN);
        w->psmf_cap = NW_VIDEO_CAP_MIN;
        w->abuf = (uint8_t *)pf_mem_alloc(NW_AUDIO_CAP);
        w->abuf_cap = NW_AUDIO_CAP;
        CHECK(w->psmf != NULL && w->abuf != NULL);
        memset(w->psmf, 0, NW_VIDEO_CAP_MIN);
        memset(w->abuf, 0, NW_AUDIO_CAP);
        w->video_held = 1;
        CHECK_INT(port_video_reserve_decoder(), PF_OK);
        CHECK_INT(host_video_reserved(), 1);
        nw_video_release(w);
        CHECK(w->psmf == NULL);
        CHECK(w->abuf == NULL);
        CHECK_INT(host_video_reserved(), 0);
    }

    /* The opt-in host video seam validates a real window, paces frames from
     * wall time, pauses, finishes and releases the decoder block. */
    {
        static uint8_t payload[16] = { 0, 0, 0, 4, 0x65, 0, 0, 0 };
        PfMp4Track vt;
        PfMp4Sample sm;
        PfVideoStream *vst;
        uint8_t *win = (uint8_t *)port_mem_alloc_large(PORT_MEM_VIDEO_WINDOW,
                                                       NW_VIDEO_CAP_MIN);
        int vwaited;
        int p0, f0;
        CHECK(win != NULL);
        memset(&vt, 0, sizeof(vt));
        vt.width = 320;
        vt.height = 180;
        vt.timescale = 1000;
        vt.sps_len = 4;
        vt.pps_len = 4;
        vt.sps[0] = 0x67;
        vt.pps[0] = 0x68;
        memset(&sm, 0, sizeof(sm));
        sm.data = payload;
        sm.size = sizeof(payload);
        sm.duration = 400;
        sm.keyframe = 1;
        setenv("AGLANTHA_HOST_VIDEO", "1", 1);
        vst = win ? pf_vstream_init(win, NW_VIDEO_CAP_MIN, &vt) : NULL;
        CHECK(vst != NULL);
        if (vst) {
            CHECK_INT(pf_vstream_add(vst, &sm), PF_OK);
            CHECK_INT(pf_vstream_add(vst, &sm), PF_OK);
            pf_vstream_end(vst);
            /* Invalid streams fail and release a staged reservation. */
            CHECK_INT(port_video_reserve_decoder(), PF_OK);
            CHECK_INT(host_video_reserved(), 1);
            CHECK_INT(port_video_open(NULL, NULL, 0, 0), PF_E_ARG);
            CHECK_INT(host_video_reserved(), 0);
            CHECK_INT(port_video_open(vst, NULL, NW_VIDEO_CAP_MIN, 0), PF_OK);
            CHECK_INT(host_video_active(), 1);
            CHECK_INT(host_video_reserved(), 1);
            {
                PortMemUse uses[PORT_MEM_KIND_COUNT];
                int blocks = port_mem_blocks(uses, PORT_MEM_KIND_COUNT);
                int bi, decoders = 0, windows = 0;
                for (bi = 0; bi < blocks && bi < PORT_MEM_KIND_COUNT; bi++) {
                    if (uses[bi].kind == PORT_MEM_DECODER) decoders++;
                    if (uses[bi].kind == PORT_MEM_VIDEO_WINDOW) windows++;
                }
                CHECK_INT(decoders, 1);
                CHECK(windows >= 1);
            }
            port_sleep_ms(80);
            CHECK(port_video_frames() >= 1);
            CHECK(port_video_position_ms() >= 50);
            port_video_pause(1);
            p0 = port_video_position_ms();
            f0 = port_video_frames();
            port_sleep_ms(120);
            CHECK_INT(port_video_position_ms(), p0);
            CHECK_INT(port_video_frames(), f0);
            port_video_pause(0);
            for (vwaited = 0; vwaited < 2000 && !port_video_finished();
                 vwaited += 10)
                port_sleep_ms(10);
            CHECK_INT(port_video_finished(), 1);
            CHECK(port_video_frames() >= 2);
            CHECK_INT(port_video_failed(), 0);
            port_video_close();
            CHECK_INT(host_video_active(), 0);
            CHECK_INT(host_video_reserved(), 0);
            CHECK_INT(port_mem_blocks(NULL, 0), 1);

            /* A failed stream reports the error and close still cleans up. */
            vst = pf_vstream_init(win, NW_VIDEO_CAP_MIN, &vt);
            CHECK(vst != NULL);
            if (vst) {
                CHECK_INT(pf_vstream_add(vst, &sm), PF_OK);
                CHECK_INT(port_video_open(vst, NULL, NW_VIDEO_CAP_MIN, 0), PF_OK);
                pf_vstream_fail(vst);
                CHECK_INT(port_video_failed(), 1);
                CHECK(port_video_error()[0] != 0);
                port_video_close();
                CHECK_INT(host_video_active(), 0);
                CHECK_INT(host_video_reserved(), 0);
            }
        }
        unsetenv("AGLANTHA_HOST_VIDEO");
        port_mem_free_large(win);
        CHECK_INT(port_mem_blocks(NULL, 0), 0);
    }

    /* Settings edits from the UI must not alter ApiCtx during an active job. */
    {
        Settings changed = s;
        int before = fake_stat("requests", 0);
        int current = before;
        int home_req = ++req;
        int got_req = 0;
        fake_set_delay(500);
        nw_request_home(w, home_req, API_HOME_LIBS | API_HOME_RESUME |
                        API_HOME_NEXTUP | API_HOME_LATEST);
        for (waited = 0; waited < 1000 && current <= before; waited += 10) {
            port_sleep_ms(10);
            current = fake_stat("requests", 0);
        }
        CHECK(current > before);
        changed.conn.port = 1;
        nw_set_config(w, &changed, 0);
        got = 0;
        for (waited = 0; waited < 8000; waited += 20) {
            if (nw_take_home(w, &got_req, &home) && got_req == home_req) {
                got = 1;
                break;
            }
            port_sleep_ms(20);
        }
        CHECK_INT(got, 1);
        CHECK_INT(home.library_count, 3);
        nw_set_config(w, &s, 0);
        fake_set_delay(0);
    }

    nw_request_detail(w, ++req, "e1");
    memset(&detail, 0, sizeof(detail));
    got = 0;
    for (waited = 0; waited < 5000; waited += 20) {
        if (nw_take_detail(w, &req, &detail)) { got = 1; break; }
        port_sleep_ms(20);
    }
    CHECK_INT(got, 1);
    CHECK_STR(detail.item.name, "First Light");
    CHECK_INT(detail.item.type, PF_ITEM_EPISODE);

    memset(posters, 0, sizeof(posters));
    nw_request_image(w, ++req, "m1", 0, "tag-m1", 0);
    memset(&ie, 0, sizeof(ie));
    got = 0;
    for (waited = 0; waited < 5000; waited += 20) {
        if (nw_take_image(w, &ie)) { got = 1; break; }
        port_sleep_ms(20);
    }
    CHECK_INT(got, 1);
    CHECK_INT(ie.ok, 1);
    CHECK_INT(ie.slot, 0);
    CHECK(posters[10 * NW_POSTER_W + 10] != 0 || posters[50 * NW_POSTER_W + 50] != 0);
    CHECK_INT(port_jpeg_decode(0, 0, NULL, NULL, NULL), PF_E_ARG);

    nw_request_mark(w, ++req, "m3", 1, 1);
    got = 0;
    for (waited = 0; waited < 5000; waited += 20) {
        if (nw_take_mark(w, &me)) { got = 1; break; }
        port_sleep_ms(20);
    }
    CHECK_INT(got, 1);
    CHECK_INT(me.ok, 1);
    CHECK_INT(me.favorite, 1);

    /* Playback reports reach Jellyfin and update the resume position. */
    {
        PfPlaybackReport rep;
        int playing0 = fake_stat("playing", 0);
        int progress0 = fake_stat("progress", 0);
        int stopped0 = fake_stat("stopped", 0);
        memset(&rep, 0, sizeof(rep));
        pf_strlcpy(rep.item_id, "m1", sizeof(rep.item_id));
        pf_strlcpy(rep.media_source_id, "m1", sizeof(rep.media_source_id));
        pf_strlcpy(rep.play_session_id, "session-1", sizeof(rep.play_session_id));
        rep.kind = 0;
        rep.seq = 1;
        rep.position_ticks = 1800000000;
        rep.start_time_ticks = 1230000000;
        rep.audio_stream = 1;
        rep.sub_stream = -1;
        nw_request_report(w, &rep);
        for (waited = 0; waited < 5000; waited += 20) {
            if (fake_stat("playing", 0) > playing0) break;
            port_sleep_ms(20);
        }
        CHECK_INT(fake_stat("playing", 0), playing0 + 1);

        rep.kind = 1;
        rep.seq = 2;
        rep.position_ticks = 1900000000;
        rep.paused = 1;
        nw_request_report(w, &rep);
        for (waited = 0; waited < 5000; waited += 20) {
            if (fake_stat("progress", 0) > progress0) break;
            port_sleep_ms(20);
        }
        CHECK_INT(fake_stat("progress", 0), progress0 + 1);
        CHECK_INT(fake_resume("m1"), 1900000000);

        rep.kind = 2;
        rep.seq = 3;
        rep.paused = 0;
        rep.position_ticks = 2000000000;
        nw_request_report(w, &rep);
        for (waited = 0; waited < 5000; waited += 20) {
            if (fake_stat("stopped", 0) > stopped0) break;
            port_sleep_ms(20);
        }
        CHECK_INT(fake_stat("stopped", 0), stopped0 + 1);
        CHECK_INT(fake_resume("m1"), 2000000000);

        /* A progress report queued before the stop must not resurrect the
         * session after the server has been told playback stopped. */
        rep.kind = 1;
        rep.seq = 2;
        rep.position_ticks = 2100000000;
        nw_request_report(w, &rep);
        nw_wait_reports(w, 2000);
        CHECK_INT(fake_stat("progress", 0), progress0 + 1);
        CHECK_INT(fake_resume("m1"), 2000000000);
    }

    /* A full image/navigation queue reports rejected jobs instead of leaving
     * their screens in a permanent loading state. */
    {
        int before = fake_stat("requests", 0);
        int current = before;
        int full_errors = 0;
        int n;
        fake_set_delay(1200);
        nw_request_home(w, ++req, API_HOME_LIBS);
        for (waited = 0; waited < 1000 && current <= before; waited += 10) {
            port_sleep_ms(10);
            current = fake_stat("requests", 0);
        }
        CHECK(current > before);
        for (n = 0; n < 40; n++)
            nw_request_detail(w, ++req, "e1");
        while (nw_take_error(w, &ee)) {
            if (ee.kind == NW_JOB_DETAIL &&
                !strcmp(ee.msg, "Network queue full"))
                full_errors++;
        }
        CHECK_INT(full_errors, 8);
        fake_set_delay(0);
    }

    nw_get_stats(w, &st);
    CHECK(st.cache_entries >= 1);
    CHECK_INT(st.running, 1);

    nw_stop(w);
    CHECK_INT(port_thread_count(), 0);
    CHECK_INT(port_audio_calls(), 0);
    CHECK_INT(port_decode_calls(), 0);

    /* cache persists across worker restarts */
    w = nw_start(&s, posters, backdrop);
    CHECK(w != NULL);
    if (w) {
        nw_request_image(w, ++req, "m1", 0, "tag-m1", 1);
        got = 0;
        for (waited = 0; waited < 5000; waited += 20) {
            if (nw_take_image(w, &ie)) { got = 1; break; }
            port_sleep_ms(20);
        }
        CHECK_INT(got, 1);
        CHECK_INT(ie.ok, 1);
        CHECK_INT(ie.slot, 1);
        nw_get_stats(w, &st);
        CHECK(st.cache_hits >= 1);
        nw_stop(w);
    }
    (void)ee;
    CHECK_INT(port_audio_calls(), 0);
    CHECK_INT(port_decode_calls(), 0);
    fake_stop();
}

static int vpn_wait_enabled(NetWorker *w, int want, int timeout_ms)
{
    NwStats st;
    int waited = 0;
    while (waited < timeout_ms) {
        nw_get_stats(w, &st);
        if (st.vpn_enabled == want) return 1;
        port_sleep_ms(20);
        waited += 20;
    }
    nw_get_stats(w, &st);
    return st.vpn_enabled == want;
}

static int vpn_wait_error(NetWorker *w, int timeout_ms)
{
    NwStats st;
    int waited = 0;
    while (waited < timeout_ms) {
        nw_get_stats(w, &st);
        if (st.vpn_enabled && st.vpn_error[0]) return 1;
        port_sleep_ms(20);
        waited += 20;
    }
    return 0;
}

/* A VPN toggle must be visible and actionable immediately, even while the API
 * lane is inside a slow Jellyfin request.  GitHub must run on its own lane so
 * it neither waits for Jellyfin nor for the tunnel. */
TEST(test_vpn_decouple)
{
    static Settings s;
    static uint16_t posters[NW_POSTER_SLOTS * NW_POSTER_W * NW_POSTER_TEX_H];
    static uint16_t backdrop[NW_BACKDROP_TEX_W * NW_BACKDROP_H];
    static const char cfg_text[] =
        "[Interface]\n"
        "PrivateKey = dwdtCnMYpX08FsFyUbJmRd9ML4frwJkqsXf7pR25LCo=\n"
        "Address = 10.8.0.2/24\n"
        "[Peer]\n"
        "PublicKey = 3p7bfXt9wbTTW2HC7OQ1Nz+DQ8hbeGdNrfx+FG+IK08=\n"
        "Endpoint = 127.0.0.1:51999\n"
        "AllowedIPs = 0.0.0.0/0\n";
    NetWorker *w;
    NwStats st;
    NwUpdateListEvent le;
    HomeData home;
    int hreq = 0;
    char cfg[400], api[300];
    int req = 9000;
    int port = fake_port() + 11;

    if (fake_start(port, "normal") != 0) { CHECK(0); return; }
    pf_strlcpy(cfg, test_path("decouple-wg.conf"), sizeof(cfg));
    CHECK_INT(port_fs_write_file_atomic(cfg, cfg_text, strlen(cfg_text)), PF_OK);
    snprintf(api, sizeof(api), "http://127.0.0.1:%d/api/github/releases", port);
    setenv(PF_UPDATE_API_ENV, api, 1);

    settings_defaults(&s);
    s.vpn_enabled = 0;
    pf_strlcpy(s.vpn_config_path, cfg, sizeof(s.vpn_config_path));
    fake_conn(&s.conn, port);
    w = nw_start(&s, posters, backdrop);
    CHECK(w != NULL);
    if (!w) { fake_stop(); return; }

    /* Hold the API lane with a slow home request, then toggle the VPN. */
    fake_set_delay(600);
    nw_request_home(w, ++req, API_HOME_LIBS | API_HOME_RESUME |
                    API_HOME_NEXTUP | API_HOME_LATEST);
    port_sleep_ms(100);
    s.vpn_enabled = 1;
    nw_set_config(w, &s, 0);
    CHECK_INT(vpn_wait_enabled(w, 1, 300), 1);

    /* The pump, not the API lane, must start the engine. */
    {
        int waited = 0, started = 0;
        while (waited < 1500) {
            nw_get_stats(w, &st);
            if (st.vpn.endpoint_host[0]) { started = 1; break; }
            port_sleep_ms(20);
            waited += 20;
        }
        CHECK_INT(started, 1);
    }

    s.vpn_enabled = 0;
    nw_set_config(w, &s, 0);
    CHECK_INT(vpn_wait_enabled(w, 0, 300), 1);
    fake_set_delay(0);
    {
        int waited = 0;
        while (waited < 5000 && !nw_take_home(w, &hreq, &home)) {
            port_sleep_ms(20);
            waited += 20;
        }
    }

    /* GitHub on the public lane while the API lane waits for the tunnel. */
    s.vpn_enabled = 1;
    nw_set_config(w, &s, 0);
    port_sleep_ms(200);
    nw_request_home(w, ++req, API_HOME_LIBS);
    port_sleep_ms(100);
    nw_request_update_list(w, ++req);
    memset(&le, 0, sizeof(le));
    {
        int waited = 0, got = 0;
        while (waited < 2000) {
            if (nw_take_update_list(w, &le)) { got = 1; break; }
            port_sleep_ms(20);
            waited += 20;
        }
        CHECK_INT(got, 1);
        CHECK_INT(le.ok, 1);
    }

    /* A missing config must surface as an error and back off, not spin. */
    s.vpn_enabled = 0;
    nw_set_config(w, &s, 0);
    (void)vpn_wait_enabled(w, 0, 300);
    pf_strlcpy(s.vpn_config_path, test_path("missing-wg.conf"),
               sizeof(s.vpn_config_path));
    s.vpn_enabled = 1;
    nw_set_config(w, &s, 0);
    CHECK_INT(vpn_wait_error(w, 1500), 1);
    s.vpn_enabled = 0;
    nw_set_config(w, &s, 0);
    (void)vpn_wait_enabled(w, 0, 300);

    nw_stop(w);
    unsetenv(PF_UPDATE_API_ENV);
    fake_stop();
}
