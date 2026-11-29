/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Fixed-capacity arena used for JSON parses and image staging. */
#ifndef PF_ARENA_H
#define PF_ARENA_H

#include "base/base.h"

typedef struct PfArena {
    uint8_t *base;
    size_t   cap;
    size_t   used;
    int      failed;
} PfArena;

void   pf_arena_init(PfArena *a, void *memory, size_t cap);
void   pf_arena_reset(PfArena *a);
void  *pf_arena_alloc(PfArena *a, size_t bytes); /* 8-byte aligned, zeroed */
size_t pf_arena_used(const PfArena *a);

#endif
