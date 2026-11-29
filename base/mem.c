/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/mem.h"

#include <stdlib.h>

static PfMemStats g_stats;

typedef struct {
    size_t size;
    size_t pad;
} AllocHeader;

void *pf_mem_alloc(size_t bytes)
{
    AllocHeader *h;
    if (bytes == 0) bytes = 1;
    h = (AllocHeader *)malloc(sizeof(AllocHeader) + bytes);
    if (!h) return NULL;
    h->size = bytes;
    g_stats.allocs++;
    g_stats.total_bytes += bytes;
    g_stats.current_bytes += bytes;
    if (g_stats.current_bytes > g_stats.peak_bytes)
        g_stats.peak_bytes = g_stats.current_bytes;
    return h + 1;
}

void *pf_mem_alloc_aligned(size_t bytes, size_t align)
{
    void *raw, *p;
    if (align < sizeof(void *)) align = sizeof(void *);
    raw = malloc(bytes + align + sizeof(void *));
    if (!raw) return NULL;
    p = (void *)(((uintptr_t)raw + sizeof(void *) + align - 1) & ~(align - 1));
    ((void **)p)[-1] = raw;
    g_stats.allocs++;
    g_stats.total_bytes += bytes;
    g_stats.current_bytes += bytes;
    if (g_stats.current_bytes > g_stats.peak_bytes)
        g_stats.peak_bytes = g_stats.current_bytes;
    return p;
}

void pf_mem_free_aligned(void *ptr)
{
    if (ptr) {
        free(((void **)ptr)[-1]);
        g_stats.frees++;
    }
}

void *pf_mem_calloc(size_t count, size_t bytes)
{
    size_t total;
    void *p;
    if (bytes && count > (size_t)-1 / bytes) return NULL;
    total = count * bytes;
    p = pf_mem_alloc(total);
    if (p) memset(p, 0, total);
    return p;
}

void *pf_mem_realloc(void *ptr, size_t bytes)
{
    AllocHeader *h;
    void *np;
    size_t old;
    if (!ptr) return pf_mem_alloc(bytes);
    if (bytes == 0) { pf_mem_free(ptr); return NULL; }
    h = ((AllocHeader *)ptr) - 1;
    old = h->size;
    np = realloc(h, sizeof(AllocHeader) + bytes);
    if (!np) return NULL;
    ((AllocHeader *)np)->size = bytes;
    g_stats.current_bytes = g_stats.current_bytes - old + bytes;
    if (g_stats.current_bytes > g_stats.peak_bytes)
        g_stats.peak_bytes = g_stats.current_bytes;
    return (AllocHeader *)np + 1;
}

void pf_mem_free(void *ptr)
{
    AllocHeader *h;
    if (!ptr) return;
    h = ((AllocHeader *)ptr) - 1;
    g_stats.current_bytes -= h->size;
    g_stats.frees++;
    free(h);
}

PfMemStats pf_mem_stats(void) { return g_stats; }

void pf_mem_reset_stats(void)
{
    unsigned long long cur = g_stats.current_bytes;
    memset(&g_stats, 0, sizeof(g_stats));
    g_stats.current_bytes = cur;
    g_stats.peak_bytes = cur;
}
