/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/url.h"
#include "base/base.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

static int url_safe(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
}

size_t pf_url_encode(char *dst, size_t cap, const char *src)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t n = 0;
    if (!src) src = "";
    if (!dst || cap == 0) return 0;
    for (; *src; src++) {
        unsigned char c = (unsigned char)*src;
        if (url_safe(c)) {
            if (n + 1 >= cap) break;
            dst[n++] = (char)c;
        } else {
            if (n + 3 >= cap) break;
            dst[n++] = '%';
            dst[n++] = hex[c >> 4];
            dst[n++] = hex[c & 15];
        }
    }
    dst[n] = 0;
    return n;
}

static size_t url_encoded_len(const char *s)
{
    size_t n = 0;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        n += url_safe(c) ? 1u : 3u;
    }
    return n;
}

int pf_url_add(char *buf, size_t cap, const char *key, const char *value)
{
    size_t n = strlen(buf);
    size_t need;
    char enc[512];
    int need_sep, w;
    if (!buf || !key || n >= cap) return PF_E_ARG;
    need_sep = strchr(buf, '?') != NULL;
    if (!value) value = "";
    need = url_encoded_len(value);
    if (need >= sizeof(enc)) return PF_E_MEM;
    pf_url_encode(enc, sizeof(enc), value);
    w = snprintf(buf + n, cap - n, "%c%s=%s", need_sep ? '&' : '?', key, enc);
    if (w < 0 || (size_t)w >= cap - n) return PF_E_MEM;
    return PF_OK;
}

int pf_url_add_int(char *buf, size_t cap, const char *key, long long value)
{
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%lld", value);
    return pf_url_add(buf, cap, key, tmp);
}

int pf_url_get_int(const char *url, const char *key, int def)
{
    const char *p;
    size_t klen;
    if (!url || !key || !key[0]) return def;
    klen = strlen(key);
    for (p = url; *p; p++) {
        const char *v;
        unsigned long long acc = 0;
        unsigned long long limit;
        int neg = 0, digits = 0, overflow = 0;
        if (p != url && p[-1] != '?' && p[-1] != '&') continue;
        if (strncmp(p, key, klen) != 0 || p[klen] != '=') continue;
        v = p + klen + 1;
        if (*v == '+' || *v == '-') {
            neg = (*v == '-');
            v++;
        }
        limit = (unsigned long long)INT_MAX + (neg ? 1u : 0u);
        for (; *v >= '0' && *v <= '9'; v++) {
            unsigned int d = (unsigned int)(*v - '0');
            if (acc > (limit - d) / 10u) {
                overflow = 1;
                break;
            }
            acc = acc * 10u + d;
            digits++;
        }
        if (overflow || !digits || (*v != 0 && *v != '&')) return def;
        return neg ? (int)(-(long long)acc) : (int)acc;
    }
    return def;
}

int pf_url_decode(char *dst, size_t cap, const char *src)
{
    size_t n = 0;
    if (!dst || cap == 0) return PF_E_ARG;
    dst[0] = 0;
    if (!src) return 0;
    while (*src) {
        unsigned char c = (unsigned char)*src++;
        if (c == '%') {
            int hi = pf_hex_nibble((unsigned char)src[0]);
            int lo = hi < 0 ? -1 : pf_hex_nibble((unsigned char)src[1]);
            if (lo < 0) return PF_E_PARSE;
            src += 2;
            c = (unsigned char)((hi << 4) | lo);
        }
        if (n + 1 >= cap) return PF_E_MEM;
        dst[n++] = (char)c;
    }
    dst[n] = 0;
    return (int)n;
}

void pf_url_resolve(const char *base, const char *ref, char *out, size_t cap)
{
    const char *scheme, *host_end, *slice;
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!ref || !ref[0]) return;
    if (!strncmp(ref, "http://", 7) || !strncmp(ref, "https://", 8)) {
        pf_strlcpy(out, ref, cap);
        return;
    }
    if (!base || !base[0]) {
        pf_strlcpy(out, ref, cap);
        return;
    }
    scheme = strstr(base, "://");
    if (!scheme) {
        /* No scheme: treat base as a path and ref as a sibling. */
        const char *slash;
        size_t dir_len;
        if (ref[0] == '/') {
            pf_strlcpy(out, ref, cap);
            return;
        }
        slash = strrchr(base, '/');
        if (!slash) {
            pf_strlcpy(out, ref, cap);
            return;
        }
        dir_len = (size_t)(slash - base) + 1;
        if (dir_len >= cap) dir_len = cap - 1;
        memcpy(out, base, dir_len);
        pf_strlcpy(out + dir_len, ref, cap - dir_len);
        return;
    }
    host_end = scheme + 3;
    slice = strchr(host_end, '/');
    if (ref[0] == '/') {
        size_t host_len = slice ? (size_t)(slice - base) : strlen(base);
        if (host_len >= cap) host_len = cap - 1;
        memcpy(out, base, host_len);
        pf_strlcpy(out + host_len, ref, cap - host_len);
        return;
    }
    slice = strrchr(host_end, '/');
    if (!slice) {
        pf_strlcpy(out, base, cap);
        pf_strlcat(out, "/", cap);
        pf_strlcat(out, ref, cap);
        return;
    }
    {
        size_t dir_len = (size_t)(slice - base) + 1;
        if (dir_len >= cap) dir_len = cap - 1;
        memcpy(out, base, dir_len);
        pf_strlcpy(out + dir_len, ref, cap - dir_len);
    }
}

int pf_url_path_segment(PfStr *out, const char *id)
{
    static const char hex[] = "0123456789ABCDEF";
    const char *p = id ? id : "";
    for (; *p; p++) {
        unsigned char c = (unsigned char)*p;
        int rc;
        if (url_safe(c)) {
            rc = pf_str_putc(out, (char)c);
        } else {
            rc = pf_str_putc(out, '%');
            if (rc == PF_OK) rc = pf_str_putc(out, hex[c >> 4]);
            if (rc == PF_OK) rc = pf_str_putc(out, hex[c & 15]);
        }
        if (rc != PF_OK) return rc;
    }
    return PF_OK;
}
