/* SPDX-License-Identifier: GPL-3.0-or-later */
/* GitHub issue report: title/body/JSON text, the token file and the worker
 * POST against the fake server. */
#include "base/report.h"
#include "base/secret.h"
#include "model/worker.h"
#include "port/port.h"

static void test_report_text(void)
{
    static uint8_t arena_mem[16384];
    PfArena arena;
    PfJson *root = NULL;
    char title[PF_REPORT_TITLE_MAX];
    char body[PF_REPORT_BODY_MAX];
    char json[PF_REPORT_JSON_MAX];
    char url[PF_REPORT_URL_MAX];
    char token[PF_REPORT_TOKEN_MAX];
    char small[40];
    char short_name[32];
    int number = -1;
    static const char *const RESPONSE =
        "{\"number\":42,\"html_url\":"
        "\"https://github.com/gyenchev/aglantha/issues/42\"}";

    CHECK_INT(pf_report_title("  vpn drops after resume  ", title,
                              sizeof(title)), PF_OK);
    CHECK_STR(title, "Aglantha report: vpn drops after resume");
    CHECK_INT(pf_report_title(" \t ", title, sizeof(title)), PF_E_ARG);
    CHECK_INT(pf_report_title("a\nb\tc", title, sizeof(title)), PF_OK);
    CHECK_STR(title, "Aglantha report: abc");
    /* The PSP keyboard can produce lone surrogates; the issue JSON must be
     * valid UTF-8, so a broken byte becomes '?'.  Valid sequences survive. */
    CHECK_INT(pf_report_title("bad \xC3 byte", title, sizeof(title)), PF_OK);
    CHECK_STR(title, "Aglantha report: bad ? byte");
    CHECK_INT(pf_report_title("caf\xC3\xA9", title, sizeof(title)), PF_OK);
    CHECK_STR(title, "Aglantha report: caf\xC3\xA9");
    CHECK_INT(pf_report_title("host 10.0.0.5", title, sizeof(title)), PF_OK);
    CHECK_STR(title, "Aglantha report: host ********");

    CHECK_INT(pf_report_body("psp-01", "- RAM: 1 MB",
                             "[0.1] host 10.0.0.5 user=alice ok\n"
                             "[0.2] wifi 192.168.1.9 fe80::1 "
                             "aa:bb:cc:dd:ee:ff\n"
                             "[0.3] mail bob@example.com SSID HomeNet\n",
                             "10.0.0.5", "alice", body, sizeof(body)), PF_OK);
    CHECK(strstr(body, "Aglantha report: psp-01") != NULL);
    CHECK(strstr(body, "10.0.0.5") == NULL);
    CHECK(strstr(body, "alice") == NULL);
    CHECK(strstr(body, "[0.1] host ******** user=***** ok") != NULL);
    CHECK(strstr(body, "192.168.1.9") == NULL);
    CHECK(strstr(body, "fe80::1") == NULL);
    CHECK(strstr(body, "aa:bb:cc:dd:ee:ff") == NULL);
    CHECK(strstr(body, "example.com") == NULL);
    CHECK(strstr(body, "HomeNet") == NULL);
    CHECK(strstr(body, "~~~ log") != NULL);
    snprintf(short_name, sizeof(short_name), "%s", "user=a about a");
    pf_report_scrub(short_name, "a");
    CHECK_STR(short_name, "user=* about *");
    CHECK_INT(pf_report_body("x", "m", "l", "h", "u", small, sizeof(small)),
              PF_E_MEM);

    CHECK_INT(pf_report_json(title, body, json, sizeof(json)), PF_OK);
    pf_arena_init(&arena, arena_mem, sizeof(arena_mem));
    CHECK_INT(pf_json_parse(json, strlen(json), &arena, &root), PF_OK);
    CHECK_STR(pf_json_str(pf_json_get(root, "title"), ""), title);
    CHECK_STR(pf_json_str(pf_json_get(root, "body"), ""), body);

    CHECK_INT(pf_report_parse(RESPONSE, strlen(RESPONSE), &number, url,
                              sizeof(url)), PF_OK);
    CHECK_INT(number, 42);
    CHECK_STR(url, "https://github.com/gyenchev/aglantha/issues/42");
    CHECK_INT(pf_report_parse("not json", 8, &number, url, sizeof(url)),
              PF_E_PARSE);

    CHECK_INT(pf_report_parse_token("token=abc123\n",
                                    strlen("token=abc123\n"), token,
                                    sizeof(token)), PF_OK);
    CHECK_STR(token, "abc123");
    CHECK_INT(pf_report_parse_token("# comment\nid=x\n",
                                    strlen("# comment\nid=x\n"), token,
                                    sizeof(token)), PF_E_NOTFOUND);
    CHECK_INT(pf_report_parse_token("token = 'q r'\n",
                                    strlen("token = 'q r'\n"), token,
                                    sizeof(token)), PF_OK);
    CHECK_STR(token, "q r");
}

static void test_report_import(void)
{
    static App app;
    char path[200];
    char base[400];
    char sealed[420];
    PfSecrets sec;

    memset(&app, 0, sizeof(app));
    port_fs_mkdir(test_path("report"));
    pf_strlcpy(app.data_dir, test_path("report"), sizeof(app.data_dir));
    snprintf(app.settings_path, sizeof(app.settings_path), "%s/settings.txt",
             app.data_dir);
    pf_strlcpy(path, test_path("report/report.txt"), sizeof(path));
    setenv("AGLANTHA_HW_ID", "unit-console-report", 1);
    CHECK_INT(port_fs_write_file_atomic(path, "token=ghp_test\n", 15), 0);

    app_issue_import_token(&app);
    CHECK(!port_fs_exists(path));

    snprintf(base, sizeof(base), "%s.report", app.settings_path);
    pf_secret_path(base, sealed, sizeof(sealed));
    memset(&sec, 0, sizeof(sec));
    CHECK_INT(pf_secret_load(sealed, &sec), PF_OK);
    CHECK_STR(sec.token, "ghp_test");
    memset(&sec, 0, sizeof(sec));
}

static void test_report_template(void)
{
    static App app;
    char path[200];
    char base[400];
    char sealed[420];
    char text[512];
    size_t len = 0;
    PfSecrets sec;

    memset(&app, 0, sizeof(app));
    port_fs_mkdir(test_path("report-new"));
    pf_strlcpy(app.data_dir, test_path("report-new"), sizeof(app.data_dir));
    snprintf(app.settings_path, sizeof(app.settings_path), "%s/settings.txt",
             app.data_dir);
    setenv("AGLANTHA_HW_ID", "unit-console-report", 1);
    pf_strlcpy(path, test_path("report-new/report.txt"), sizeof(path));
    snprintf(base, sizeof(base), "%s.report", app.settings_path);
    pf_secret_path(base, sealed, sizeof(sealed));
    port_fs_remove(path);
    port_fs_remove(sealed);

    app_issue_import_token(&app);
    CHECK(port_fs_exists(path));
    memset(text, 0, sizeof(text));
    CHECK_INT(port_fs_read_file(path, text, sizeof(text) - 1, &len), PF_OK);
    CHECK(strstr(text, "token=" PF_REPORT_TOKEN_PLACEHOLDER) != NULL);

    /* The placeholder is not sealed, so the file stays editable. */
    app_issue_import_token(&app);
    CHECK(port_fs_exists(path));
    CHECK(!port_fs_exists(sealed));

    /* A real token imports and removes the plain file. */
    CHECK_INT(port_fs_write_file_atomic(path, "token=ghp_real\n",
                                        strlen("token=ghp_real\n")), 0);
    app_issue_import_token(&app);
    CHECK(!port_fs_exists(path));
    memset(&sec, 0, sizeof(sec));
    CHECK_INT(pf_secret_load(sealed, &sec), PF_OK);
    CHECK_STR(sec.token, "ghp_real");
    memset(&sec, 0, sizeof(sec));
}

static int report_wait(NetWorker *w, NwIssueEvent *ev, int timeout_ms)
{
    int waited = 0;
    while (waited < timeout_ms) {
        if (nw_take_issue(w, ev)) return 1;
        port_sleep_ms(20);
        waited += 20;
    }
    return nw_take_issue(w, ev);
}

static void test_report_worker(void)
{
    static Settings s;
    static uint16_t posters[NW_POSTER_SLOTS * NW_POSTER_W * NW_POSTER_TEX_H];
    static uint16_t backdrop[NW_BACKDROP_TEX_W * NW_BACKDROP_H];
    NetWorker *w;
    NwIssueEvent ev;
    char api[300];
    char ring[PF_REPORT_LOG_MAX];
    int req = 8000;
    int port = fake_port() + 8;

    if (fake_start(port, "normal") != 0) { CHECK(0); return; }
    settings_defaults(&s);
    fake_conn(&s.conn, port);
    pf_strlcpy(s.device_id, "report-worker", sizeof(s.device_id));
    s.cache_mb = 2;
    snprintf(api, sizeof(api), "http://127.0.0.1:%d/api/github/issues", port);
    setenv(PF_REPORT_API_ENV, api, 1);
    CHECK_INT(fake_stat("report_issues", -1), 0);

    w = nw_start(&s, posters, backdrop);
    CHECK(w != NULL);
    if (!w) { fake_stop(); return; }

    nw_request_issue(w, ++req, "vpn drops", "test-token");
    memset(&ev, 0, sizeof(ev));
    CHECK(report_wait(w, &ev, 10000));
    CHECK_INT(ev.req, req);
    CHECK_INT(ev.ok, 1);
    CHECK_INT(ev.number, 1);
    CHECK(strstr(ev.url, "/issues/1") != NULL);
    CHECK_INT(fake_stat("report_issues", -1), 1);

    /* A rejected token surfaces GitHub's message instead of a bare 401. */
    nw_request_issue(w, ++req, "bad token", "wrong-token");
    memset(&ev, 0, sizeof(ev));
    CHECK(report_wait(w, &ev, 10000));
    CHECK_INT(ev.ok, 0);
    CHECK(strstr(ev.err, "Bad credentials") != NULL);

    pf_log_ring(ring, sizeof(ring));
    CHECK(strstr(ring, "test-token") == NULL);
    CHECK(strstr(ring, "wrong-token") == NULL);

    nw_stop(w);
    fake_stop();
    unsetenv(PF_REPORT_API_ENV);
}

static void test_report(void)
{
    test_report_text();
    test_report_import();
    test_report_template();
    test_report_worker();
}
