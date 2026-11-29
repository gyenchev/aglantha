/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Allocation wrappers so tests can prove the frame loop does not allocate. */
#ifndef PF_MEM_H
#define PF_MEM_H

#include "base/base.h"

void  *pf_mem_alloc(size_t bytes);
/* Allocation with an alignment guarantee (e.g. 64 for Media Engine buffers). */
void  *pf_mem_alloc_aligned(size_t bytes, size_t align);
void   pf_mem_free_aligned(void *ptr);
void  *pf_mem_calloc(size_t count, size_t bytes);
void  *pf_mem_realloc(void *ptr, size_t bytes);
void   pf_mem_free(void *ptr);

typedef struct {
    unsigned long long total_bytes;
    unsigned long long current_bytes;
    unsigned long long peak_bytes;
    unsigned long long allocs;
    unsigned long long frees;
} PfMemStats;

PfMemStats pf_mem_stats(void);
void       pf_mem_reset_stats(void);

#endif
