/* SPDX-License-Identifier: GPL-3.0-or-later */
/* API, HTTP and worker integration tests against the fake Jellyfin server. */
#include "io/http.h"
#include "model/worker.h"
#include "jelly/api.h"
#include "base/log.h"
#include "base/json.h"
#include "io/http.h"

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
    CHECK_INT(home.latest_count, 4);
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
    CHECK_INT(detail_audio_index(&detail, "jpn") >= 0, 1);
    CHECK_INT(detail_sub_index(&detail, "eng") >= 0, 1);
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
        CHECK_INT(api_playback_info(&ctx, &item, 1500, 0, -2, -2, &pb, err,
                                    sizeof(err)), PF_OK);
        CHECK_INT(pb.direct, 0);
        CHECK(strstr(pb.url, "/stream.mp4") != NULL);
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

    /* Local subtitle fetch: a text track comes back as SRT. */
    {
        NwSubtitleEvent sube;
        int sub_req = ++req;
        int sub_got = 0;
        memset(&sube, 0, sizeof(sube));
        nw_request_subtitle(w, sub_req, "m1", "m1", 3);
        for (waited = 0; waited < 5000; waited += 20) {
            if (nw_take_subtitle(w, &sube)) { sub_got = 1; break; }
            port_sleep_ms(20);
        }
        CHECK_INT(sub_got, 1);
        CHECK_INT(sube.req, sub_req);
        CHECK_INT(sube.ok, 1);
        CHECK(sube.len > 0);
        CHECK(sube.data != NULL && strstr(sube.data, "Hello from the server") != NULL);
        CHECK_INT(sube.data[sube.len], 0);
        /* The event now owns the text; the UI must release it. */
        pf_mem_free((void *)sube.data);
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
