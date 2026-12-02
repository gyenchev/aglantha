/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "model/update.h"

#include "base/json.h"
#include "base/kv.h"
#include "base/str.h"
#include "port/port.h"

#include <stdlib.h>

/* One numeric version component.  Digits are capped so a malicious release
 * tag cannot overflow the accumulator; anything after the digits is skipped
 * up to the next dot, which also drops suffixes such as "-beta". */
static int version_part(const char **cursor)
{
    const char *s = *cursor;
    long v = 0;
    int digits = 0;

    while (*s == ' ' || *s == '\t') s++;
    while (*s >= '0' && *s <= '9') {
        if (v < 100000000L) v = v * 10 + (long)(*s - '0');
        s++;
        digits++;
    }
    while (*s && *s != '.') s++;
    if (*s == '.') s++;
    *cursor = s;
    return digits ? (int)v : 0;
}

int pf_version_compare(const char *a, const char *b)
{
    int i;
    if (!a) a = "";
    if (!b) b = "";
    /* Tolerate a leading "v"/"V" and surrounding space. */
    while (*a == ' ' || *a == '\t' || *a == 'v' || *a == 'V') a++;
    while (*b == ' ' || *b == '\t' || *b == 'v' || *b == 'V') b++;
    for (i = 0; i < 8; i++) {
        int pa = version_part(&a);
        int pb = version_part(&b);
        if (pa != pb) return pa < pb ? -1 : 1;
        if (!*a && !*b && i >= 3) break;
    }
    return 0;
}

const char *pf_update_api_url(void)
{
#ifdef PF_HOST_BUILD
    const char *override = getenv(PF_UPDATE_API_ENV);
    if (override && *override) return override;
#endif
    return PF_UPDATE_API_URL;
}

static void copy_tag_version(const char *tag, char *version, size_t cap)
{
    const char *v = tag;
    if (!v) v = "";
    if (*v == 'v' || *v == 'V') v++;
    pf_strlcpy(version, v, cap);
}

/* The GitHub body is multi-line.  The text renderer wraps a paragraph, so the
 * stored notes keep one line and collapse runs of whitespace. */
static void flatten_notes(const char *body, char *out, size_t cap)
{
    size_t n = 0;
    int pending_space = 0;
    const char *s = body;

    if (!out || cap == 0) return;
    out[0] = 0;
    if (!body) return;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    for (; *s && n + 1 < cap; s++) {
        char c = *s;
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            pending_space = n > 0;
            continue;
        }
        if (pending_space && n + 2 < cap) out[n++] = ' ';
        pending_space = 0;
        out[n++] = c;
    }
    out[n] = 0;
}

static int find_eboot_asset(const PfJson *assets, char *url, size_t urlcap,
                            unsigned long *size)
{
    int i, count = pf_json_count(assets);
    for (i = 0; i < count; i++) {
        PfJson *a = pf_json_at(assets, i);
        const char *name = pf_json_str(pf_json_get(a, "name"), "");
        if (strcmp(name, "EBOOT.PBP") != 0) continue;
        pf_strlcpy(url, pf_json_str(pf_json_get(a, "browser_download_url"), ""),
                   urlcap);
        *size = (unsigned long)pf_json_int(pf_json_get(a, "size"), 0);
        return url[0] != 0 && *size > 0;
    }
    return 0;
}

PfResult pf_update_parse_releases(const char *json, size_t len,
                                  PfUpdateList *out)
{
    static PfArena arena;
    static uint8_t arena_mem[128 * 1024];
    PfJson *root = NULL;
    int i, count;
    PfResult r;

    if (!json || !out) return PF_E_ARG;
    memset(out, 0, sizeof(*out));
    pf_arena_init(&arena, arena_mem, sizeof(arena_mem));
    r = pf_json_parse(json, len, &arena, &root);
    if (r != PF_OK) return r;
    if (!root || root->type != PF_JSON_ARRAY) return PF_E_PARSE;

    count = pf_json_count(root);
    for (i = 0; i < count && out->count < PF_UPDATE_MAX_RELEASES; i++) {
        PfJson *rel = pf_json_at(root, i);
        PfUpdateRelease *dst;
        const char *tag, *published;
        unsigned long size = 0;
        char url[PF_UPDATE_URL_MAX];

        if (!rel || rel->type != PF_JSON_OBJECT) continue;
        if (pf_json_bool(pf_json_get(rel, "draft"), 0)) continue;
        if (pf_json_bool(pf_json_get(rel, "prerelease"), 0)) continue;
        tag = pf_json_str(pf_json_get(rel, "tag_name"), "");
        if (!tag[0]) continue;
        url[0] = 0;
        if (!find_eboot_asset(pf_json_get(rel, "assets"), url, sizeof(url),
                              &size))
            continue;

        dst = &out->releases[out->count];
        memset(dst, 0, sizeof(*dst));
        pf_strlcpy(dst->tag, tag, sizeof(dst->tag));
        copy_tag_version(tag, dst->version, sizeof(dst->version));
        pf_strlcpy(dst->name, pf_json_str(pf_json_get(rel, "name"), ""),
                   sizeof(dst->name));
        published = pf_json_str(pf_json_get(rel, "published_at"), "");
        if (strlen(published) >= 10) {
            memcpy(dst->date, published, 10);
            dst->date[10] = 0;
        }
        flatten_notes(pf_json_str(pf_json_get(rel, "body"), ""), dst->notes,
                      sizeof(dst->notes));
        pf_strlcpy(dst->url, url, sizeof(dst->url));
        dst->size = size;
        out->count++;
    }
    return PF_OK;
}

int pf_pbp_magic_ok(const uint8_t *data, size_t len)
{
    return data && len >= 4 && data[0] == 0x00 && data[1] == 'P' &&
           data[2] == 'B' && data[3] == 'P';
}

int pf_update_asset_ok(const uint8_t *head, size_t head_len,
                       unsigned long actual, unsigned long expected)
{
    if (!pf_pbp_magic_ok(head, head_len)) return 0;
    if (expected > 0 && actual != expected) return 0;
    return actual > 4;
}

PfResult pf_update_pending_format(const PfUpdatePending *p, char *out,
                                  size_t cap)
{
    int n;
    if (!p || !out || cap == 0) return PF_E_ARG;
    n = snprintf(out, cap,
                 "v1\n"
                 "version=%s\n"
                 "size=%lu\n"
                 "target=%s\n"
                 "staged=%s\n"
                 "tmp=%s\n",
                 p->version, p->size, p->target, p->staged, p->tmp);
    if (n < 0 || (size_t)n >= cap) {
        out[0] = 0;
        return PF_E_MEM;
    }
    return PF_OK;
}

PfResult pf_update_pending_parse(const char *text, size_t len,
                                 PfUpdatePending *out)
{
    PfKvCursor cursor;
    char copy[PF_UPDATE_PENDING_MAX];
    char key[64];
    char value[PF_UPDATE_PATH_MAX];
    int have_header = 0;
    size_t n;

    if (!text || !out) return PF_E_ARG;
    memset(out, 0, sizeof(*out));
    /* Honour the body length even when the buffer has no NUL. */
    n = len < sizeof(copy) - 1 ? len : sizeof(copy) - 1;
    memcpy(copy, text, n);
    copy[n] = 0;
    cursor.p = copy;
    while (pf_kv_next(&cursor, key, sizeof(key), value, sizeof(value))) {
        if (!have_header) {
            /* The first line is the bare format version. */
            if (strcmp(key, "v1") != 0) return PF_E_PARSE;
            have_header = 1;
            continue;
        }
        if (!strcmp(key, "version"))
            pf_strlcpy(out->version, value, sizeof(out->version));
        else if (!strcmp(key, "size"))
            out->size = (unsigned long)pf_parse_ll(value, 0);
        else if (!strcmp(key, "target"))
            pf_strlcpy(out->target, value, sizeof(out->target));
        else if (!strcmp(key, "staged"))
            pf_strlcpy(out->staged, value, sizeof(out->staged));
        else if (!strcmp(key, "tmp"))
            pf_strlcpy(out->tmp, value, sizeof(out->tmp));
        /* Unknown keys are ignored for forward compatibility. */
    }
    if (!have_header || !out->version[0] || out->size == 0) return PF_E_PARSE;
    return PF_OK;
}

/* ------------------------------------------------------------ file paths */
static int update_path(char *dst, size_t cap, const char *dir,
                       const char *name)
{
    if (!dst || cap == 0) return 0;
    if (pf_path_join(dst, cap, dir, name) >= cap) {
        dst[0] = 0;
        return 0;
    }
    return 1;
}

static void remove_staging_dir(const char *data_dir)
{
    char dir[PF_UPDATE_PATH_MAX], file[PF_UPDATE_PATH_MAX];
    if (!update_path(dir, sizeof(dir), data_dir, "staging")) return;
    if (update_path(file, sizeof(file), dir, "EBOOT.PBP"))
        port_fs_remove(file);
    port_fs_rmdir(dir);
}

void pf_update_clean_staging(const char *data_dir)
{
    char path[PF_UPDATE_PATH_MAX];
    if (!data_dir) return;
    if (update_path(path, sizeof(path), data_dir, "update.pending"))
        port_fs_remove(path);
    if (update_path(path, sizeof(path), data_dir, "EBOOT.PBP.tmp"))
        port_fs_remove(path);
    remove_staging_dir(data_dir);
}

static int read_pending(const char *data_dir, PfUpdatePending *p,
                        char *detail, size_t dcap)
{
    char path[PF_UPDATE_PATH_MAX];
    char text[PF_UPDATE_PENDING_MAX];
    size_t len = 0;
    PfResult r;

    if (!update_path(path, sizeof(path), data_dir, "update.pending")) {
        snprintf(detail, dcap, "the update.pending path is too long");
        return PF_E_MEM;
    }
    if (!port_fs_exists(path)) return PF_UPDATE_NOTHING;
    memset(text, 0, sizeof(text));
    r = port_fs_read_file(path, text, sizeof(text) - 1, &len);
    if (r != PF_OK) {
        snprintf(detail, dcap, "could not read update.pending");
        return r;
    }
    text[len] = 0;
    r = pf_update_pending_parse(text, len, p);
    if (r != PF_OK) {
        snprintf(detail, dcap, "update.pending is malformed; removed");
        pf_update_clean_staging(data_dir);
        return PF_UPDATE_NOTHING;
    }
    return PF_UPDATE_COMMITTED;   /* a pending file is present */
}

int pf_update_commit(const char *data_dir, char *version, size_t vcap,
                     char *detail, size_t dcap)
{
    PfUpdatePending p;
    char pending_path[PF_UPDATE_PATH_MAX];
    char target[PF_UPDATE_PATH_MAX];
    char bak[PF_UPDATE_PATH_MAX];
    char tmp[PF_UPDATE_PATH_MAX];
    uint32_t actual = 0;
    uint8_t head[4];
    size_t head_len = 0;
    int pending;
    PfResult r;

    if (version && vcap) version[0] = 0;
    if (detail && dcap) detail[0] = 0;
    if (!data_dir || !detail || dcap == 0) return PF_E_ARG;

    pending = read_pending(data_dir, &p, detail, dcap);
    if (pending == PF_UPDATE_NOTHING) {
        /* No pending update: anything left in staging/ or the tmp copy is
         * stale (for example after a successful commit or a failed launch). */
        pf_update_clean_staging(data_dir);
        if (!detail[0])
            snprintf(detail, dcap, "no pending update; staging cleaned");
        return PF_UPDATE_NOTHING;
    }
    if (pending < 0) return pending;

    if (strcmp(p.version, PF_VERSION) != 0) {
        snprintf(detail, dcap,
                 "pending %s is stale for this %s build; removed",
                 p.version, PF_VERSION);
        pf_update_clean_staging(data_dir);
        return PF_UPDATE_NOTHING;
    }

    if (!update_path(pending_path, sizeof(pending_path), data_dir,
                     "update.pending") ||
        !update_path(target, sizeof(target), data_dir, "EBOOT.PBP") ||
        !update_path(bak, sizeof(bak), data_dir, "EBOOT.PBP.bak") ||
        !update_path(tmp, sizeof(tmp), data_dir, "EBOOT.PBP.tmp")) {
        snprintf(detail, dcap, "the update path is too long");
        return PF_E_MEM;
    }

    r = port_fs_stat(tmp, &actual, NULL);
    if (r != PF_OK) {
        snprintf(detail, dcap, "the staged copy is missing; removed");
        pf_update_clean_staging(data_dir);
        return PF_E_IO;
    }
    if (actual != p.size) {
        snprintf(detail, dcap,
                 "the staged copy is %lu bytes, expected %lu; removed",
                 (unsigned long)actual, p.size);
        pf_update_clean_staging(data_dir);
        return PF_E_PARSE;
    }
    if (port_fs_read_file(tmp, head, sizeof(head), &head_len) != PF_OK ||
        head_len != sizeof(head) || !pf_pbp_magic_ok(head, head_len)) {
        snprintf(detail, dcap, "the staged copy is not a PBP; removed");
        pf_update_clean_staging(data_dir);
        return PF_E_PARSE;
    }

    /* Keep the previous EBOOT for manual recovery.  The Memory Stick's FAT
     * driver cannot rename over an existing file, so the old copy goes first. */
    port_fs_remove(bak);
    if (port_fs_rename(target, bak) != 0) {
        snprintf(detail, dcap, "could not move the current EBOOT aside");
        return PF_E_IO;
    }
    if (port_fs_rename(tmp, target) != 0) {
        snprintf(detail, dcap, "could not install the staged EBOOT; rolled back");
        port_fs_rename(bak, target);
        return PF_E_IO;
    }

    port_fs_sync();
    port_fs_remove(pending_path);
    if (version && vcap) pf_strlcpy(version, p.version, vcap);
    snprintf(detail, dcap, "installed %s; EBOOT.PBP.bak kept", p.version);
    return PF_UPDATE_COMMITTED;
}
