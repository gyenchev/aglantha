/* SPDX-License-Identifier: GPL-3.0-or-later */
/* GitHub release parsing, PBP validation, the pending file and the staged
 * self-commit, plus the worker/UI flow against the fake server. */
#include "model/update.h"
#include "model/worker.h"
#include "model/zip.h"
#include "io/http.h"
#include "io/net.h"
#include "port/port.h"

static const char *const UPDATE_JSON =
    "["
    "{\"tag_name\":\"v1.6.0-rc1\",\"name\":\"RC\",\"draft\":false,"
    "\"prerelease\":true,\"published_at\":\"2026-01-05T06:00:00Z\","
    "\"body\":\"do not show\",\"assets\":[{\"name\":\"EBOOT.PBP\","
    "\"size\":10,\"browser_download_url\":\"http://h/e1\"}]},"
    "{\"tag_name\":\"v99.0.0\",\"name\":\"Aglantha 99.0.0\",\"draft\":false,"
    "\"prerelease\":false,\"published_at\":\"2026-01-02T06:00:00Z\","
    "\"body\":\"First line.\\n\\nSecond   line.\",\"assets\":["
    "{\"name\":\"aglantha-psp.zip\",\"size\":20,"
    "\"browser_download_url\":\"http://h/z.zip\"},"
    "{\"name\":\"EBOOT.PBP\",\"size\":12345,"
    "\"browser_download_url\":\"http://h/EBOOT.PBP\"}]},"
    "{\"tag_name\":\"v1.4.1\",\"name\":\"Aglantha 1.4.1\",\"draft\":false,"
    "\"prerelease\":false,\"published_at\":\"2025-12-20T06:00:00Z\","
    "\"body\":\"Fixes.\",\"assets\":[{\"name\":\"EBOOT.PBP\",\"size\":99,"
    "\"browser_download_url\":\"http://h/e2\"}]},"
    "{\"tag_name\":\"v1.3.0\",\"name\":\"Old\",\"draft\":false,"
    "\"prerelease\":false,\"published_at\":\"2025-11-28T06:00:00Z\","
    "\"body\":\"Older.\",\"assets\":[{\"name\":\"EBOOT.PBP\",\"size\":99,"
    "\"browser_download_url\":\"http://h/e3\"}]},"
    "{\"tag_name\":\"v1.2.0\",\"name\":\"Draft\",\"draft\":true,"
    "\"prerelease\":false,\"published_at\":\"2025-11-10T06:00:00Z\","
    "\"body\":\"draft\",\"assets\":[{\"name\":\"EBOOT.PBP\",\"size\":99,"
    "\"browser_download_url\":\"http://h/e4\"}]},"
    "{\"tag_name\":\"v1.1.0\",\"name\":\"No asset\",\"draft\":false,"
    "\"prerelease\":false,\"published_at\":\"2025-10-01T06:00:00Z\","
    "\"body\":\"no asset\",\"assets\":[]}"
    "]";

static void test_update_versions(void)
{
    CHECK_INT(pf_version_compare("9.9.9", "9.9.9"), 0);
    CHECK_INT(pf_version_compare("9.10.0", "9.9.12"), 1);
    CHECK_INT(pf_version_compare("9.100.0", "9.99.9"), 1);
    CHECK_INT(pf_version_compare("v9.9", "9.9.0"), 0);
    CHECK_INT(pf_version_compare("9.9.9-beta2", "9.9.9"), 0);
    CHECK_INT(pf_version_compare("9.9.9.1", "9.9.9"), 1);
    CHECK_INT(pf_version_compare(NULL, "0.0"), 0);
}

static void test_update_json(void)
{
    PfUpdateList list;
    memset(&list, 0, sizeof(list));
    CHECK_INT(pf_update_parse_releases(UPDATE_JSON, strlen(UPDATE_JSON), &list),
              PF_OK);
    CHECK_INT(list.count, 3);
    if (list.count < 3) return;
    CHECK_STR(list.releases[0].tag, "v99.0.0");
    CHECK_STR(list.releases[0].version, "99.0.0");
    CHECK_STR(list.releases[0].name, "Aglantha 99.0.0");
    CHECK_STR(list.releases[0].date, "2026-01-02");
    CHECK_STR(list.releases[0].notes, "First line.\n\nSecond line.");
    CHECK_STR(list.releases[0].url, "http://h/z.zip");
    CHECK_INT((long long)list.releases[0].size, 20);
    CHECK_INT(list.releases[0].package, 1);
    CHECK_STR(list.releases[1].tag, "v1.4.1");
    CHECK_STR(list.releases[2].tag, "v1.3.0");

    CHECK_INT(pf_update_parse_releases("{}", 2, &list), PF_E_PARSE);
    CHECK_INT(pf_update_parse_releases("not json", 8, &list), PF_E_PARSE);
}

static void test_update_validation(void)
{
    static const uint8_t pbp[] = { 0x00, 'P', 'B', 'P', 1, 2, 3, 4 };
    static const uint8_t bad[] = { 'P', 'B', 'P', 0x00 };

    CHECK(pf_pbp_magic_ok(pbp, sizeof(pbp)));
    CHECK(!pf_pbp_magic_ok(bad, sizeof(bad)));
    CHECK(!pf_pbp_magic_ok(pbp, 3));
    CHECK(!pf_pbp_magic_ok(NULL, 4));
    CHECK(pf_update_asset_ok(pbp, sizeof(pbp), 8, 8));
    CHECK(pf_update_asset_ok(pbp, sizeof(pbp), 8, 0));
    CHECK(!pf_update_asset_ok(pbp, sizeof(pbp), 8, 9));
    CHECK(!pf_update_asset_ok(bad, sizeof(bad), 4, 4));
}

static void test_update_pending(void)
{
    PfUpdatePending p, q;
    char text[PF_UPDATE_PENDING_MAX];
    memset(&p, 0, sizeof(p));
    pf_strlcpy(p.version, "99.0.0", sizeof(p.version));
    p.size = 12345;
    pf_strlcpy(p.target, "ms0:/PSP/GAME/AGLANTHA/EBOOT.PBP",
               sizeof(p.target));
    pf_strlcpy(p.staged, "ms0:/PSP/GAME/AGLANTHA/staging/EBOOT.PBP",
               sizeof(p.staged));
    pf_strlcpy(p.tmp, "ms0:/PSP/GAME/AGLANTHA/EBOOT.PBP.tmp",
               sizeof(p.tmp));
    pf_strlcpy(p.pkg, "ms0:/PSP/GAME/AGLANTHA/staging/pkg", sizeof(p.pkg));
    p.package = 1;

    CHECK_INT(pf_update_pending_format(&p, text, sizeof(text)), PF_OK);
    CHECK(strstr(text, "v1\n") == text);
    CHECK_INT(pf_update_pending_parse(text, strlen(text), &q), PF_OK);
    CHECK_STR(q.version, p.version);
    CHECK_INT((long long)q.size, 12345);
    CHECK_STR(q.target, p.target);
    CHECK_STR(q.staged, p.staged);
    CHECK_STR(q.tmp, p.tmp);
    CHECK_STR(q.pkg, p.pkg);
    CHECK_INT(q.package, 1);

    CHECK_INT(pf_update_pending_parse("v1\nversion=1.0\n",
                                      strlen("v1\nversion=1.0\n"), &q),
              PF_E_PARSE);
    CHECK_INT(pf_update_pending_parse("nope\nversion=1.0\nsize=1\n",
                                      strlen("nope\nversion=1.0\nsize=1\n"),
                                      &q),
              PF_E_PARSE);
}

static void update_write(const char *dir, const char *name, const void *data,
                         size_t len)
{
    char path[PF_UPDATE_PATH_MAX];
    pf_path_join(path, sizeof(path), dir, name);
    CHECK_INT(port_fs_write_file_atomic(path, data, len), PF_OK);
}

static void update_read(const char *dir, const char *name, char *out,
                        size_t cap)
{
    char path[PF_UPDATE_PATH_MAX];
    size_t len = 0;
    memset(out, 0, cap);
    pf_path_join(path, sizeof(path), dir, name);
    CHECK_INT(port_fs_read_file(path, out, cap - 1, &len), PF_OK);
    out[len] = 0;
}

static void update_commit_fixture(const char *dir, const char *version,
                                  unsigned long size, const void *tmp_data,
                                  size_t tmp_len, int with_pending)
{
    PfUpdatePending p;
    char text[PF_UPDATE_PENDING_MAX];
    char path[PF_UPDATE_PATH_MAX];

    port_fs_mkdir(dir);
    update_write(dir, "EBOOT.PBP", "OLD", 3);
    if (tmp_data)
        update_write(dir, "EBOOT.PBP.tmp", tmp_data, tmp_len);
    if (!with_pending) return;
    memset(&p, 0, sizeof(p));
    pf_strlcpy(p.version, version, sizeof(p.version));
    p.size = size;
    snprintf(p.target, sizeof(p.target), "%s/EBOOT.PBP", dir);
    snprintf(p.staged, sizeof(p.staged), "%s/staging/EBOOT.PBP", dir);
    snprintf(p.tmp, sizeof(p.tmp), "%s/EBOOT.PBP.tmp", dir);
    CHECK_INT(pf_update_pending_format(&p, text, sizeof(text)), PF_OK);
    pf_path_join(path, sizeof(path), dir, "update.pending");
    CHECK_INT(port_fs_write_file_atomic(path, text, strlen(text)), PF_OK);
}

static void test_update_commit(void)
{
    static const uint8_t newpbp[] = { 0x00, 'P', 'B', 'P', 'N', 'E', 'W', 9 };
    char dir[PF_UPDATE_PATH_MAX], cmd[400];
    char version[PF_UPDATE_VERSION_MAX], detail[200];
    char buf[32];
    int r;

    snprintf(dir, sizeof(dir), "%s/update-commit", g_test_data_dir);
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    CHECK_INT(system(cmd), 0);

    /* Success: target -> .bak, tmp -> target, .bak kept, staging kept for
     * the running staged build. */
    update_commit_fixture(dir, PF_VERSION, sizeof(newpbp), newpbp,
                          sizeof(newpbp), 1);
    r = pf_update_commit(dir, version, sizeof(version), detail,
                         sizeof(detail));
    CHECK_INT(r, PF_UPDATE_COMMITTED);
    CHECK_STR(version, PF_VERSION);
    update_read(dir, "EBOOT.PBP", buf, sizeof(buf));
    CHECK_INT(buf[0], 0);
    CHECK(memcmp(buf, newpbp, sizeof(newpbp)) == 0);
    update_read(dir, "EBOOT.PBP.bak", buf, sizeof(buf));
    CHECK_STR(buf, "OLD");
    {
        char path[PF_UPDATE_PATH_MAX];
        pf_path_join(path, sizeof(path), dir, "update.pending");
        CHECK(!port_fs_exists(path));
        pf_path_join(path, sizeof(path), dir, "EBOOT.PBP.tmp");
        CHECK(!port_fs_exists(path));
    }
    /* The next boot has no pending file and removes stale staging and tmp. */
    {
        char path[PF_UPDATE_PATH_MAX];
        pf_path_join(path, sizeof(path), dir, "staging");
        port_fs_mkdir(path);
        update_write(path, "EBOOT.PBP", "STALE", 5);
        update_write(dir, "EBOOT.PBP.tmp", "STALE", 5);
    }
    r = pf_update_commit(dir, version, sizeof(version), detail,
                         sizeof(detail));
    CHECK_INT(r, PF_UPDATE_NOTHING);
    {
        char path[PF_UPDATE_PATH_MAX];
        pf_path_join(path, sizeof(path), dir, "EBOOT.PBP.tmp");
        CHECK(!port_fs_exists(path));
        pf_path_join(path, sizeof(path), dir, "staging");
        CHECK(!port_fs_exists(path));
    }

    /* Missing tmp: nothing is replaced. */
    snprintf(dir, sizeof(dir), "%s/update-commit-missing", g_test_data_dir);
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    CHECK_INT(system(cmd), 0);
    update_commit_fixture(dir, PF_VERSION, sizeof(newpbp), NULL, 0, 1);
    r = pf_update_commit(dir, version, sizeof(version), detail,
                         sizeof(detail));
    CHECK(r < 0);
    update_read(dir, "EBOOT.PBP", buf, sizeof(buf));
    CHECK_STR(buf, "OLD");

    /* Wrong size: nothing is replaced. */
    snprintf(dir, sizeof(dir), "%s/update-commit-size", g_test_data_dir);
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    CHECK_INT(system(cmd), 0);
    update_commit_fixture(dir, PF_VERSION, sizeof(newpbp) + 1, newpbp,
                          sizeof(newpbp), 1);
    r = pf_update_commit(dir, version, sizeof(version), detail,
                         sizeof(detail));
    CHECK(r < 0);
    update_read(dir, "EBOOT.PBP", buf, sizeof(buf));
    CHECK_STR(buf, "OLD");

    /* Stale version (the old build booted after a failed launch): the pending
     * file and staging are removed and the old EBOOT stays. */
    snprintf(dir, sizeof(dir), "%s/update-commit-stale", g_test_data_dir);
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    CHECK_INT(system(cmd), 0);
    update_commit_fixture(dir, "0.0.1", sizeof(newpbp), newpbp,
                          sizeof(newpbp), 1);
    r = pf_update_commit(dir, version, sizeof(version), detail,
                         sizeof(detail));
    CHECK_INT(r, PF_UPDATE_NOTHING);
    update_read(dir, "EBOOT.PBP", buf, sizeof(buf));
    CHECK_STR(buf, "OLD");
    {
        char path[PF_UPDATE_PATH_MAX];
        pf_path_join(path, sizeof(path), dir, "update.pending");
        CHECK(!port_fs_exists(path));
        pf_path_join(path, sizeof(path), dir, "EBOOT.PBP.tmp");
        CHECK(!port_fs_exists(path));
    }

    /* Package: fonts are applied before the EBOOT swap, while settings and
     * the packaged EBOOT itself are never copied over user/app files. */
    snprintf(dir, sizeof(dir), "%s/update-commit-pkg", g_test_data_dir);
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    CHECK_INT(system(cmd), 0);
    {
        PfUpdatePending pk;
        char pkg[PF_UPDATE_PATH_MAX], fonts[PF_UPDATE_PATH_MAX];
        char staging[PF_UPDATE_PATH_MAX];
        char path[PF_UPDATE_PATH_MAX];
        char pending_text[PF_UPDATE_PENDING_MAX];
        char font_buf[16];
        uint32_t staged_size = 0;

        port_fs_mkdir(dir);
        update_write(dir, "EBOOT.PBP", "OLD", 3);
        update_write(dir, "settings.txt", "USER", 4);
        pf_path_join(staging, sizeof(staging), dir, "staging");
        pf_path_join(pkg, sizeof(pkg), staging, "pkg");
        pf_path_join(fonts, sizeof(fonts), pkg, "fonts");
        CHECK_INT(port_fs_mkdir(staging), 0);
        CHECK_INT(port_fs_mkdir(pkg), 0);
        CHECK_INT(port_fs_mkdir(fonts), 0);
        update_write(pkg, "EBOOT.PBP", newpbp, sizeof(newpbp));
        update_write(pkg, "settings.txt", "EVIL", 4);
        update_write(fonts, "Test.ttf", "FONT", 4);
        update_write(dir, "EBOOT.PBP.tmp", newpbp, sizeof(newpbp));

        memset(&pk, 0, sizeof(pk));
        pf_strlcpy(pk.version, PF_VERSION, sizeof(pk.version));
        pk.size = sizeof(newpbp);
        pk.package = 1;
        pf_strlcpy(pk.pkg, pkg, sizeof(pk.pkg));
        snprintf(pk.target, sizeof(pk.target), "%s/EBOOT.PBP", dir);
        snprintf(pk.staged, sizeof(pk.staged), "%s/EBOOT.PBP", pkg);
        snprintf(pk.tmp, sizeof(pk.tmp), "%s/EBOOT.PBP.tmp", dir);
        CHECK_INT(pf_update_pending_format(&pk, pending_text,
                                           sizeof(pending_text)), PF_OK);
        pf_path_join(path, sizeof(path), dir, "update.pending");
        CHECK_INT(port_fs_write_file_atomic(path, pending_text,
                                            strlen(pending_text)), PF_OK);

        CHECK_INT(pf_update_apply_files(dir, detail, sizeof(detail)), PF_OK);
        pf_path_join(path, sizeof(path), fonts, "Test.ttf");
        memset(font_buf, 0, sizeof(font_buf));
        CHECK_INT(port_fs_read_file(path, font_buf, sizeof(font_buf) - 1,
                                    NULL), PF_OK);
        CHECK_STR(font_buf, "FONT");
        update_read(dir, "settings.txt", font_buf, sizeof(font_buf));
        CHECK_STR(font_buf, "USER");

        CHECK_INT(port_fs_stat(pk.staged, &staged_size, NULL), PF_OK);
        CHECK_INT((long long)staged_size, (long long)sizeof(newpbp));
        r = pf_update_commit_eboot(dir, version, sizeof(version), detail,
                                   sizeof(detail));
        CHECK_INT(r, PF_UPDATE_COMMITTED);
        update_read(dir, "EBOOT.PBP", font_buf, sizeof(font_buf));
        CHECK(memcmp(font_buf, newpbp, sizeof(newpbp)) == 0);
        update_read(dir, "settings.txt", font_buf, sizeof(font_buf));
        CHECK_STR(font_buf, "USER");
        pf_update_clean_staging(dir);
    }
}

static void update_zip_progress_cb(void *ud, unsigned long done,
                                   unsigned long total)
{
    int *calls = (int *)ud;
    if (calls) (*calls)++;
    CHECK(done <= total);
}

static int update_wait_list(NetWorker *w, NwUpdateListEvent *ev, int timeout_ms)
{
    int waited = 0;
    while (waited < timeout_ms) {
        if (nw_take_update_list(w, ev)) return 1;
        port_sleep_ms(20);
        waited += 20;
    }
    return nw_take_update_list(w, ev);
}

static int update_wait_download(NetWorker *w, NwUpdateDownloadEvent *ev,
                                int timeout_ms)
{
    int waited = 0;
    while (waited < timeout_ms) {
        if (nw_take_update(w, ev)) return 1;
        port_sleep_ms(20);
        waited += 20;
    }
    return nw_take_update(w, ev);
}

static void test_update_worker(void)
{
    static Settings s;
    static uint16_t posters[NW_POSTER_SLOTS * NW_POSTER_W * NW_POSTER_TEX_H];
    static uint16_t backdrop[NW_BACKDROP_TEX_W * NW_BACKDROP_H];
    NetWorker *w;
    NwUpdateListEvent le;
    NwUpdateDownloadEvent de;
    char api[300], dir[PF_UPDATE_PATH_MAX], path[PF_UPDATE_PATH_MAX];
    char pending_text[PF_UPDATE_PENDING_MAX];
    PfUpdatePending pending;
    uint8_t head[4];
    size_t len = 0;
    int req = 7000;
    int port = fake_port() + 6;

    if (fake_start(port, "normal") != 0) { CHECK(0); return; }
    settings_defaults(&s);
    fake_conn(&s.conn, port);
    pf_strlcpy(s.device_id, "update-worker", sizeof(s.device_id));
    s.cache_mb = 2;
    snprintf(api, sizeof(api), "http://127.0.0.1:%d/api/github/releases", port);
    setenv(PF_UPDATE_API_ENV, api, 1);
    /* The worker writes under port_data_dir(), which the harness pinned to
     * g_test_data_dir during port_init(). */
    pf_strlcpy(dir, g_test_data_dir, sizeof(dir));
    pf_update_clean_staging(dir);

    w = nw_start(&s, posters, backdrop);
    CHECK(w != NULL);
    if (!w) { fake_stop(); return; }

    nw_request_update_list(w, ++req);
    memset(&le, 0, sizeof(le));
    CHECK(update_wait_list(w, &le, 10000));
    CHECK_INT(le.req, req);
    CHECK_INT(le.ok, 1);
    CHECK_INT(le.list.count, 4);
    if (le.list.count > 0) {
        CHECK_STR(le.list.releases[0].tag, "v99.0.0");
        CHECK_STR(le.list.releases[0].version, "99.0.0");
        CHECK_STR(le.list.releases[0].date, "2026-01-02");
        CHECK(strstr(le.list.releases[0].notes, "software update") != NULL);
        CHECK(strchr(le.list.releases[0].notes, '\n') != NULL);
        CHECK(strstr(le.list.releases[0].notes, "\n\n") != NULL);
        CHECK(le.list.releases[0].size > 1000);
        CHECK(strstr(le.list.releases[0].url, "/aglantha/aglantha-psp.zip") != NULL);
        CHECK_INT(le.list.releases[0].package, 1);
    }

    /* GitHub's rate-limit text reaches the UI instead of a bare 403. */
    snprintf(api, sizeof(api), "http://127.0.0.1:%d/api/github/rate-limited",
             port);
    setenv(PF_UPDATE_API_ENV, api, 1);
    nw_request_update_list(w, ++req);
    memset(&le, 0, sizeof(le));
    CHECK(update_wait_list(w, &le, 10000));
    CHECK_INT(le.ok, 0);
    CHECK(strstr(le.err, "rate limit") != NULL);

    /* Download stages the canonical file, its tmp twin and update.pending. */
    setenv(PF_UPDATE_API_ENV, api, 1);
    snprintf(api, sizeof(api), "http://127.0.0.1:%d/api/github/releases", port);
    setenv(PF_UPDATE_API_ENV, api, 1);
    nw_request_update_list(w, ++req);
    memset(&le, 0, sizeof(le));
    CHECK(update_wait_list(w, &le, 10000));
    if (le.list.count > 0) {
        nw_request_update_download(w, ++req, le.list.releases[0].url,
                                   le.list.releases[0].size,
                                   le.list.releases[0].version,
                                   le.list.releases[0].package);
        memset(&de, 0, sizeof(de));
        CHECK(update_wait_download(w, &de, 20000));
        CHECK_INT(de.req, req);
        CHECK_INT(de.ok, 1);
        CHECK_INT((long long)de.bytes, (long long)le.list.releases[0].size);
        CHECK_STR(de.version, "99.0.0");
        CHECK(strstr(de.staged, "staging/pkg/EBOOT.PBP") != NULL);
        CHECK(port_fs_exists(de.staged));

        /* The current zip is rooted at the game folder: fonts/ sits beside
         * EBOOT.PBP in the package and is applied before the swap. */
        pf_path_join(path, sizeof(path), dir, "staging/pkg/fonts/Test.ttf");
        CHECK(port_fs_exists(path));

        pf_path_join(path, sizeof(path), dir, "EBOOT.PBP.tmp");
        CHECK(port_fs_exists(path));
        CHECK_INT(port_fs_read_file(de.staged, head, sizeof(head), &len),
                  PF_OK);
        CHECK(pf_pbp_magic_ok(head, len));

        pf_path_join(path, sizeof(path), dir, "update.pending");
        memset(pending_text, 0, sizeof(pending_text));
        CHECK_INT(port_fs_read_file(path, pending_text,
                                    sizeof(pending_text) - 1, &len),
                  PF_OK);
        CHECK_INT(pf_update_pending_parse(pending_text, len, &pending), PF_OK);
        CHECK_STR(pending.version, "99.0.0");
        CHECK_INT(pending.package, 1);
        CHECK(strstr(pending.pkg, "staging/pkg") != NULL);
        CHECK(strstr(pending.staged, "staging/pkg/EBOOT.PBP") != NULL);
        {
            uint32_t staged_size = 0;
            CHECK_INT(port_fs_stat(de.staged, &staged_size, NULL), PF_OK);
            CHECK_INT((long long)pending.size, (long long)staged_size);
        }
    }

    /* Older releases still carry the PSP/GAME/AGLANTHA/ prefix; the same
     * extractor must stage them too, or an old install cannot update. */
    if (le.list.count > 1 &&
        strstr(le.list.releases[1].url, "legacy-psp.zip") != NULL) {
        nw_request_update_download(w, ++req, le.list.releases[1].url,
                                   le.list.releases[1].size,
                                   le.list.releases[1].version,
                                   le.list.releases[1].package);
        memset(&de, 0, sizeof(de));
        CHECK(update_wait_download(w, &de, 20000));
        CHECK_INT(de.ok, 1);
        CHECK(strstr(de.staged, "staging/pkg/EBOOT.PBP") != NULL);
        CHECK(port_fs_exists(de.staged));
        pf_path_join(path, sizeof(path), dir, "staging/pkg/fonts/Test.ttf");
        CHECK(port_fs_exists(path));
    }

    /* Empty ZIP still reports completion through the extractor callback. */
    {
        static const uint8_t empty_zip[22] = {
            0x50, 0x4b, 0x05, 0x06, 0, 0, 0, 0, 0, 0, 0, 0,
            0, 0, 0, 0, 0, 0, 0, 0, 0, 0
        };
        char zpath[PF_UPDATE_PATH_MAX], outdir[PF_UPDATE_PATH_MAX];
        char zerr[160] = "";
        int calls = 0;
        update_write(dir, "empty.zip", empty_zip, sizeof(empty_zip));
        pf_path_join(zpath, sizeof(zpath), dir, "empty.zip");
        pf_path_join(outdir, sizeof(outdir), dir, "empty-out");
        port_fs_mkdir(outdir);
        CHECK_INT(pf_zip_extract(zpath, outdir, "", update_zip_progress_cb,
                                 &calls, zerr, sizeof(zerr)), PF_OK);
        CHECK(calls >= 1);
    }

    /* GitHub is public: an enabled VPN must not block or tunnel the check. */
    s.vpn_enabled = 1;
    pf_strlcpy(s.vpn_config_path, "/nonexistent/wg-test.conf",
               sizeof(s.vpn_config_path));
    nw_set_config(w, &s, 0);
    port_sleep_ms(50);
    pf_net_use_vpn(1);  /* as if another lane had already opened the tunnel */
    nw_request_update_list(w, ++req);
    memset(&le, 0, sizeof(le));
    CHECK(update_wait_list(w, &le, 10000));
    CHECK_INT(le.ok, 1);
    pf_net_use_vpn(0);

    nw_stop(w);
    fake_stop();
    unsetenv(PF_UPDATE_API_ENV);
    pf_update_clean_staging(dir);
}

static int pred_update_loaded(App *a)
{
    return a->update_state == LOADED || a->update_state == ERROR;
}

static int pred_update_done(App *a)
{
    return a->update_dl_state == 3;
}

static void test_update_ui(void)
{
    static App app;
    int port = fake_port() + 7;
    char host[64], api[300];

    if (fake_start(port, "normal") != 0) { CHECK(0); return; }
    system("rm -rf build/test-update-ui");
    snprintf(host, sizeof(host), "http://127.0.0.1:%d", port);
    snprintf(api, sizeof(api), "http://127.0.0.1:%d/api/github/releases", port);
    setenv("JELLYFIN_HOST", host, 1);
    setenv("JELLYFIN_USER", "admin", 1);
    setenv("JELLYFIN_PASSWORD", "secret", 1);
    setenv(PF_UPDATE_API_ENV, api, 1);
    unsetenv("AGLANTHA_NO_AUTOCONN");
    unsetenv("AGLANTHA_OSK_TEXT");

    CHECK_INT(port_gfx_init(), PF_OK);
    CHECK_INT(app_init(&app, "build/test-update-ui"), PF_OK);
    CHECK(app_wait(&app, pred_home_loaded, 12000));

    app_tap(&app, PFK_SELECT);
    CHECK_INT(app_page(&app)->id, PAGE_SETTINGS);
    app_tap(&app, PFK_R);
    app_tap(&app, PFK_R);
    app_tap(&app, PFK_R);
    app_tap(&app, PFK_R);
    CHECK_INT(app.settings_tab, 4);
    {
        int i;
        for (i = 0; i < 10; i++) app_tap(&app, PFK_DOWN);
    }
    CHECK_INT(app_page(&app)->detail_focus, 10);
    app_tap(&app, PFK_CROSS);
    CHECK_INT(app_page(&app)->id, PAGE_UPDATE);
    CHECK(app_wait(&app, pred_update_loaded, 12000));
    CHECK_INT(app.update_state, LOADED);
    CHECK_INT(app.update_list.count, 4);
    CHECK(strstr(app.update_list.releases[0].notes, "\n\n") != NULL);

    /* L + R opens the selected release notes fullscreen. */
    app_tap(&app, PFK_L);
    app_tap(&app, PFK_R);
    CHECK_INT(app_page(&app)->id, PAGE_UPDATE_NOTES);
    CHECK_INT(app_page(&app)->detail_focus, 0);
    app_tap(&app, PFK_DOWN);
    CHECK_INT(app_page(&app)->desc_scroll, 0);  /* notes fit; clamped */
    app_tap(&app, PFK_CIRCLE);
    CHECK_INT(app_page(&app)->id, PAGE_UPDATE);

    app_tap(&app, PFK_CROSS);
    CHECK_INT(app.confirm_active, 1);
    CHECK(strstr(app.confirm_msg, "Install v99.0.0") != NULL);
    app_tap(&app, PFK_CROSS);
    {
        int waited = 0, ready = 0;
        while (waited < 20000) {
            app_pump(&app, 1);
            if (app.update_dl_state == 2) { ready = 1; break; }
            if (app.update_dl_state == 3) break;
            port_sleep_ms(10);
            waited += 10;
        }
        CHECK_INT(ready, 1);
        CHECK_INT(app.update_launch_pending, 1);
        CHECK((int32_t)(app.update_launch_at - port_now_ms()) > 1500);
    }
    CHECK(app_wait(&app, pred_update_done, 20000));
    /* The host has no CFW loader, so the launch returns and the page keeps a
     * clear manual-fallback message.  The staged file is still on disk. */
    CHECK_INT(app.update_dl_state, 3);
    CHECK(strstr(app.update_err, "Automatic install") != NULL);
    CHECK(app.update_staged[0] != 0);
    CHECK(strstr(app.update_staged, "staging/pkg/EBOOT.PBP") != NULL);
    CHECK(port_fs_exists(app.update_staged));

    app_shutdown(&app);
    unsetenv("JELLYFIN_HOST");
    unsetenv("JELLYFIN_USER");
    unsetenv("JELLYFIN_PASSWORD");
    unsetenv(PF_UPDATE_API_ENV);
    fake_stop();
    pf_update_clean_staging(g_test_data_dir);
}

static void test_update(void)
{
    test_update_versions();
    test_update_json();
    test_update_validation();
    test_update_pending();
    test_update_commit();
    test_update_worker();
    test_update_ui();
}
