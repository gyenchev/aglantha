/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tiny streaming JSON writer on top of PfStr. */
#ifndef PF_JSONW_H
#define PF_JSONW_H

#include <stddef.h>

#include "base/str.h"

typedef struct PfJsonW {
    PfStr *out;
    int    first;
    int    depth;
    int    failed;
} PfJsonW;

/* Appends the JSON string body (no surrounding quotes), escaping '"', '\\'
 * and control characters.  Returns PF_OK or PF_E_MEM. */
int pf_json_escape(PfStr *out, const char *s);

void pf_jsonw_init(PfJsonW *w, PfStr *out);

int pf_jsonw_begin_object(PfJsonW *w);
int pf_jsonw_end_object(PfJsonW *w);
int pf_jsonw_begin_array(PfJsonW *w);
int pf_jsonw_end_array(PfJsonW *w);

/* Emits a quoted, escaped object key followed by ':'. */
int pf_jsonw_key(PfJsonW *w, const char *key);

/* Emits a quoted, escaped string value. */
int pf_jsonw_string(PfJsonW *w, const char *s);
int pf_jsonw_int(PfJsonW *w, long long v);
int pf_jsonw_bool(PfJsonW *w, int v);

/* Emits raw already-formed JSON (caller is responsible for validity). */
int pf_jsonw_raw(PfJsonW *w, const char *raw);

#endif
