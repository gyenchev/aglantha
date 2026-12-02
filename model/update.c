/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "model/update.h"

#include "base/str.h"

/* One numeric component.  Digits are capped so a malicious manifest cannot
 * overflow the accumulator; anything after the digits is skipped up to the
 * next dot, which also drops suffixes such as "-beta". */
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

static void trim(char *s)
{
    char *start = s;
    size_t n;
    while (*start == ' ' || *start == '\t') start++;
    if (start != s) memmove(s, start, strlen(start) + 1);
    n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
}

static int is_http_url(const char *url)
{
    return pf_has_prefix(url, "http://");
}

PfResult pf_update_parse_manifest(const char *text, size_t len,
                                  PfUpdateManifest *out)
{
    const char *cursor;
    char line[512];
    char key[32];
    char *eq;
    int have_version = 0, have_url = 0;
    size_t notes_len = 0;

    if (!text || !out) return PF_E_ARG;
    memset(out, 0, sizeof(*out));

    /* Work on a bounded copy so a binary body cannot make the caller's buffer
     * unbounded and so `len` is honoured even without a trailing NUL. */
    {
        char copy[4096];
        size_t n = len < sizeof(copy) - 1 ? len : sizeof(copy) - 1;
        memcpy(copy, text, n);
        copy[n] = 0;
        cursor = copy;

        while (pf_line_next(&cursor, line, sizeof(line))) {
            trim(line);
            if (!line[0] || line[0] == '#' || line[0] == ';') continue;
            eq = strchr(line, '=');
            if (!eq) continue;
            *eq = 0;
            trim(line);
            trim(eq + 1);
            pf_strlcpy(key, line, sizeof(key));
            if (!strcmp(key, "version")) {
                pf_strlcpy(out->version, eq + 1, sizeof(out->version));
                have_version = out->version[0] != 0;
            } else if (!strcmp(key, "url") || !strcmp(key, "download")) {
                pf_strlcpy(out->url, eq + 1, sizeof(out->url));
                have_url = out->url[0] != 0;
            } else if (!strcmp(key, "size") || !strcmp(key, "bytes")) {
                out->size = (unsigned long)pf_parse_ll(eq + 1, 0);
            } else if (!strcmp(key, "notes") ||
                       !strcmp(key, "release_notes") ||
                       !strcmp(key, "note")) {
                size_t add = strlen(eq + 1);
                if (add && notes_len + add + 2 < sizeof(out->notes)) {
                    if (notes_len) out->notes[notes_len++] = '\n';
                    memcpy(out->notes + notes_len, eq + 1, add);
                    notes_len += add;
                    out->notes[notes_len] = 0;
                }
            }
        }
    }

    if (!have_version || !have_url) return PF_E_PARSE;
    if (pf_has_prefix(out->url, "https://")) return PF_E_UNSUPPORTED;
    /* A relative URL is resolved against the manifest URL by the caller.  Any
     * other scheme (ftp:, file:, ...) is not something this client can fetch. */
    if (strstr(out->url, "://") && !is_http_url(out->url)) return PF_E_PARSE;
    return PF_OK;
}

void pf_update_target_name(const char *url, char *out, size_t cap)
{
    const char *base;
    size_t n;
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!url || !url[0]) {
        pf_strlcpy(out, "EBOOT.PBP.new", cap);
        return;
    }
    base = pf_path_basename(url);
    n = strlen(base);
    if (n > 4 && pf_streq_ci(base + n - 4, ".zip"))
        pf_strlcpy(out, "aglantha-psp.zip", cap);
    else
        pf_strlcpy(out, "EBOOT.PBP.new", cap);
}
