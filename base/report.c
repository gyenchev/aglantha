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

static int report_is_alnum(char c);
static void report_anonymize(char *text);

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
    report_anonymize(id);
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
    if (n == 0) return;
    while (text[i]) {
        /* Short names need word boundaries so "a" does not mangle the log. */
        if (strncmp(text + i, needle, n) == 0 &&
            (n >= 3 || ((i == 0 || !report_is_alnum(text[i - 1])) &&
                        !report_is_alnum(text[i + n])))) {
            memset(text + out, '*', n);
            out += n;
            i += n;
        } else {
            text[out++] = text[i++];
        }
    }
    text[out] = 0;
}

static int report_is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static int report_is_hex(char c)
{
    return report_is_digit(c) || (c >= 'a' && c <= 'f') ||
           (c >= 'A' && c <= 'F');
}

static int report_is_alnum(char c)
{
    return report_is_digit(c) || (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z');
}

static int report_is_email_char(char c)
{
    return report_is_alnum(c) || c == '.' || c == '_' || c == '%' ||
           c == '+' || c == '-';
}

/* Length of a dotted-quad address at the start of s, or 0. */
static size_t report_ipv4_len(const char *s)
{
    size_t i = 0;
    int part;

    for (part = 0; part < 4; part++) {
        size_t start = i;
        unsigned value = 0;
        while (report_is_digit(s[i]) && i - start < 3)
            value = value * 10u + (unsigned)(s[i++] - '0');
        if (i == start || value > 255u) return 0;
        if (part < 3) {
            if (s[i] != '.') return 0;
            i++;
        }
    }
    if (report_is_digit(s[i]) || s[i] == '.') return 0;
    return i;
}

/* Length of an IPv6 address or MAC at the start of s, or 0. */
static size_t report_ipv6_len(const char *s)
{
    size_t i = 0, colons = 0;
    int hex = 0, compressed = 0;

    while (report_is_hex(s[i]) || s[i] == ':' || s[i] == '.') {
        if (s[i] == ':') {
            colons++;
            if (i > 0 && s[i - 1] == ':') compressed = 1;
        } else if (s[i] != '.') {
            hex = 1;
        }
        i++;
    }
    /* A time like 12:34:56 also fits the character set; require either a
     * compressed group or enough colons for an IPv6 address. */
    if (!hex || colons < 2 || (colons < 3 && !compressed)) return 0;
    return i;
}

static size_t report_email_len(const char *s)
{
    size_t i = 0;
    int dot = 0;

    while (report_is_email_char(s[i])) i++;
    if (i == 0 || s[i] != '@') return 0;
    i++;
    if (!report_is_alnum(s[i])) return 0;
    while (report_is_alnum(s[i]) || s[i] == '.' || s[i] == '-') {
        if (s[i] == '.') dot = 1;
        i++;
    }
    if (!dot || s[i - 1] == '.' || s[i - 1] == '-') return 0;
    return i;
}

/* Masks addresses and e-mail addresses in place.  The length is preserved so
 * callers can keep using the same buffer. */
static void report_anonymize(char *text)
{
    size_t i = 0;

    while (text[i]) {
        char prev = i ? text[i - 1] : 0;
        size_t n = 0;

        if ((report_is_hex(text[i]) || text[i] == ':') &&
            !report_is_hex(prev) && prev != ':' && prev != '.')
            n = report_ipv6_len(text + i);
        if (n == 0 && report_is_digit(text[i]) && !report_is_hex(prev) &&
            prev != '.')
            n = report_ipv4_len(text + i);
        if (n == 0 && !report_is_email_char(prev))
            n = report_email_len(text + i);
        if (n) {
            memset(text + i, '*', n);
            i += n;
        } else {
            i++;
        }
    }
}

/* Masks the rest of the line after each marker, for free-form values such as
 * the Wi-Fi network name. */
static void report_scrub_marker(char *text, const char *marker)
{
    size_t n = strlen(marker);
    char *p = text;

    while ((p = strstr(p, marker)) != NULL) {
        char *value = p + n;
        while (*value && *value != '\n' && *value != '\r') *value++ = '*';
        p = value;
    }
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
    report_anonymize(scrub);
    report_scrub_marker(scrub, "SSID ");

    pf_str_init(&s, out, cap);
    pf_str_printf(&s, "**Aglantha report: %s**\n\n%s\n\n"
                      "~~~ log\n%s\n~~~\n",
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
