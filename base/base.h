/* SPDX-License-Identifier: GPL-3.0-or-later */
/* aglantha - portable core: result codes and small utilities */
#ifndef PF_BASE_H
#define PF_BASE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>

/* The build overrides PF_VERSION with the newest v* tag (or the release
 * version the workflow passes); this is the fallback without git. */
#ifndef PF_VERSION
#define PF_VERSION      "1.6.3"
#endif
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

/* Network hiccups worth retrying without bothering the user. */
int pf_result_is_transient(PfResult r);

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

/* Applies digital gain to 16-bit interleaved PCM in place.  gain_q8 is a
 * Q8 multiplier (256 = unity, 512 = +6 dB).  Samples are clamped to the
 * 16-bit rails; returns the number of samples that hit a rail. */
int pf_pcm_gain(int16_t *pcm, size_t samples, int gain_q8);

/* Shared primitives live in their own headers.  base.h pulls them in at the
 * end so existing includers keep seeing the declarations.  None of them
 * include base.h, so there is no cycle. */
#include "base/bytes.h"
#include "base/str.h"
#include "base/url.h"
#include "base/time.h"
#include "base/utf8.h"
#include "base/b64.h"
#include "base/atomic.h"
#include "base/jsonw.h"
#include "base/kv.h"

#endif
