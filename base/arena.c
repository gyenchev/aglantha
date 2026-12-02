/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/arena.h"

void pf_arena_init(PfArena *a, void *memory, size_t cap)
{
    if (!a) return;
    a->base = (uint8_t *)memory;
    a->cap = memory ? cap : 0;
    a->used = 0;
    /* A NULL or empty buffer is unusable, so refuse allocations up front. */
    a->failed = (memory && cap) ? 0 : 1;
}

void pf_arena_reset(PfArena *a)
{
    a->used = 0;
    a->failed = 0;
}

void *pf_arena_alloc(PfArena *a, size_t bytes)
{
    size_t off, pad, misalign;
    if (!a || a->failed) return NULL;
    if (!a->base || a->cap == 0) {
        a->failed = 1;
        return NULL;
    }
    /* Alignment is a property of the absolute address, and callers may back
     * the arena with a byte array at any offset, so pad from the real address. */
    misalign = (size_t)(((uintptr_t)a->base + a->used) & (uintptr_t)7u);
    pad = (8u - misalign) & (size_t)7u;
    if (pad > a->cap - a->used) {
        a->failed = 1;
        return NULL;
    }
    off = a->used + pad;
    if (bytes > a->cap - off) {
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
