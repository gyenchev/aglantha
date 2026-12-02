/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Update manifest parsing, safe version comparison and the worker download
 * path against the fake server. */
#include "model/update.h"
#include "model/worker.h"
#include "io/http.h"
#include "port/port.h"

static int update_wait_event(NetWorker *w, NwUpdateEvent *ev, int timeout_ms)
{
    int waited = 0;
    while (waited < timeout_ms) {
        if (nw_take_update(w, ev)) return 1;
        port_sleep_ms(20);
        waited += 20;
    }
    return nw_take_update(w, ev);
}

static int download_wait_event(NetWorker *w, NwDownloadEvent *ev, int timeout_ms)
{
    int waited = 0;
    while (waited < timeout_ms) {
        if (nw_take_download(w, ev)) return 1;
        port_sleep_ms(20);
        waited += 20;
    }
    return nw_take_download(w, ev);
}

static void test_update_versions(void)
{
    CHECK_INT(pf_version_compare("1.4.0", "1.4.0"), 0);
    CHECK_INT(pf_version_compare("1.5.0", "1.4.9"), 1);
    CHECK_INT(pf_version_compare("1.10.0", "1.9.9"), 1);
    CHECK_INT(pf_version_compare("1.4.9", "1.10.0"), -1);
    CHECK_INT(pf_version_compare("v1.4", "1.4.0"), 0);
    CHECK_INT(pf_version_compare("1.4.0-beta2", "1.4.0"), 0);
    CHECK_INT(pf_version_compare("2", "1.99.99"), 1);
    CHECK_INT(pf_version_compare("1.4.0.1", "1.4.0"), 1);
    CHECK_INT(pf_version_compare("", "0"), 0);
    CHECK_INT(pf_version_compare("0.9", "1.0"), -1);
    CHECK_INT(pf_version_compare(NULL, "0.0"), 0);
}

static void test_update_manifest(void)
{
    PfUpdateManifest m;
    const char *good =
        "# comment\n"
        "version=1.5.2\n"
        "url=http://192.168.1.10/aglantha/EBOOT.PBP\n"
        "size=1345678\n"
        "unknown=ignored\n"
        "notes=First line.\n"
        "notes=Second line.\n";

    memset(&m, 0, sizeof(m));
    CHECK_INT(pf_update_parse_manifest(good, strlen(good), &m), PF_OK);
    CHECK_STR(m.version, "1.5.2");
    CHECK_STR(m.url, "http://192.168.1.10/aglantha/EBOOT.PBP");
    CHECK_INT((long long)m.size, 1345678);
    CHECK(strstr(m.notes, "First line.") != NULL);
    CHECK(strstr(m.notes, "Second line.") != NULL);
    CHECK(m.notes[0] == 'F');
    CHECK(strchr(m.notes, '\n') != NULL);

    /* A manifest without a length is still valid. */
    {
        const char *no_size = "version=1.0\nurl=http://host/e.pbp\n";
        CHECK_INT(pf_update_parse_manifest(no_size, strlen(no_size), &m),
                  PF_OK);
        CHECK_INT((long long)m.size, 0);
    }
    {
        const char *missing = "version=1.5\nnotes=nothing\n";
        CHECK_INT(pf_update_parse_manifest(missing, strlen(missing), &m),
                  PF_E_PARSE);
    }
    {
        const char *no_url = "version=1.5\n";
        CHECK_INT(pf_update_parse_manifest(no_url, strlen(no_url), &m),
                  PF_E_PARSE);
    }
    {
        const char *https =
            "version=1.5\nurl=https://github.com/x/y/EBOOT.PBP\n";
        CHECK_INT(pf_update_parse_manifest(https, strlen(https), &m),
                  PF_E_UNSUPPORTED);
    }
    {
        const char *ftp = "version=1.5\nurl=ftp://host/e.pbp\n";
        CHECK_INT(pf_update_parse_manifest(ftp, strlen(ftp), &m), PF_E_PARSE);
    }
    {
        /* The body length is honoured even without a trailing NUL. */
        char buf[64];
        const char *text = "version=9.9\nurl=http://h/e.pbp\n";
        memset(buf, 'X', sizeof(buf));
        memcpy(buf, text, strlen(text));
        CHECK_INT(pf_update_parse_manifest(buf, strlen(text), &m), PF_OK);
        CHECK_STR(m.version, "9.9");
    }

    {
        char name[32];
        pf_update_target_name("http://host/a/EBOOT.PBP", name, sizeof(name));
        CHECK_STR(name, "EBOOT.PBP.new");
        pf_update_target_name("http://host/a/aglantha-psp.zip", name,
                              sizeof(name));
        CHECK_STR(name, "aglantha-psp.zip");
        pf_update_target_name("http://host/download?id=7", name, sizeof(name));
        CHECK_STR(name, "EBOOT.PBP.new");
        pf_update_target_name(NULL, name, sizeof(name));
        CHECK_STR(name, "EBOOT.PBP.new");
    }
}

static void test_update_worker(void)
{
    static Settings s;
    static uint16_t posters[NW_POSTER_SLOTS * NW_POSTER_W * NW_POSTER_TEX_H];
    static uint16_t backdrop[NW_BACKDROP_TEX_W * NW_BACKDROP_H];
    static uint8_t filebuf[8192];
    NetWorker *w;
    NwUpdateEvent ev;
    NwDownloadEvent de;
    char url[300];
    char local[320];
    size_t len = 0;
    int req = 5000;

    if (fake_start(fake_port(), "normal") != 0) { CHECK(0); return; }
    settings_defaults(&s);
    fake_conn(&s.conn, fake_port());
    pf_strlcpy(s.device_id, "update-test", sizeof(s.device_id));
    s.cache_mb = 4;
    port_fs_remove(test_path("cache/posters.pak"));
    port_fs_remove(test_path("EBOOT.PBP.new"));
    port_fs_remove(test_path("aglantha-psp.zip"));
    port_fs_remove(test_path("update.txt"));

    w = nw_start(&s, posters, backdrop);
    CHECK(w != NULL);
    if (!w) { fake_stop(); return; }

    /* Nothing configured and no update.txt: a clear "not configured" result,
     * not an error. */
    nw_request_update_check(w, ++req);
    memset(&ev, 0, sizeof(ev));
    CHECK(update_wait_event(w, &ev, 5000));
    CHECK_INT(ev.req, req);
    CHECK_INT(ev.ok, 1);
    CHECK_INT(ev.configured, 0);

    /* HTTP manifest with a newer version. */
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/update.txt",
             g_fake_actual_port ? g_fake_actual_port : fake_port());
    pf_strlcpy(s.update_url, url, sizeof(s.update_url));
    nw_set_config(w, &s, 0);
    nw_request_update_check(w, ++req);
    memset(&ev, 0, sizeof(ev));
    CHECK(update_wait_event(w, &ev, 8000));
    CHECK_INT(ev.ok, 1);
    CHECK_INT(ev.configured, 1);
    CHECK_INT(ev.newer, 1);
    CHECK_STR(ev.version, "1.4.1");
    CHECK_STR(ev.current, PF_VERSION);
    CHECK(strstr(ev.notes, "diagnostics") != NULL);
    CHECK(pf_has_prefix(ev.url, "http://127.0.0.1:"));
    CHECK(ev.size > 0);

    /* Download writes EBOOT.PBP.new next to the app and leaves it there. */
    {
        int dl_req = ++req;
        nw_request_update_download(w, dl_req, ev.url, (long long)ev.size);
        memset(&de, 0, sizeof(de));
        CHECK(download_wait_event(w, &de, 10000));
        CHECK_INT(de.req, dl_req);
        CHECK_INT(de.ok, 1);
        CHECK_STR(de.name, "EBOOT.PBP.new");
        CHECK_INT((long long)de.bytes, (long long)ev.size);
        CHECK(port_fs_read_file(test_path("EBOOT.PBP.new"), filebuf,
                                sizeof(filebuf), &len) == PF_OK);
        CHECK_INT((long long)len, (long long)ev.size);
        CHECK(memcmp(filebuf, "AGLANTHA-PSP-EBOOT", 18) == 0);
    }

    /* A relative URL in the manifest resolves against the manifest URL and a
     * .zip target gets its own file name. */
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/update-relative.txt",
             g_fake_actual_port ? g_fake_actual_port : fake_port());
    pf_strlcpy(s.update_url, url, sizeof(s.update_url));
    nw_set_config(w, &s, 0);
    nw_request_update_check(w, ++req);
    memset(&ev, 0, sizeof(ev));
    CHECK(update_wait_event(w, &ev, 8000));
    CHECK_INT(ev.ok, 1);
    CHECK(strstr(ev.url, "/aglantha/aglantha-psp.zip") != NULL);
    {
        int dl_req = ++req;
        nw_request_update_download(w, dl_req, ev.url, (long long)ev.size);
        memset(&de, 0, sizeof(de));
        CHECK(download_wait_event(w, &de, 10000));
        CHECK_INT(de.ok, 1);
        CHECK_STR(de.name, "aglantha-psp.zip");
        CHECK(port_fs_read_file(test_path("aglantha-psp.zip"), filebuf,
                                sizeof(filebuf), &len) == PF_OK);
        CHECK(len > 4 && filebuf[0] == 'P' && filebuf[1] == 'K');
    }

    /* HTTPS cannot be fetched; the check reports it instead of hanging. */
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/update-https.txt",
             g_fake_actual_port ? g_fake_actual_port : fake_port());
    pf_strlcpy(s.update_url, url, sizeof(s.update_url));
    nw_set_config(w, &s, 0);
    nw_request_update_check(w, ++req);
    memset(&ev, 0, sizeof(ev));
    CHECK(update_wait_event(w, &ev, 8000));
    CHECK_INT(ev.ok, 0);
    CHECK(strstr(ev.err, "HTTPS") != NULL);

    /* Malformed manifest. */
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/update-bad.txt",
             g_fake_actual_port ? g_fake_actual_port : fake_port());
    pf_strlcpy(s.update_url, url, sizeof(s.update_url));
    nw_set_config(w, &s, 0);
    nw_request_update_check(w, ++req);
    memset(&ev, 0, sizeof(ev));
    CHECK(update_wait_event(w, &ev, 8000));
    CHECK_INT(ev.ok, 0);
    CHECK(strstr(ev.err, "malformed") != NULL);

    /* A local update.txt next to the EBOOT works without update_url. */
    snprintf(local, sizeof(local),
             "version=1.4.1\n"
             "url=http://127.0.0.1:%d/aglantha/EBOOT.PBP\n"
             "size=%d\n"
             "notes=Local manifest.\n",
             g_fake_actual_port ? g_fake_actual_port : fake_port(),
             20);
    CHECK(port_fs_write_file_atomic(test_path("update.txt"), local,
                                    strlen(local)) == PF_OK);
    s.update_url[0] = 0;
    nw_set_config(w, &s, 0);
    nw_request_update_check(w, ++req);
    memset(&ev, 0, sizeof(ev));
    CHECK(update_wait_event(w, &ev, 8000));
    CHECK_INT(ev.ok, 1);
    CHECK_INT(ev.configured, 1);
    CHECK_INT(ev.newer, 1);
    CHECK_STR(ev.version, "1.4.1");
    port_fs_remove(test_path("update.txt"));

    /* A declared size that does not match must not leave a half file on the
     * card (a truncated Memory Stick write looks like a valid download). */
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/aglantha/EBOOT.PBP",
             g_fake_actual_port ? g_fake_actual_port : fake_port());
    {
        int dl_req = ++req;
        port_fs_remove(test_path("EBOOT.PBP.new"));
        nw_request_update_download(w, dl_req, url, 123456);
        memset(&de, 0, sizeof(de));
        CHECK(download_wait_event(w, &de, 10000));
        CHECK_INT(de.ok, 0);
        CHECK(!port_fs_exists(test_path("EBOOT.PBP.new")));
    }

    nw_stop(w);
    fake_stop();
}

static void test_update(void)
{
    test_update_versions();
    test_update_manifest();
    test_update_worker();
}
