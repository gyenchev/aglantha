/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/arena.h"

void pf_arena_init(PfArena *a, void *memory, size_t cap)
{
    a->base = (uint8_t *)memory;
    a->cap = cap;
    a->used = 0;
    a->failed = 0;
}

void pf_arena_reset(PfArena *a)
{
    a->used = 0;
    a->failed = 0;
}

void *pf_arena_alloc(PfArena *a, size_t bytes)
{
    size_t off;
    if (!a || a->failed) return NULL;
    off = (a->used + 7u) & ~(size_t)7u;
    if (bytes > a->cap || off > a->cap - bytes) {
        a->failed = 1;
        return NULL;
    }
    a->used = off + bytes;
    memset(a->base + off, 0, bytes);
    return a->base + off;
}

size_t pf_arena_used(const PfArena *a)
{
    return a ? a->used : 0;
}
