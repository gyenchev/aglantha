/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "model/update.h"

#include "base/json.h"
#include "base/mem.h"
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

/* The GitHub body is multi-line Markdown.  Keep explicit line breaks and one
 * empty line between paragraphs, collapse runs of spaces/tabs, and drop
 * leading/trailing blank lines.  The notes renderer draws the gaps. */
static void normalize_notes(const char *body, char *out, size_t cap)
{
    size_t n = 0;
    int pending_space = 0;
    int line_start = 1;
    int newlines = 0;
    const char *s = body;

    if (!out || cap == 0) return;
    out[0] = 0;
    if (!body) return;
    for (; *s && n + 1 < cap; s++) {
        char c = *s;
        if (c == '\r') continue;
        if (c == '\n') {
            pending_space = 0;
            if (n == 0) continue;          /* leading blank lines */
            if (newlines < 2) out[n++] = '\n';
            newlines++;
            line_start = 1;
            continue;
        }
        if (c == ' ' || c == '\t') {
            if (!line_start) pending_space = 1;
            continue;
        }
        if (pending_space && n + 2 < cap) out[n++] = ' ';
        pending_space = 0;
        line_start = 0;
        newlines = 0;
        out[n++] = c;
    }
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == ' ')) n--;
    out[n] = 0;
}

/* Prefer the full package (EBOOT + fonts + future files); fall back to the
 * bare EBOOT for older releases that do not carry the zip. */
static int find_update_asset(const PfJson *assets, char *url, size_t urlcap,
                             unsigned long *size, int *package)
{
    static const char *const names[2] = { "aglantha-psp.zip", "EBOOT.PBP" };
    int pass, i, count = pf_json_count(assets);
    for (pass = 0; pass < 2; pass++) {
        for (i = 0; i < count; i++) {
            PfJson *a = pf_json_at(assets, i);
            const char *name = pf_json_str(pf_json_get(a, "name"), "");
            if (strcmp(name, names[pass]) != 0) continue;
            pf_strlcpy(url,
                       pf_json_str(pf_json_get(a, "browser_download_url"), ""),
                       urlcap);
            *size = (unsigned long)pf_json_int(pf_json_get(a, "size"), 0);
            *package = pass == 0;
            return url[0] != 0 && *size > 0;
        }
    }
    return 0;
}

PfResult pf_update_parse_releases(const char *json, size_t len,
                                  PfUpdateList *out)
{
    PfArena arena;
    uint8_t *arena_mem;
    PfJson *root = NULL;
    int i, count;
    PfResult r;

    if (!json || !out) return PF_E_ARG;
    memset(out, 0, sizeof(*out));
    /* The arena is temporary: keeping 128 KB in BSS permanently costs the
     * video decoder its aligned block on a loaded PSP. */
    arena_mem = (uint8_t *)pf_mem_alloc(128 * 1024);
    if (!arena_mem) return PF_E_MEM;
    pf_arena_init(&arena, arena_mem, 128 * 1024);
    r = pf_json_parse(json, len, &arena, &root);
    if (r != PF_OK) {
        pf_mem_free(arena_mem);
        return r;
    }
    if (!root || root->type != PF_JSON_ARRAY) {
        pf_mem_free(arena_mem);
        return PF_E_PARSE;
    }

    count = pf_json_count(root);
    for (i = 0; i < count && out->count < PF_UPDATE_MAX_RELEASES; i++) {
        PfJson *rel = pf_json_at(root, i);
        PfUpdateRelease *dst;
        const char *tag, *published;
        unsigned long size = 0;
        int package = 0;
        char url[PF_UPDATE_URL_MAX];

        if (!rel || rel->type != PF_JSON_OBJECT) continue;
        if (pf_json_bool(pf_json_get(rel, "draft"), 0)) continue;
        if (pf_json_bool(pf_json_get(rel, "prerelease"), 0)) continue;
        tag = pf_json_str(pf_json_get(rel, "tag_name"), "");
        if (!tag[0]) continue;
        url[0] = 0;
        if (!find_update_asset(pf_json_get(rel, "assets"), url, sizeof(url),
                               &size, &package))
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
        normalize_notes(pf_json_str(pf_json_get(rel, "body"), ""), dst->notes,
                        sizeof(dst->notes));
        pf_strlcpy(dst->url, url, sizeof(dst->url));
        dst->size = size;
        dst->package = package;
        out->count++;
    }
    pf_mem_free(arena_mem);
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
                 "package=%d\n"
                 "pkg=%s\n"
                 "target=%s\n"
                 "staged=%s\n"
                 "tmp=%s\n",
                 p->version, p->size, p->package, p->pkg, p->target,
                 p->staged, p->tmp);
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
        else if (!strcmp(key, "pkg"))
            pf_strlcpy(out->pkg, value, sizeof(out->pkg));
        else if (!strcmp(key, "package"))
            out->package = pf_parse_int(value, 0) ? 1 : 0;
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

#define UPDATE_MAX_NAMES 32

typedef struct UpdateNames {
    char names[UPDATE_MAX_NAMES][128];
    int  count;
} UpdateNames;

static void update_collect_name(const char *name, void *ctx)
{
    UpdateNames *list = (UpdateNames *)ctx;
    if (!list || !name || !name[0]) return;
    if (list->count >= UPDATE_MAX_NAMES) return;
    pf_strlcpy(list->names[list->count], name, sizeof(list->names[0]));
    list->count++;
}

static void remove_tree(const char *path, int depth)
{
    UpdateNames list;
    int i;
    if (!path || depth > 8) return;
    memset(&list, 0, sizeof(list));
    if (port_fs_list_dir(path, update_collect_name, &list) == 0) {
        for (i = 0; i < list.count; i++) {
            char child[PF_UPDATE_PATH_MAX];
            uint32_t size = 0;
            int is_dir = 0;
            if (pf_path_join(child, sizeof(child), path, list.names[i]) >=
                sizeof(child))
                continue;
            if (port_fs_stat(child, &size, &is_dir) != PF_OK) continue;
            if (is_dir) remove_tree(child, depth + 1);
            else port_fs_remove(child);
        }
    }
    port_fs_rmdir(path);
}

static void remove_staging_dir(const char *data_dir)
{
    char dir[PF_UPDATE_PATH_MAX];
    if (!update_path(dir, sizeof(dir), data_dir, "staging")) return;
    remove_tree(dir, 0);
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

static int root_protected(const char *name)
{
    static const char *const keep[] = {
        "settings.txt", "settings.txt.secrets", "settings.txt.report.secrets",
        "report.txt", "wireguard.conf", "aglantha.log", "update.pending",
        "EBOOT.PBP", "EBOOT.PBP.tmp", "EBOOT.PBP.bak", "staging", "cache",
        "script.txt", "capture.flag"
    };
    size_t i;
    for (i = 0; i < sizeof(keep) / sizeof(keep[0]); i++)
        if (strcmp(name, keep[i]) == 0) return 1;
    return 0;
}

PfResult pf_update_copy_file(const char *src, const char *dst,
                             char *detail, size_t dcap)
{
    char tmp[PF_UPDATE_PATH_MAX + 8];
    uint8_t buf[8192];
    int in, out;
    PfResult r = PF_OK;

    if (snprintf(tmp, sizeof(tmp), "%s.tmp", dst) >= (int)sizeof(tmp)) {
        snprintf(detail, dcap, "a package path is too long");
        return PF_E_MEM;
    }
    in = port_fs_open(src, PORT_OPEN_READ, 0);
    if (in < 0) {
        snprintf(detail, dcap, "could not read %s", src);
        return PF_E_IO;
    }
    out = port_fs_open(tmp, PORT_OPEN_WRITE | PORT_OPEN_CREATE |
                                PORT_OPEN_TRUNC, 0666);
    if (out < 0) {
        port_fs_close(in);
        snprintf(detail, dcap, "could not write %s", dst);
        return PF_E_IO;
    }
    for (;;) {
        int n = port_fs_read(in, buf, sizeof(buf));
        if (n == 0) break;
        if (n < 0) { r = PF_E_IO; break; }
        {
            int off = 0;
            while (off < n) {
                int w = port_fs_write(out, buf + off, n - off);
                if (w <= 0) { r = PF_E_IO; break; }
                off += w;
            }
        }
        if (r != PF_OK) break;
    }
    port_fs_close(in);
    port_fs_close(out);
    if (r != PF_OK) {
        port_fs_remove(tmp);
        snprintf(detail, dcap, "could not copy %s", dst);
        return r;
    }
    port_fs_remove(dst);
    if (port_fs_rename(tmp, dst) != 0) {
        port_fs_remove(tmp);
        snprintf(detail, dcap, "could not replace %s", dst);
        return PF_E_IO;
    }
    return PF_OK;
}

static PfResult apply_tree(const char *src, const char *dst, int depth,
                           int *files, char *detail, size_t dcap)
{
    UpdateNames list;
    int i;
    PfResult r;

    if (depth > 8 || *files >= 128) return PF_OK;
    memset(&list, 0, sizeof(list));
    if (port_fs_list_dir(src, update_collect_name, &list) != 0) {
        snprintf(detail, dcap, "could not read the package tree");
        return PF_E_IO;
    }
    for (i = 0; i < list.count; i++) {
        char s[PF_UPDATE_PATH_MAX], d[PF_UPDATE_PATH_MAX];
        uint32_t size = 0;
        int is_dir = 0;

        if (depth == 0 && root_protected(list.names[i])) continue;
        if (pf_path_join(s, sizeof(s), src, list.names[i]) >= sizeof(s) ||
            pf_path_join(d, sizeof(d), dst, list.names[i]) >= sizeof(d)) {
            snprintf(detail, dcap, "a package path is too long");
            return PF_E_MEM;
        }
        if (port_fs_stat(s, &size, &is_dir) != PF_OK) continue;
        if (is_dir) {
            (void)port_fs_mkdir(d);
            r = apply_tree(s, d, depth + 1, files, detail, dcap);
        } else {
            r = pf_update_copy_file(s, d, detail, dcap);
            if (r == PF_OK) (*files)++;
        }
        if (r != PF_OK) return r;
    }
    return PF_OK;
}

PfResult pf_update_apply_files(const char *data_dir, char *detail, size_t dcap)
{
    PfUpdatePending p;
    int pending, files = 0;
    PfResult r;

    if (detail && dcap) detail[0] = 0;
    if (!data_dir) return PF_E_ARG;
    pending = read_pending(data_dir, &p, detail, dcap);
    if (pending == PF_UPDATE_NOTHING) return PF_OK;
    if (pending < 0) return (PfResult)pending;
    if (strcmp(p.version, PF_VERSION) != 0) return PF_OK;   /* stale */
    if (!p.package || !p.pkg[0]) return PF_OK;
    if (strncmp(p.pkg, data_dir, strlen(data_dir)) != 0) {
        snprintf(detail, dcap, "the package path is outside the app");
        return PF_E_PARSE;
    }
    if (!port_fs_exists(p.pkg)) {
        snprintf(detail, dcap, "the extracted package is missing");
        return PF_E_NOTFOUND;
    }
    r = apply_tree(p.pkg, data_dir, 0, &files, detail, dcap);
    if (r == PF_OK)
        snprintf(detail, dcap, "applied %d package file(s)", files);
    return r;
}

int pf_update_commit_eboot(const char *data_dir, char *version, size_t vcap,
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

int pf_update_commit(const char *data_dir, char *version, size_t vcap,
                     char *detail, size_t dcap)
{
    PfResult r = pf_update_apply_files(data_dir, detail, dcap);
    if (r != PF_OK) return (int)r;
    return pf_update_commit_eboot(data_dir, version, vcap, detail, dcap);
}
