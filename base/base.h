/* SPDX-License-Identifier: GPL-3.0-or-later */
/* aglantha - portable core: result codes and small utilities */
#ifndef PF_BASE_H
#define PF_BASE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>

#define PF_VERSION      "1.4.0"
#define PF_CLIENT_NAME  "Aglantha"

typedef enum {
    PF_OK          =  0,
    PF_ERR         = -1,
    PF_E_ARG       = -2,
    PF_E_MEM       = -3,
    PF_E_IO        = -4,
    PF_E_PARSE     = -5,
    PF_E_NET       = -6,
    PF_E_TIMEOUT   = -7,
    PF_E_AUTH      = -8,
    PF_E_NOT_JELLYFIN = -9,
    PF_E_HTTP      = -10,
    PF_E_UNSUPPORTED = -11,
    PF_E_BUSY      = -12,
    PF_E_CANCEL    = -13,
    PF_E_NOTFOUND  = -14
} PfResult;

const char *pf_result_str(PfResult r);

#define PF_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define PF_MINV(a, b) ((a) < (b) ? (a) : (b))
#define PF_MAXV(a, b) ((a) > (b) ? (a) : (b))
#define PF_CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))

/* Bounded string helpers; always NUL-terminate when cap > 0. */
size_t pf_strlcpy(char *dst, const char *src, size_t cap);
size_t pf_strlcat(char *dst, const char *src, size_t cap);
size_t pf_strlen(const char *s);
char  *pf_trim(char *s);

int   pf_parse_int(const char *s, int def);
long long pf_parse_ll(const char *s, long long def);
int   pf_streq_ci(const char *a, const char *b);
int   pf_has_prefix(const char *s, const char *prefix);
const char *pf_strcasestr(const char *hay, const char *needle);
void  pf_ascii_lower(char *s);
void  pf_sanitize(char *s);              /* replace control chars, collapse newlines */
int   pf_format_size(char *buf, size_t cap, unsigned long long bytes);
int   pf_format_rate(char *buf, size_t cap, unsigned long long bits_per_sec);
int   pf_format_age(char *buf, size_t cap, unsigned long long seconds);
int   pf_format_ticks(char *buf, size_t cap, long long ticks);
int   pf_format_clock(char *buf, size_t cap, int seconds);

/* URL query/value escaping (RFC 3986 unreserved set kept). */
size_t pf_url_encode(char *dst, size_t cap, const char *src);
/* appends "k=v" with & or ? as needed; values are escaped */
int   pf_url_add(char *buf, size_t cap, const char *key, const char *value);
int   pf_url_add_int(char *buf, size_t cap, const char *key, long long value);
/* Reads a query parameter's integer value.  The key only matches at a
 * parameter boundary (start of string or after '?'/'&') and must be followed
 * by '='.  Returns def when absent, empty, not a plain number, or out of
 * range.  Never allocates and is not locale-dependent. */
int   pf_url_get_int(const char *url, const char *key, int def);

/* Little-endian pack helpers (used by the poster pack file). */
static inline uint32_t pf_get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}
static inline uint16_t pf_get_le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}
static inline void pf_put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static inline void pf_put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}

uint32_t pf_crc32(uint32_t seed, const void *data, size_t len);

/* Applies digital gain to 16-bit interleaved PCM in place.  gain_q8 is a
 * Q8 multiplier (256 = unity, 512 = +6 dB).  Samples are clamped to the
 * 16-bit rails; returns the number of samples that hit a rail. */
int pf_pcm_gain(int16_t *pcm, size_t samples, int gain_q8);

/* Wrap-safe 32-bit microsecond clock helpers. */
static inline uint32_t pf_elapsed_us(uint32_t start, uint32_t now)
{
    return (uint32_t)(now - start);
}
static inline int pf_elapsed_ms_at_least(uint32_t start, uint32_t now, uint32_t ms)
{
    return pf_elapsed_us(start, now) >= ms * 1000u;
}

#endif
