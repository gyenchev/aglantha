/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/report.h"

#include "base/arena.h"
#include "base/json.h"
#include "base/jsonw.h"
#include "base/kv.h"
#include "base/mem.h"
#include "base/str.h"
#include "base/utf8.h"

#include <stdlib.h>

const char *pf_report_api_url(void)
{
#ifdef PF_HOST_BUILD
    const char *override = getenv(PF_REPORT_API_ENV);
    if (override && *override) return override;
#endif
    return PF_REPORT_API_URL;
}

/* The log ring can start mid UTF-8 sequence and the PSP keyboard can return
 * lone surrogates; GitHub's JSON must be valid UTF-8, so replace bad bytes. */
static void report_utf8_clean(char *s)
{
    size_t i = 0, out = 0, n;

    if (!s) return;
    n = strlen(s);
    while (i < n) {
        int k = pf_utf8_next(s + i, n - i, NULL);
        if (k <= 0) {
            s[out++] = '?';
            i++;
        } else {
            if (out != i) memmove(s + out, s + i, (size_t)k);
            out += (size_t)k;
            i += (size_t)k;
        }
    }
    s[out] = 0;
}

static int report_clean_id(const char *value, char *out, size_t cap)
{
    size_t n = 0;
    int truncated = 0;

    while (*value == ' ' || *value == '\t') value++;
    for (; *value; value++) {
        unsigned char c = (unsigned char)*value;
        if (c < 0x20 || c == 0x7f) continue;
        if (n + 1 >= cap) {
            truncated = 1;
            break;
        }
        out[n++] = (char)c;
    }
    /* Do not cut a UTF-8 sequence in half when the value was too long. */
    while (truncated && n > 0 && ((unsigned char)out[n - 1] & 0xc0) == 0x80)
        n--;
    while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '\t')) n--;
    out[n] = 0;
    report_utf8_clean(out);
    return out[0] != 0;
}

PfResult pf_report_title(const char *value, char *out, size_t cap)
{
    char id[PF_REPORT_ID_MAX];
    int len;

    if (!value || !out || cap == 0) return PF_E_ARG;
    if (!report_clean_id(value, id, sizeof(id))) return PF_E_ARG;
    len = snprintf(out, cap, "Aglantha report: %s", id);
    if (len < 0 || (size_t)len >= cap) {
        out[0] = 0;
        return PF_E_MEM;
    }
    return PF_OK;
}

void pf_report_scrub(char *text, const char *needle)
{
    size_t n, i = 0, out = 0;

    if (!text || !needle) return;
    n = strlen(needle);
    if (n < 3) return;
    while (text[i]) {
        if (strncmp(text + i, needle, n) == 0) {
            memset(text + out, '*', n);
            out += n;
            i += n;
        } else {
            text[out++] = text[i++];
        }
    }
    text[out] = 0;
}

PfResult pf_report_body(const char *value, const char *meta, const char *log,
                        const char *host, const char *user, char *out,
                        size_t cap)
{
    PfStr s;
    char id[PF_REPORT_ID_MAX];
    char *scrub;
    size_t n;

    if (!value || !out || cap == 0) return PF_E_ARG;
    if (!report_clean_id(value, id, sizeof(id))) return PF_E_ARG;
    n = log ? strlen(log) : 0;
    scrub = (char *)pf_mem_alloc(n + 1);
    if (!scrub) return PF_E_MEM;
    if (n) memcpy(scrub, log, n);
    scrub[n] = 0;
    report_utf8_clean(scrub);
    pf_report_scrub(scrub, host);
    pf_report_scrub(scrub, user);

    pf_str_init(&s, out, cap);
    pf_str_printf(&s, "**Aglantha report: %s**\n\n%s\n\n"
                      "~~~ log (this run)\n%s\n~~~\n",
                  id, meta ? meta : "", scrub);
    pf_mem_free(scrub);
    return s.overflow ? PF_E_MEM : PF_OK;
}

PfResult pf_report_json(const char *title, const char *body, char *out,
                        size_t cap)
{
    PfStr s;
    PfJsonW w;

    if (!title || !body || !out || cap == 0) return PF_E_ARG;
    pf_str_init(&s, out, cap);
    pf_jsonw_init(&w, &s);
    pf_jsonw_begin_object(&w);
    pf_jsonw_key(&w, "title");
    pf_jsonw_string(&w, title);
    pf_jsonw_key(&w, "body");
    pf_jsonw_string(&w, body);
    pf_jsonw_end_object(&w);
    return (w.failed || s.overflow) ? PF_E_MEM : PF_OK;
}

PfResult pf_report_parse(const char *json, size_t len, int *number, char *url,
                         size_t urlcap)
{
    static PfArena arena;
    static uint8_t arena_mem[4096];
    PfJson *root = NULL;

    if (!json) return PF_E_ARG;
    pf_arena_init(&arena, arena_mem, sizeof(arena_mem));
    if (pf_json_parse(json, len, &arena, &root) != PF_OK) return PF_E_PARSE;
    if (number) *number = (int)pf_json_int(pf_json_get(root, "number"), 0);
    if (url && urlcap)
        pf_strlcpy(url, pf_json_str(pf_json_get(root, "html_url"), ""), urlcap);
    return PF_OK;
}

PfResult pf_report_parse_token(const char *text, size_t len, char *out,
                               size_t cap)
{
    PfKvCursor cur;
    char copy[1024];
    char key[32];
    char val[PF_REPORT_TOKEN_MAX];
    size_t n;

    if (!text || !out || cap == 0) return PF_E_ARG;
    out[0] = 0;
    n = len < sizeof(copy) - 1 ? len : sizeof(copy) - 1;
    memcpy(copy, text, n);
    copy[n] = 0;
    cur.p = copy;
    while (pf_kv_next(&cur, key, sizeof(key), val, sizeof(val))) {
        if (strcmp(key, "token") != 0) continue;
        if (!val[0]) return PF_E_NOTFOUND;
        pf_strlcpy(out, val, cap);
        return PF_OK;
    }
    return PF_E_NOTFOUND;
}
