/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bandwidth test: result classification, Jellyfin endpoint, worker event and
 * the Settings -> Network flow. */
#include "model/bandwidth.h"
#include "model/worker.h"
#include "jelly/api.h"

static int bw_suggested_is_option(int value)
{
    return settings_find_index(&settings_bitrates, value) > 0 ||
           value == settings_option_value(&settings_bitrates, 0);
}

/* Pure helpers: rates, quality bands and suggestions stay in one place so the
 * UI and the worker cannot disagree. */
static void test_bandwidth_math(void)
{
    CHECK_INT(pf_bandwidth_kbps(125000, 1000), 1000);
    CHECK_INT(pf_bandwidth_kbps(512 * 1024, 1000), 4194);
    CHECK_INT(pf_bandwidth_kbps(0, 1000), 0);
    CHECK_INT(pf_bandwidth_kbps(1000, 0), 8000);

    CHECK_INT(pf_bandwidth_quality(700), PF_BW_POOR);
    CHECK_INT(pf_bandwidth_quality(1500), PF_BW_FAIR);
    CHECK_INT(pf_bandwidth_quality(3500), PF_BW_GOOD);
    CHECK_INT(pf_bandwidth_quality(6000), PF_BW_EXCELLENT);
    CHECK_STR(pf_bandwidth_quality_name(PF_BW_POOR), "Poor");
    CHECK_STR(pf_bandwidth_quality_name(PF_BW_EXCELLENT), "Excellent");

    /* A 65% target, rounded down to an offered bitrate. */
    CHECK_INT(pf_bandwidth_suggest_kbps(1000), 500);
    CHECK_INT(pf_bandwidth_suggest_kbps(2000), 1000);
    CHECK_INT(pf_bandwidth_suggest_kbps(3000), 1500);
    CHECK_INT(pf_bandwidth_suggest_kbps(10000), 3500);
    CHECK_INT(pf_bandwidth_suggest_kbps(1), 300);
    CHECK_INT(bw_suggested_is_option(pf_bandwidth_suggest_kbps(5000)), 1);
}

static void bw_api_auth(ApiCtx *ctx, Settings *s, int port)
{
    char err[API_ERR_MAX];
    settings_defaults(s);
    fake_conn(&s->conn, port);
    pf_strlcpy(s->device_id, "bw-test", sizeof(s->device_id));
    api_init(ctx, s);
    ctx->on_auth = NULL;
    err[0] = 0;
    CHECK_INT(api_authenticate(ctx, err, sizeof(err)), PF_OK);
}

static void test_bandwidth(void)
{
    Settings s;
    ApiCtx ctx;
    char err[API_ERR_MAX];
    PfMemStats before_mem, after_mem;
    size_t len = 0;
    int fallback = 0;
    int before, port = fake_port() + 3;
    const int sample = 32 * 1024;

    test_bandwidth_math();

    if (fake_start(port, "normal") != 0) { CHECK(0); return; }
    bw_api_auth(&ctx, &s, port);

    before = fake_stat("bw_requests", 0);
    err[0] = 0;
    /* The sample is streamed and counted, never buffered: no heap block for
     * the payload on a console with little free RAM. */
    before_mem = pf_mem_stats();
    CHECK_INT(api_bandwidth_test(&ctx, "m1", sample, &len, &fallback, err,
                                 sizeof(err)), PF_OK);
    after_mem = pf_mem_stats();
    CHECK_INT((long long)len, sample);
    CHECK_INT(fallback, 0);
    CHECK_INT(after_mem.allocs, before_mem.allocs);
    CHECK(fake_stat("bw_requests", 0) > before);

    CHECK_INT(api_bandwidth_test(&ctx, "m1", 0, &len, &fallback, err,
                                 sizeof(err)), PF_E_ARG);
    fake_stop();

    /* A server without the endpoint falls back to a bounded item download. */
    if (fake_start(port, "no-bitrate") != 0) { CHECK(0); return; }
    bw_api_auth(&ctx, &s, port);
    len = 0;
    fallback = 0;
    err[0] = 0;
    CHECK_INT(api_bandwidth_test(&ctx, "m1", sample, &len, &fallback, err,
                                 sizeof(err)), PF_OK);
    CHECK_INT(fallback, 1);
    CHECK_INT((long long)len, sample);
    CHECK(fake_stat("downloads", 0) >= 1);

    /* No test endpoint and no usable item: say so instead of a generic error. */
    err[0] = 0;
    CHECK_INT(api_bandwidth_test(&ctx, "", sample, &len, &fallback, err,
                                 sizeof(err)),
              PF_E_UNSUPPORTED);
    CHECK(strstr(err, "no bandwidth test endpoint") != NULL);
    fake_stop();
}

static void test_bandwidth_worker(void)
{
    static Settings s;
    static uint16_t posters[NW_POSTER_SLOTS * NW_POSTER_W * NW_POSTER_TEX_H];
    static uint16_t backdrop[NW_BACKDROP_TEX_W * NW_BACKDROP_H];
    NetWorker *w;
    NwSessionEvent se;
    NwBandwidthEvent be;
    NwStats st;
    int waited, got, req = 4000;
    int port = fake_port();

    if (fake_start(port, "normal") != 0) { CHECK(0); return; }
    settings_defaults(&s);
    fake_conn(&s.conn, port);
    pf_strlcpy(s.device_id, "bw-worker", sizeof(s.device_id));
    s.cache_mb = 4;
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
    if (got) {
        pf_strlcpy(s.token, se.session.token, sizeof(s.token));
        pf_strlcpy(s.user_id, se.session.user_id, sizeof(s.user_id));
    }

    nw_request_bandwidth(w, ++req, "m1");
    memset(&be, 0, sizeof(be));
    got = 0;
    for (waited = 0; waited < 20000; waited += 20) {
        if (nw_take_bandwidth(w, &be)) { got = 1; break; }
        port_sleep_ms(20);
    }
    CHECK_INT(got, 1);
    CHECK_INT(be.req, req);
    CHECK_INT(be.ok, 1);
    CHECK(be.kbps > 0);
    CHECK(be.bytes >= 1024 * 1024);   /* three 512 KiB samples */
    CHECK(be.elapsed_ms > 0);
    CHECK(bw_suggested_is_option(be.suggested_kbps));
    CHECK(be.quality >= PF_BW_POOR && be.quality < PF_BW_QUALITY_COUNT);
    nw_get_stats(w, &st);
    CHECK_INT(st.bw_running, 0);
    nw_stop(w);
    fake_stop();

    /* A 5xx from the endpoint becomes a clear failure, not a hang. */
    if (fake_start(port, "bitrate-error") != 0) { CHECK(0); return; }
    w = nw_start(&s, posters, backdrop);
    CHECK(w != NULL);
    if (!w) { fake_stop(); return; }
    memset(&se, 0, sizeof(se));
    nw_request_auth(w, ++req);
    for (waited = 0; waited < 5000; waited += 20) {
        if (nw_take_session(w, &se)) break;
        port_sleep_ms(20);
    }
    nw_request_bandwidth(w, ++req, "");
    memset(&be, 0, sizeof(be));
    got = 0;
    for (waited = 0; waited < 20000; waited += 20) {
        if (nw_take_bandwidth(w, &be)) { got = 1; break; }
        port_sleep_ms(20);
    }
    CHECK_INT(got, 1);
    CHECK_INT(be.ok, 0);
    CHECK(strstr(be.err, "server error") != NULL ||
          strstr(be.err, "Jellyfin") != NULL);
    nw_stop(w);
    fake_stop();
}

static int pred_bw_done(App *a)
{
    return a->bw_state == APP_BW_DONE || a->bw_state == APP_BW_FAILED;
}

/* End-to-end: open Settings -> Network, run the test and apply the result. */
static void test_bandwidth_ui(void)
{
    static App app;
    int port = fake_port() + 4;
    char host[64];
    int i;

    if (fake_start(port, "normal") != 0) { CHECK(0); return; }
    system("rm -rf build/test-bandwidth");
    snprintf(host, sizeof(host), "http://127.0.0.1:%d", port);
    setenv("JELLYFIN_HOST", host, 1);
    setenv("JELLYFIN_USER", "admin", 1);
    setenv("JELLYFIN_PASSWORD", "secret", 1);
    unsetenv("AGLANTHA_NO_AUTOCONN");
    unsetenv("AGLANTHA_OSK_TEXT");

    CHECK_INT(port_gfx_init(), PF_OK);
    CHECK_INT(app_init(&app, "build/test-bandwidth"), PF_OK);
    CHECK(app_wait(&app, pred_home_loaded, 12000));

    app_tap(&app, PFK_SELECT);
    CHECK_INT(app_page(&app)->id, PAGE_SETTINGS);
    app_tap(&app, PFK_R);
    CHECK_INT(app.settings_tab, 1);
    for (i = 0; i < 4; i++) app_tap(&app, PFK_DOWN);
    CHECK_INT(app_page(&app)->detail_focus, 4);

    app_tap(&app, PFK_CROSS);
    /* Loopback can finish inside the first frames; either state is valid. */
    CHECK(app.bw_state == APP_BW_RUNNING || app.bw_state == APP_BW_DONE);
    CHECK(app_wait(&app, pred_bw_done, 20000));
    CHECK(app.bw_kbps > 0);
    CHECK(bw_suggested_is_option(app.bw_suggested_kbps));
    CHECK(app.bw_quality >= PF_BW_POOR && app.bw_quality < PF_BW_QUALITY_COUNT);

    /* Cross offers the suggestion; confirm it and keep the pref. */
    app_tap(&app, PFK_CROSS);
    if (app.confirm_active) {
        CHECK(strstr(app.confirm_title, "bitrate") != NULL);
        app_tap(&app, PFK_CROSS);
    }
    CHECK_INT(app.cfg.bitrate_kbps, app.bw_suggested_kbps);

    /* A running stream must not be disturbed by a measurement. */
    app.video_state = 2;
    app.bw_state = APP_BW_IDLE;
    app_tap(&app, PFK_CROSS);
    CHECK_INT(app.bw_state, APP_BW_IDLE);
    CHECK(strstr(app.toast, "Stop playback") != NULL);
    app.video_state = 0;

    app_shutdown(&app);
    unsetenv("JELLYFIN_HOST");
    unsetenv("JELLYFIN_USER");
    unsetenv("JELLYFIN_PASSWORD");
    fake_stop();
}
