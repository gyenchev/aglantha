/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/str.h"
#include "base/base.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void pf_str_init(PfStr *s, char *buf, size_t cap)
{
    if (!s) return;
    s->buf = buf;
    s->cap = buf ? cap : 0;
    s->len = 0;
    s->overflow = 0;
    if (s->cap) buf[0] = 0;
}

int pf_str_bytes(PfStr *s, const void *data, size_t n)
{
    size_t room;
    if (!s) return PF_E_ARG;
    if (!data && n) return PF_E_ARG;
    if (s->overflow) return PF_E_MEM;
    if (!s->buf || s->cap == 0 || s->len >= s->cap) {
        s->overflow = 1;
        if (s->buf && s->cap) s->buf[s->cap - 1] = 0;
        return PF_E_MEM;
    }
    room = s->cap - s->len - 1;
    if (n > room) {
        if (data && room) memcpy(s->buf + s->len, data, room);
        s->len += room;
        s->buf[s->len] = 0;
        s->overflow = 1;
        return PF_E_MEM;
    }
    if (data && n) memcpy(s->buf + s->len, data, n);
    s->len += n;
    s->buf[s->len] = 0;
    return PF_OK;
}

int pf_str_put(PfStr *s, const char *text)
{
    return pf_str_bytes(s, text, text ? strlen(text) : 0);
}

int pf_str_putc(PfStr *s, char c)
{
    return pf_str_bytes(s, &c, 1);
}

int pf_str_printf(PfStr *s, const char *fmt, ...)
{
    va_list ap;
    int n;
    size_t room;
    if (!s || !fmt) return PF_E_ARG;
    if (s->overflow) return PF_E_MEM;
    if (!s->buf || s->cap == 0 || s->len >= s->cap) {
        s->overflow = 1;
        if (s->buf && s->cap) s->buf[s->cap - 1] = 0;
        return PF_E_MEM;
    }
    room = s->cap - s->len;
    va_start(ap, fmt);
    n = vsnprintf(s->buf + s->len, room, fmt, ap);
    va_end(ap);
    if (n < 0) {
        s->overflow = 1;
        return PF_E_MEM;
    }
    if ((size_t)n >= room) {
        s->len = s->cap - 1;
        s->overflow = 1;
        return PF_E_MEM;
    }
    s->len += (size_t)n;
    return PF_OK;
}

static size_t join_parts(char *dst, size_t cap, const char *const *parts,
                         size_t count)
{
    size_t used = 0;
    size_t i;
    if (!dst || cap == 0) return 0;
    dst[0] = 0;
    for (i = 0; i < count; i++) {
        const char *p = parts[i];
        size_t n, room, copy;
        if (!p || !p[0]) continue;
        if (used && dst[used - 1] != '/' && p[0] != '/') {
            if (used + 1 < cap) {
                dst[used++] = '/';
                dst[used] = 0;
            } else {
                break;
            }
        }
        n = strlen(p);
        room = cap - used - 1;
        copy = n < room ? n : room;
        memcpy(dst + used, p, copy);
        used += copy;
        dst[used] = 0;
    }
    return used;
}

size_t pf_path_join(char *dst, size_t cap, const char *a, const char *b)
{
    const char *parts[2];
    parts[0] = a;
    parts[1] = b;
    return join_parts(dst, cap, parts, 2);
}

size_t pf_path_join3(char *dst, size_t cap, const char *a, const char *b,
                     const char *c)
{
    const char *parts[3];
    parts[0] = a;
    parts[1] = b;
    parts[2] = c;
    return join_parts(dst, cap, parts, 3);
}

const char *pf_path_basename(const char *path)
{
    const char *slash;
    if (!path) return "";
    slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

int pf_line_next(const char **cursor, char *line, size_t cap)
{
    const char *s;
    size_t n = 0;
    if (!cursor || !*cursor) {
        if (line && cap) line[0] = 0;
        return 0;
    }
    s = *cursor;
    if (!*s) {
        if (line && cap) line[0] = 0;
        return 0;
    }
    while (*s && *s != '\n' && *s != '\r') {
        if (line && n + 1 < cap) line[n++] = *s;
        s++;
    }
    while (*s == '\r' || *s == '\n') s++;
    if (line && cap) line[n] = 0;
    *cursor = s;
    return 1;
}
