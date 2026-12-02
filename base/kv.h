/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Line-oriented "key = value" cursor for config files. */
#ifndef PF_KV_H
#define PF_KV_H

#include <stddef.h>

typedef struct PfKvCursor {
    const char *p;
} PfKvCursor;

/* Returns the next key/value pair.  Blank lines and lines whose first
 * non-space character is '#' or ';' are skipped.  Whitespace around both
 * sides is trimmed and one pair of matching surrounding quotes is removed.
 * A line without '=' is returned as a key with an empty value (section
 * headers such as "[Interface]" are visible to the caller).  Returns 1 when a
 * pair was parsed, 0 at end of input.  Keys and values are always
 * NUL-terminated when their buffer has room. */
int pf_kv_next(PfKvCursor *c, char *key, size_t keycap, char *val,
               size_t valcap);

#endif
