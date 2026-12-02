/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/jsonw.h"
#include "base/base.h"

#include <stdio.h>
#include <string.h>

void pf_jsonw_init(PfJsonW *w, PfStr *out)
{
    if (!w) return;
    w->out = out;
    w->first = 1;
    w->depth = 0;
    w->failed = 0;
}

int pf_json_escape(PfStr *out, const char *s)
{
    if (!out) return PF_E_ARG;
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        int rc;
        if (c == '"' || c == '\\') {
            rc = pf_str_putc(out, '\\');
            if (rc == PF_OK) rc = pf_str_putc(out, (char)c);
        } else if (c == '\n') {
            rc = pf_str_put(out, "\\n");
        } else if (c == '\r') {
            rc = pf_str_put(out, "\\r");
        } else if (c == '\t') {
            rc = pf_str_put(out, "\\t");
        } else if (c == '\b') {
            rc = pf_str_put(out, "\\b");
        } else if (c == '\f') {
            rc = pf_str_put(out, "\\f");
        } else if (c < 0x20u) {
            rc = pf_str_printf(out, "\\u%04x", (unsigned)c);
        } else {
            rc = pf_str_putc(out, (char)c);
        }
        if (rc != PF_OK) return rc;
    }
    return PF_OK;
}

/* Last byte written, or 0 when nothing has been written yet. */
static int jw_last(const PfJsonW *w)
{
    if (!w->out || w->out->len == 0 || !w->out->buf) return 0;
    return (unsigned char)w->out->buf[w->out->len - 1];
}

/* Adds the separator before a value at the current position. */
static int jw_sep(PfJsonW *w)
{
    int last;
    if (w->failed) return PF_E_MEM;
    if (!w->out || !w->out->buf) {
        w->failed = 1;
        return PF_E_ARG;
    }
    if (w->first) {
        w->first = 0;
        return PF_OK;
    }
    last = jw_last(w);
    if (last == '{' || last == '[' || last == ':') return PF_OK;
    return pf_str_putc(w->out, ',');
}

static int jw_fail(PfJsonW *w, int rc)
{
    if (rc != PF_OK) w->failed = 1;
    return rc;
}

int pf_jsonw_begin_object(PfJsonW *w)
{
    int rc;
    if (!w) return PF_E_ARG;
    rc = jw_sep(w);
    if (rc == PF_OK) rc = pf_str_putc(w->out, '{');
    if (rc == PF_OK) w->depth++;
    return jw_fail(w, rc);
}

int pf_jsonw_end_object(PfJsonW *w)
{
    int rc;
    if (!w || w->depth <= 0) {
        if (w) w->failed = 1;
        return PF_E_ARG;
    }
    w->depth--;
    rc = pf_str_putc(w->out, '}');
    return jw_fail(w, rc);
}

int pf_jsonw_begin_array(PfJsonW *w)
{
    int rc;
    if (!w) return PF_E_ARG;
    rc = jw_sep(w);
    if (rc == PF_OK) rc = pf_str_putc(w->out, '[');
    if (rc == PF_OK) w->depth++;
    return jw_fail(w, rc);
}

int pf_jsonw_end_array(PfJsonW *w)
{
    int rc;
    if (!w || w->depth <= 0) {
        if (w) w->failed = 1;
        return PF_E_ARG;
    }
    w->depth--;
    rc = pf_str_putc(w->out, ']');
    return jw_fail(w, rc);
}

int pf_jsonw_key(PfJsonW *w, const char *key)
{
    int rc;
    if (!w || !key) return PF_E_ARG;
    if (w->depth <= 0) {
        w->failed = 1;
        return PF_E_ARG;
    }
    rc = jw_sep(w);
    if (rc == PF_OK) rc = pf_str_putc(w->out, '"');
    if (rc == PF_OK) rc = pf_json_escape(w->out, key);
    if (rc == PF_OK) rc = pf_str_putc(w->out, '"');
    if (rc == PF_OK) rc = pf_str_putc(w->out, ':');
    return jw_fail(w, rc);
}

int pf_jsonw_string(PfJsonW *w, const char *s)
{
    int rc;
    if (!w) return PF_E_ARG;
    rc = jw_sep(w);
    if (rc == PF_OK) rc = pf_str_putc(w->out, '"');
    if (rc == PF_OK) rc = pf_json_escape(w->out, s ? s : "");
    if (rc == PF_OK) rc = pf_str_putc(w->out, '"');
    return jw_fail(w, rc);
}

int pf_jsonw_int(PfJsonW *w, long long v)
{
    int rc;
    if (!w) return PF_E_ARG;
    rc = jw_sep(w);
    if (rc == PF_OK) rc = pf_str_printf(w->out, "%lld", v);
    return jw_fail(w, rc);
}

int pf_jsonw_bool(PfJsonW *w, int v)
{
    int rc;
    if (!w) return PF_E_ARG;
    rc = jw_sep(w);
    if (rc == PF_OK) rc = pf_str_put(w->out, v ? "true" : "false");
    return jw_fail(w, rc);
}

int pf_jsonw_raw(PfJsonW *w, const char *raw)
{
    int rc;
    if (!w) return PF_E_ARG;
    rc = jw_sep(w);
    if (rc == PF_OK) rc = pf_str_put(w->out, raw ? raw : "null");
    return jw_fail(w, rc);
}
