/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Sealed credential store tests. Included by test_main.c. */

#include "base/secret.h"

static int read_all(const char *path, char *buf, size_t cap)
{
    size_t len = 0;
    if (port_fs_read_file(path, buf, cap - 1, &len) != PF_OK) return 0;
    buf[len] = 0;
    return 1;
}

static void test_secret(void)
{
    PfSecrets s, t;
    Settings cfg, back;
    char path[200];
    char secpath[220];
    char text[4096];
    char blob[1024];
    size_t len = 0;
    int fd;

    pf_strlcpy(path, "build/test-data/secret/settings.txt", sizeof(path));
    port_fs_mkdir("build/test-data/secret");
    pf_secret_path(path, secpath, sizeof(secpath));
    CHECK_STR(secpath, "build/test-data/secret/settings.txt.secrets");
    setenv("AGLANTHA_HW_ID", "unit-console-1", 1);
    port_fs_remove(secpath);

    memset(&s, 0, sizeof(s));
    CHECK_INT(pf_secret_load(secpath, &s), PF_E_NOTFOUND);
    CHECK_STR(s.password, "");

    pf_strlcpy(s.password, "hunter2", sizeof(s.password));
    pf_strlcpy(s.token, "token-abc", sizeof(s.token));
    CHECK_INT(pf_secret_save(secpath, &s), PF_OK);
    CHECK_INT(pf_secret_load(secpath, &t), PF_OK);
    CHECK_STR(t.password, "hunter2");
    CHECK_STR(t.token, "token-abc");

    /* The file is binary, sealed and has no plain-text copy of the values. */
    CHECK(read_all(secpath, blob, sizeof(blob)));
    CHECK(strstr(blob, "hunter2") == NULL);
    CHECK(strstr(blob, "token-abc") == NULL);

    /* A flipped byte fails authentication instead of decrypting to garbage. */
    fd = port_fs_open(secpath, PORT_OPEN_READ, 0);
    len = (size_t)port_fs_read(fd, blob, (int)sizeof(blob));
    port_fs_close(fd);
    CHECK(len > 60);
    blob[len - 4] ^= 0x40;
    CHECK_INT(port_fs_write_file_atomic(secpath, blob, len), 0);
    CHECK_INT(pf_secret_load(secpath, &t), PF_E_AUTH);
    CHECK_STR(t.password, "");

    /* Another console cannot open it. */
    CHECK_INT(pf_secret_save(secpath, &s), PF_OK);
    setenv("AGLANTHA_HW_ID", "unit-console-2", 1);
    CHECK_INT(pf_secret_load(secpath, &t), PF_E_AUTH);
    setenv("AGLANTHA_HW_ID", "unit-console-1", 1);
    CHECK_INT(pf_secret_load(secpath, &t), PF_OK);
    CHECK_STR(t.password, "hunter2");

    /* Empty credentials remove the file. */
    memset(&s, 0, sizeof(s));
    CHECK_INT(pf_secret_save(secpath, &s), PF_OK);
    CHECK_INT(port_fs_exists(secpath), 0);

    /* settings.txt round-trips through the sealed file and stays clean. */
    settings_defaults(&cfg);
    pf_strlcpy(cfg.conn.host, "10.0.0.9", sizeof(cfg.conn.host));
    pf_strlcpy(cfg.conn.user, "alice", sizeof(cfg.conn.user));
    pf_strlcpy(cfg.conn.password, "s3cret-pw", sizeof(cfg.conn.password));
    pf_strlcpy(cfg.token, "tok-123", sizeof(cfg.token));
    cfg.remember_password = 1;
    CHECK_INT(settings_save(&cfg, path), PF_OK);
    CHECK(read_all(path, text, sizeof(text)));
    CHECK(strstr(text, "s3cret-pw") == NULL);
    CHECK(strstr(text, "tok-123") == NULL);
    CHECK(strstr(text, "\npassword=") == NULL);
    CHECK(strstr(text, "\ntoken=") == NULL);
    CHECK(port_fs_exists(secpath));
    settings_defaults(&back);
    CHECK_INT(settings_load(&back, path), PF_OK);
    CHECK_STR(back.conn.password, "s3cret-pw");
    CHECK_STR(back.token, "tok-123");

    /* A settings.txt from an older build migrates on load. */
    port_fs_remove(secpath);
    pf_strlcpy(text, "host=10.0.0.9\nuser=alice\npassword=old-pw\ntoken=old-tok\n"
                     "remember_password=1\n", sizeof(text));
    CHECK_INT(port_fs_write_file_atomic(path, text, strlen(text)), 0);
    settings_defaults(&back);
    CHECK_INT(settings_load(&back, path), PF_OK);
    CHECK_STR(back.conn.password, "old-pw");
    CHECK_STR(back.token, "old-tok");
    CHECK(port_fs_exists(secpath));
    CHECK(read_all(path, text, sizeof(text)));
    CHECK(strstr(text, "old-pw") == NULL);
    CHECK(strstr(text, "old-tok") == NULL);
    CHECK_INT(pf_secret_load(secpath, &t), PF_OK);
    CHECK_STR(t.password, "old-pw");
    CHECK_STR(t.token, "old-tok");

    /* A failed decrypt clears the session but must not delete the file when
     * some unrelated setting is saved afterwards. */
    pf_strlcpy(cfg.conn.password, "pw-two", sizeof(cfg.conn.password));
    pf_strlcpy(cfg.token, "tok-two", sizeof(cfg.token));
    CHECK_INT(settings_save(&cfg, path), PF_OK);
    fd = port_fs_open(secpath, PORT_OPEN_READ, 0);
    len = (size_t)port_fs_read(fd, blob, (int)sizeof(blob));
    port_fs_close(fd);
    CHECK(len > 60);
    blob[len - 2] ^= 0x11;
    CHECK_INT(port_fs_write_file_atomic(secpath, blob, len), 0);
    settings_defaults(&back);
    CHECK_INT(settings_load(&back, path), PF_OK);
    CHECK_STR(back.conn.password, "");
    CHECK_STR(back.token, "");
    CHECK_INT(back.secrets_locked, 1);
    back.theme = PF_THEME_MIDNIGHT;
    CHECK_INT(settings_save(&back, path), PF_OK);
    {
        char after[1024];
        size_t alen = 0;
        CHECK_INT(port_fs_read_file(secpath, after, sizeof(after), &alen), PF_OK);
        CHECK_INT(alen, len);
        CHECK_INT(memcmp(after, blob, len), 0);
    }

    port_fs_remove(secpath);
    port_fs_remove(path);
}
