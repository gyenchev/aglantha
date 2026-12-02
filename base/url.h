/* SPDX-License-Identifier: GPL-3.0-or-later */
/* URL escaping, query building and reference resolution. */
#ifndef PF_URL_H
#define PF_URL_H

#include <stddef.h>

#include "base/str.h"

/* Percent-escapes everything outside the RFC 3986 unreserved set.  Returns the
 * number of bytes written (without the NUL); the result is truncated to fit
 * cap and always NUL-terminated when cap > 0. */
size_t pf_url_encode(char *dst, size_t cap, const char *src);

/* Appends "k=v" with '&' or '?' as needed; the value is escaped. */
int pf_url_add(char *buf, size_t cap, const char *key, const char *value);
int pf_url_add_int(char *buf, size_t cap, const char *key, long long value);

/* Reads a query parameter's integer value.  The key only matches at a
 * parameter boundary (start of string or after '?'/'&') and must be followed
 * by '='.  Returns def when absent, empty, not a plain number, or out of
 * range.  Never allocates and is not locale-dependent. */
int pf_url_get_int(const char *url, const char *key, int def);

/* Decodes %XX escapes into dst.  '+' is left alone (callers that decode form
 * data can translate it themselves).  Returns the decoded length, PF_E_PARSE
 * for a malformed escape, or PF_E_MEM when the result does not fit. */
int pf_url_decode(char *dst, size_t cap, const char *src);

/* Resolves ref against base: absolute URLs win, root-relative refs keep the
 * scheme/host, and relative refs replace the last path component (any query
 * on base is dropped).  Same rules as the HLS playlist resolver. */
void pf_url_resolve(const char *base, const char *ref, char *out, size_t cap);

/* Appends id as a single percent-encoded path segment to out. */
int pf_url_path_segment(PfStr *out, const char *id);

#endif
