/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/base.h"

#include <ctype.h>
#include <limits.h>
#include <stdlib.h>

const char *pf_result_str(PfResult r)
{
    switch (r) {
    case PF_OK:            return "ok";
    case PF_ERR:           return "error";
    case PF_E_ARG:         return "bad argument";
    case PF_E_MEM:         return "out of memory";
    case PF_E_IO:          return "storage error";
    case PF_E_PARSE:       return "invalid data from server";
    case PF_E_NET:         return "network error";
    case PF_E_TIMEOUT:     return "network timeout";
    case PF_E_AUTH:        return "sign-in failed";
    case PF_E_NOT_JELLYFIN:return "server is not Jellyfin";
    case PF_E_HTTP:        return "server returned an error";
    case PF_E_UNSUPPORTED: return "not supported";
    case PF_E_BUSY:        return "busy";
    case PF_E_CANCEL:      return "cancelled";
    case PF_E_NOTFOUND:    return "not found";
    default:               return "unknown error";
    }
}

size_t pf_strlen(const char *s)
{
    return s ? strlen(s) : 0;
}

size_t pf_strlcpy(char *dst, const char *src, size_t cap)
{
    size_t n = 0;
    if (!dst || cap == 0) return src ? strlen(src) : 0;
    if (src) {
        for (; src[n] && n + 1 < cap; n++) dst[n] = src[n];
    }
    dst[n] = 0;
    return src ? strlen(src) : 0;
}

size_t pf_strlcat(char *dst, const char *src, size_t cap)
{
    size_t d = dst ? strlen(dst) : 0;
    size_t s = src ? strlen(src) : 0;
    if (!dst || cap == 0) return s;
    if (d >= cap) return d + s;
    pf_strlcpy(dst + d, src, cap - d);
    return d + s;
}

char *pf_trim(char *s)
{
    char *end;
    if (!s) return s;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' ||
                       end[-1] == '\n'))
        end--;
    *end = 0;
    return s;
}

int pf_parse_int(const char *s, int def)
{
    char *end = NULL;
    long v;
    if (!s || !*s) return def;
    v = strtol(s, &end, 10);
    if (end == s) return def;
    while (*end == ' ' || *end == '\t') end++;
    if (*end) return def;
    return (int)v;
}

long long pf_parse_ll(const char *s, long long def)
{
    char *end = NULL;
    long long v;
    if (!s || !*s) return def;
    v = strtoll(s, &end, 10);
    if (end == s) return def;
    while (*end == ' ' || *end == '\t') end++;
    if (*end) return def;
    return v;
}

static int lower_c(int c)
{
    if (c >= 'A' && c <= 'Z') return c + ('a' - 'A');
    return c;
}

int pf_streq_ci(const char *a, const char *b)
{
    if (!a || !b) return a == b;
    while (*a && *b) {
        if (lower_c((unsigned char)*a) != lower_c((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

int pf_has_prefix(const char *s, const char *prefix)
{
    if (!s || !prefix) return 0;
    while (*prefix) {
        if (*s != *prefix) return 0;
        s++; prefix++;
    }
    return 1;
}

const char *pf_strcasestr(const char *hay, const char *needle)
{
    size_t n, i;
    if (!hay || !needle) return NULL;
    n = strlen(needle);
    if (n == 0) return hay;
    for (i = 0; hay[i]; i++) {
        size_t j;
        for (j = 0; j < n; j++) {
            if (!hay[i + j]) return NULL;
            if (lower_c((unsigned char)hay[i + j]) !=
                lower_c((unsigned char)needle[j]))
                break;
        }
        if (j == n) return hay + i;
    }
    return NULL;
}

void pf_ascii_lower(char *s)
{
    if (!s) return;
    for (; *s; s++) *s = (char)lower_c((unsigned char)*s);
}

void pf_sanitize(char *s)
{
    if (!s) return;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '\r' || c == '\n' || c == '\t') *s = ' ';
        else if (c < 0x20) *s = ' ';
    }
}

int pf_format_clock(char *buf, size_t cap, int seconds)
{
    int h, m, s;
    if (seconds < 0) seconds = 0;
    h = seconds / 3600;
    m = (seconds / 60) % 60;
    s = seconds % 60;
    if (h > 0) return snprintf(buf, cap, "%d:%02d:%02d", h, m, s);
    return snprintf(buf, cap, "%d:%02d", m, s);
}

int pf_format_rate(char *buf, size_t cap, unsigned long long bits_per_sec)
{
    if (bits_per_sec >= 1000000ULL)
        return snprintf(buf, cap, "%.1f Mbit/s", (double)bits_per_sec / 1000000.0);
    if (bits_per_sec >= 1000ULL)
        return snprintf(buf, cap, "%llu kbit/s", bits_per_sec / 1000ULL);
    return snprintf(buf, cap, "%llu bit/s", bits_per_sec);
}

int pf_format_age(char *buf, size_t cap, unsigned long long seconds)
{
    unsigned long long h = seconds / 3600ULL;
    unsigned long long m = (seconds / 60ULL) % 60ULL;
    unsigned long long s = seconds % 60ULL;
    if (h) return snprintf(buf, cap, "%lluh %llum", h, m);
    if (m) return snprintf(buf, cap, "%llum %llus", m, s);
    return snprintf(buf, cap, "%llus", s);
}

int pf_format_ticks(char *buf, size_t cap, long long ticks)
{
    long long secs = ticks / 10000000LL;
    int h, m;
    if (secs < 0) secs = 0;
    h = (int)(secs / 3600);
    m = (int)((secs / 60) % 60);
    if (h > 0) return snprintf(buf, cap, "%dh %02dm", h, m);
    if (m > 0) return snprintf(buf, cap, "%dm", m);
    return snprintf(buf, cap, "%ds", (int)(secs % 60));
}

int pf_format_size(char *buf, size_t cap, unsigned long long bytes)
{
    if (bytes >= 1024ULL * 1024ULL)
        return snprintf(buf, cap, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    if (bytes >= 1024ULL)
        return snprintf(buf, cap, "%llu KB", bytes / 1024ULL);
    return snprintf(buf, cap, "%llu B", bytes);
}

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

int pf_url_add(char *buf, size_t cap, const char *key, const char *value)
{
    size_t n = strlen(buf);
    char enc[512];
    int need_sep;
    if (n >= cap) return PF_E_ARG;
    need_sep = strchr(buf, '?') != NULL;
    pf_url_encode(enc, sizeof(enc), value ? value : "");
    return snprintf(buf + n, cap - n, "%c%s=%s", need_sep ? '&' : '?', key, enc) >= 0
               ? PF_OK
               : PF_E_ARG;
}

int pf_url_add_int(char *buf, size_t cap, const char *key, long long value)
{
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%lld", value);
    return pf_url_add(buf, cap, key, tmp);
}

/* Reads the value of a query parameter as an int.  The key only counts at a
 * parameter boundary ('?' or '&'), so "XSubtitleStreamIndex" is not a match.
 * Returns def when the parameter is absent, empty, not a plain number, or
 * outside the int range. */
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

int pf_pcm_gain(int16_t *pcm, size_t samples, int gain_q8)
{
    size_t i;
    int clipped = 0;
    if (!pcm || gain_q8 <= 256) return 0;
    /* +18 dB is 8x; capping at 16x still keeps sample * gain inside int32. */
    if (gain_q8 > 4096) gain_q8 = 4096;
    for (i = 0; i < samples; i++) {
        int32_t s = ((int32_t)pcm[i] * gain_q8) >> 8;
        if (s > 32767) {
            s = 32767;
            clipped++;
        } else if (s < -32768) {
            s = -32768;
            clipped++;
        }
        pcm[i] = (int16_t)s;
    }
    return clipped;
}

uint32_t pf_crc32(uint32_t seed, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = ~seed;
    size_t i;
    int k;
    for (i = 0; i < len; i++) {
        crc ^= p[i];
        for (k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}
