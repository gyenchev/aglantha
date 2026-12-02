/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/kv.h"

#include <string.h>

static int kv_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' ||
           c == '\v';
}

static void kv_trim(const char **a, const char **b)
{
    while (*a < *b && kv_space(**a)) (*a)++;
    while (*b > *a && kv_space((*b)[-1])) (*b)--;
}

static void kv_unquote(const char **a, const char **b)
{
    if (*b - *a >= 2) {
        char q = **a;
        if ((q == '"' || q == '\'') && (*b)[-1] == q) {
            (*a)++;
            (*b)--;
        }
    }
}

static void kv_copy(char *dst, size_t cap, const char *a, const char *b)
{
    size_t n;
    if (!dst || cap == 0) return;
    n = (size_t)(b - a);
    if (n > cap - 1) n = cap - 1;
    if (n) memcpy(dst, a, n);
    dst[n] = 0;
}

int pf_kv_next(PfKvCursor *c, char *key, size_t keycap, char *val,
               size_t valcap)
{
    const char *s;
    if (!c || !c->p) {
        if (key && keycap) key[0] = 0;
        if (val && valcap) val[0] = 0;
        return 0;
    }
    s = c->p;
    while (*s) {
        const char *eol = s;
        const char *next;
        const char *a, *b;
        const char *eq;
        while (*eol && *eol != '\n' && *eol != '\r') eol++;
        next = eol;
        while (*next == '\r' || *next == '\n') next++;
        c->p = next;
        a = s;
        b = eol;
        s = next;
        kv_trim(&a, &b);
        if (a == b) continue;
        if (*a == '#' || *a == ';') continue;
        eq = a;
        while (eq < b && *eq != '=') eq++;
        if (eq < b) {
            const char *ka = a, *kb = eq;
            const char *va = eq + 1, *vb = b;
            kv_trim(&ka, &kb);
            kv_trim(&va, &vb);
            kv_unquote(&ka, &kb);
            kv_unquote(&va, &vb);
            kv_copy(key, keycap, ka, kb);
            kv_copy(val, valcap, va, vb);
        } else {
            kv_unquote(&a, &b);
            kv_copy(key, keycap, a, b);
            if (val && valcap) val[0] = 0;
        }
        return 1;
    }
    c->p = s;
    if (key && keycap) key[0] = 0;
    if (val && valcap) val[0] = 0;
    return 0;
}
