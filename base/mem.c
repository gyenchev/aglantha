/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/mem.h"
#include "port/port_time.h"

#include <stdlib.h>

static PfMemStats g_stats;
static volatile int g_mem_lock;

/* Allocator statistics and the PSP malloc implementation are process-wide; the
 * network lanes allocate and free concurrently.  A spin lock avoids allocating
 * a port mutex (port_mutex_init itself calls pf_mem_calloc). */
static void mem_lock(void)
{
    while (__sync_lock_test_and_set(&g_mem_lock, 1))
        port_sleep_ms(1);
}

static void mem_unlock(void)
{
    __sync_lock_release(&g_mem_lock);
}

typedef struct {
    size_t size;
    size_t pad;
} AllocHeader;

void *pf_mem_alloc(size_t bytes)
{
    AllocHeader *h;
    if (bytes == 0) bytes = 1;
    mem_lock();
    h = (AllocHeader *)malloc(sizeof(AllocHeader) + bytes);
    if (!h) { mem_unlock(); return NULL; }
    h->size = bytes;
    g_stats.allocs++;
    g_stats.total_bytes += bytes;
    g_stats.current_bytes += bytes;
    if (g_stats.current_bytes > g_stats.peak_bytes)
        g_stats.peak_bytes = g_stats.current_bytes;
    mem_unlock();
    return h + 1;
}

void *pf_mem_alloc_aligned(size_t bytes, size_t align)
{
    void *raw, *p;
    if (align < sizeof(void *)) align = sizeof(void *);
    mem_lock();
    raw = malloc(bytes + align + sizeof(void *));
    if (!raw) { mem_unlock(); return NULL; }
    p = (void *)(((uintptr_t)raw + sizeof(void *) + align - 1) & ~(align - 1));
    ((void **)p)[-1] = raw;
    g_stats.allocs++;
    g_stats.total_bytes += bytes;
    g_stats.current_bytes += bytes;
    if (g_stats.current_bytes > g_stats.peak_bytes)
        g_stats.peak_bytes = g_stats.current_bytes;
    mem_unlock();
    return p;
}

void pf_mem_free_aligned(void *ptr)
{
    if (ptr) {
        mem_lock();
        free(((void **)ptr)[-1]);
        g_stats.frees++;
        mem_unlock();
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
    mem_lock();
    h = ((AllocHeader *)ptr) - 1;
    old = h->size;
    np = realloc(h, sizeof(AllocHeader) + bytes);
    if (!np) { mem_unlock(); return NULL; }
    ((AllocHeader *)np)->size = bytes;
    g_stats.current_bytes = g_stats.current_bytes - old + bytes;
    if (g_stats.current_bytes > g_stats.peak_bytes)
        g_stats.peak_bytes = g_stats.current_bytes;
    mem_unlock();
    return (AllocHeader *)np + 1;
}

void pf_mem_free(void *ptr)
{
    AllocHeader *h;
    if (!ptr) return;
    mem_lock();
    h = ((AllocHeader *)ptr) - 1;
    g_stats.current_bytes -= h->size;
    g_stats.frees++;
    free(h);
    mem_unlock();
}

PfMemStats pf_mem_stats(void)
{
    PfMemStats s;
    mem_lock();
    s = g_stats;
    mem_unlock();
    return s;
}

void pf_mem_reset_stats(void)
{
    unsigned long long cur;
    mem_lock();
    cur = g_stats.current_bytes;
    memset(&g_stats, 0, sizeof(g_stats));
    g_stats.current_bytes = cur;
    g_stats.peak_bytes = cur;
    mem_unlock();
}
