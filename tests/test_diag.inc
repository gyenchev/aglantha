/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Support-bundle contents, redaction and the worker write path. */
#include "model/diag.h"
#include "model/settings.h"
#include "model/worker.h"
#include "port/port.h"

static void test_diag_bundle(void)
{
    static char out[DIAG_BUNDLE_MAX];
    DiagInfo d;
    Settings s;
    size_t n;

    memset(&d, 0, sizeof(d));
    d.app_version = "1.4.0";
    d.build_info = "test compiler";
    d.platform = "host";
    d.device_id = "aglantha-0123456789abcdef";
    d.generated_unix = 1700000000ULL;
    d.mem_free = 12u * 1024u * 1024u;
    d.mem_largest = 11u * 1024u * 1024u;
    d.heap_now = 800u * 1024u;
    d.heap_peak = 1500u * 1024u;
    d.threads = 4;
    d.uptime_s = 3723;
    d.frame_ms = 15;
    d.frame_ms_max = 66;
    d.fps = 60;
    d.server_name = "Test Jellyfin";
    d.server_version = "10.9.9";
    d.net.wifi = "connected";
    d.net.vpn_state = "up";
    d.net.vpn_enabled = 1;
    d.net.vpn_up = 1;
    d.net.peers = 2;
    d.net.rx_bytes = 123456;
    d.net.tx_bytes = 7890;
    d.cache.poster_entries = 42;
    d.cache.poster_bytes = 2u * 1024u * 1024u;
    d.cache.poster_max = 32u * 1024u * 1024u;
    d.cache.poster_hits = 7;
    d.cache.poster_misses = 3;
    d.cache.playback_bytes = 1024;
    d.cache.playback_max = 512u * 1024u * 1024u;

    /* The settings snapshot is a whitelist: secrets and the server address are
     * not part of DiagSettings at all. */
    settings_defaults(&s);
    pf_strlcpy(s.conn.password, "hunter2-super-secret", sizeof(s.conn.password));
    pf_strlcpy(s.token, "tok-secret-abc", sizeof(s.token));
    pf_strlcpy(s.conn.host, "10.9.8.7", sizeof(s.conn.host));
    pf_strlcpy(s.conn.user, "private-user", sizeof(s.conn.user));
    s.theme = PF_THEME_MIDNIGHT;
    s.ui_size = 1;
    s.bitrate_kbps = 1500;
    s.video_buffer = PF_BUFFER_SD;
    s.video_cache_mb = 256;
    s.seek_repeat_ms = 300;
    s.sub_render = PF_SUB_RENDER_LOCAL;
    s.sub_size = PF_SUB_SIZE_LARGE;
    s.sub_position = PF_SUB_POS_TOP;
    s.sub_outline = 0;
    s.sub_background = 1;
    s.sub_delay_ms = -200;
    s.audio_boost_db = 6;
    s.vpn_enabled = 1;
    s.network_profile = 3;
    s.sort_mode = PF_SORT_RATING;
    s.filter_mode = PF_FILTER_FAVORITES;
    s.library_view = 1;
    s.library_titles = 0;
    s.home_libraries = 0;
    s.home_resume = 1;
    s.home_nextup = 0;
    s.home_latest = 1;
    s.cache_mb = 64;
    s.cpu_mhz = 333;

    pf_diag_settings(&d.cfg, &s);
    CHECK_INT(d.cfg.theme, PF_THEME_MIDNIGHT);
    CHECK_INT(d.cfg.bitrate_kbps, 1500);
    CHECK_INT(d.cfg.sub_delay_ms, -200);
    CHECK_INT(d.cfg.audio_boost_db, 6);
    CHECK_INT(d.cfg.vpn_enabled, 1);

    n = pf_diag_build(out, sizeof(out), &d);
    CHECK(n > 200);
    CHECK_INT((long long)strlen(out), (long long)n);
    CHECK(strstr(out, "Aglantha support bundle") != NULL);
    CHECK(strstr(out, "app: Aglantha 1.4.0") != NULL);
    CHECK(strstr(out, "platform: host") != NULL);
    CHECK(strstr(out, "device id: aglantha-0123456789abcdef") != NULL);
    CHECK(strstr(out, "heap peak 1500 KB") != NULL);
    CHECK(strstr(out, "frame: 15 ms (max 66) at 60 FPS") != NULL);
    CHECK(strstr(out, "server: Test Jellyfin 10.9.9") != NULL);
    CHECK(strstr(out, "vpn up") != NULL);
    CHECK(strstr(out, "posters 42 entries") != NULL);
    CHECK(strstr(out, "bitrate 1500 kbps") != NULL);
    CHECK(strstr(out, "subtitles: render 1") != NULL);

    /* Redaction: the actual secret values and the server address/user must not
     * appear anywhere, and the bundle says so explicitly. */
    CHECK(strstr(out, "hunter2") == NULL);
    CHECK(strstr(out, "tok-secret") == NULL);
    CHECK(strstr(out, "10.9.8.7") == NULL);
    CHECK(strstr(out, "private-user") == NULL);
    CHECK(strstr(out, "no password") != NULL);

    /* Logging off means no log tail at all. */
    CHECK(strstr(out, "log tail") == NULL);

    d.log_tail = "boot: ready\nworker: started\n";
    n = pf_diag_build(out, sizeof(out), &d);
    CHECK(n > 200);
    CHECK(strstr(out, "log tail") != NULL);
    CHECK(strstr(out, "boot: ready") != NULL);
    CHECK(strstr(out, "worker: started") != NULL);

    /* A tiny buffer stays NUL-terminated and says it was cut. */
    {
        char small[400];
        n = pf_diag_build(small, sizeof(small), &d);
        CHECK(n < sizeof(small));
        CHECK_INT((long long)strlen(small), (long long)n);
        CHECK(strstr(small, "bundle truncated") != NULL);
    }

    /* NULL and zero-capacity calls are harmless. */
    CHECK_INT((long long)pf_diag_build(NULL, 10, &d), 0);
    CHECK_INT((long long)pf_diag_build(out, 0, &d), 0);
}

static void test_diag_worker_export(void)
{
    static Settings s;
    static uint16_t posters[NW_POSTER_SLOTS * NW_POSTER_W * NW_POSTER_TEX_H];
    static uint16_t backdrop[NW_BACKDROP_TEX_W * NW_BACKDROP_H];
    static char filebuf[512];
    NetWorker *w;
    NwDiagEvent ev;
    size_t len = 0;
    int waited, got = 0;
    const char *bundle = "Aglantha support bundle\napp: test\n";

    settings_defaults(&s);
    s.cache_mb = 4;
    pf_strlcpy(s.device_id, "diag-test", sizeof(s.device_id));
    port_fs_remove(test_path("aglantha-support.txt"));
    w = nw_start(&s, posters, backdrop);
    CHECK(w != NULL);
    if (!w) return;

    nw_request_diag_export(w, 77, bundle);
    memset(&ev, 0, sizeof(ev));
    for (waited = 0; waited < 5000; waited += 20) {
        if (nw_take_diag(w, &ev)) { got = 1; break; }
        port_sleep_ms(20);
    }
    CHECK_INT(got, 1);
    CHECK_INT(ev.req, 77);
    CHECK_INT(ev.ok, 1);
    CHECK(strstr(ev.path, "aglantha-support.txt") != NULL);
    CHECK(port_fs_read_file(test_path("aglantha-support.txt"), filebuf,
                            sizeof(filebuf), &len) == PF_OK);
    CHECK_INT((long long)len, (long long)strlen(bundle));
    CHECK(memcmp(filebuf, bundle, strlen(bundle)) == 0);

    /* A second export must overwrite the same file rather than leave copies
     * on the Memory Stick. */
    nw_request_diag_export(w, 78, "short\n");
    memset(&ev, 0, sizeof(ev));
    got = 0;
    for (waited = 0; waited < 5000; waited += 20) {
        if (nw_take_diag(w, &ev)) { got = 1; break; }
        port_sleep_ms(20);
    }
    CHECK_INT(got, 1);
    CHECK_INT(ev.ok, 1);
    CHECK(port_fs_read_file(test_path("aglantha-support.txt"), filebuf,
                            sizeof(filebuf), &len) == PF_OK);
    CHECK_INT((long long)len, 6);

    port_fs_remove(test_path("aglantha-support.txt"));
    nw_stop(w);
}

static void test_diag(void)
{
    test_diag_bundle();
    test_diag_worker_export();
}
