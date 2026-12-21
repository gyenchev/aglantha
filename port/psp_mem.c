/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PSP user-partition memory manager: named owners, per-owner caps, and the
 * specially aligned Media Engine decoder block. */
#include "port/psp_mem.h"
#include "port/port.h"
#include "base/log.h"

#include <pspkernel.h>
#include <pspsysmem.h>

#define PSP_MEM_SLOTS 8

typedef struct PspMemSlot {
    SceUID uid;
    void  *ptr;
    size_t bytes;
    PortMemKind kind;
} PspMemSlot;

static PspMemSlot g_slots[PSP_MEM_SLOTS];
static volatile int g_lock;

static void mem_lock(void)
{
    while (__sync_lock_test_and_set(&g_lock, 1))
        port_sleep_ms(1);
}

static void mem_unlock(void) { __sync_lock_release(&g_lock); }

static const char *block_name(PortMemKind kind)
{
    switch (kind) {
    case PORT_MEM_VIDEO_WINDOW: return "aglantha-video";
    case PORT_MEM_DECODER:      return "aglantha-dec";
    case PORT_MEM_SD_FEED:      return "aglantha-feed";
    case PORT_MEM_SUBTITLE:     return "aglantha-sub";
    case PORT_MEM_MUSIC:        return "aglantha-music";
    default:                    return "aglantha-large";
    }
}

static void mem_refused(PortMemKind kind, size_t bytes, const char *why)
{
    uint32_t freemem = 0, maxblock = 0;
    port_memory_info(&freemem, &maxblock);
    pf_logf("mem: %s %u KB refused (%s; free %u KB, largest %u KB)",
            port_mem_kind_name(kind), (unsigned)(bytes / 1024u), why,
            (unsigned)(freemem / 1024u), (unsigned)(maxblock / 1024u));
}

static int slot_reserve(PortMemKind kind, size_t bytes, const char **why)
{
    size_t used = 0;
    int free_slot = -1;
    int i;
    if (kind < 0 || kind >= PORT_MEM_KIND_COUNT || bytes == 0) {
        *why = "invalid request";
        return -1;
    }
    if (bytes > port_mem_kind_limit(kind)) {
        *why = "over owner limit";
        return -1;
    }
    for (i = 0; i < PSP_MEM_SLOTS; i++) {
        if (!g_slots[i].ptr) {
            if (free_slot < 0) free_slot = i;
        } else if (g_slots[i].kind == kind) {
            used += g_slots[i].bytes;
        }
    }
    if (used + bytes > port_mem_kind_limit(kind)) {
        *why = "owner quota exceeded";
        return -1;
    }
    if (free_slot < 0) {
        *why = "no free slot";
        return -1;
    }
    return free_slot;
}

void *psp_mem_alloc(PortMemKind kind, size_t bytes)
{
    const char *why = "";
    SceUID uid;
    void *p;
    int idx;

    mem_lock();
    idx = slot_reserve(kind, bytes, &why);
    if (idx < 0) {
        mem_unlock();
        mem_refused(kind, bytes, why);
        return NULL;
    }
    uid = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER,
                                        block_name(kind), PSP_SMEM_Low,
                                        (SceSize)bytes, NULL);
    if (uid < 0) {
        mem_unlock();
        mem_refused(kind, bytes, "partition allocation failed");
        return NULL;
    }
    p = sceKernelGetBlockHeadAddr(uid);
    if (!p) {
        sceKernelFreePartitionMemory(uid);
        mem_unlock();
        mem_refused(kind, bytes, "missing block address");
        return NULL;
    }
    g_slots[idx].uid = uid;
    g_slots[idx].ptr = p;
    g_slots[idx].bytes = bytes;
    g_slots[idx].kind = kind;
    mem_unlock();
    return p;
}

/* The ME reads the decoder window from DDR top, so the block must start on a
 * 4 MB boundary.  Try low memory first, then reuse the free tail's boundary
 * without wasting the 4 MB alignment gap. */
static void *decoder_try(int type, size_t bytes, SceUID *out_uid)
{
    const size_t align = 4u * 1024u * 1024u;
    SceUID uid;
    void *base;

    uid = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER,
                                        block_name(PORT_MEM_DECODER), type,
                                        (SceSize)bytes, NULL);
    if (uid < 0) return NULL;
    base = sceKernelGetBlockHeadAddr(uid);
    if (base && (((uintptr_t)base & (align - 1u)) == 0)) {
        *out_uid = uid;
        return base;
    }
    sceKernelFreePartitionMemory(uid);
    return NULL;
}

static void *decoder_high_aligned(size_t bytes, SceUID *out_uid)
{
    const uintptr_t align = 4u * 1024u * 1024u;
    SceUID uid;
    void *base, *p;
    uintptr_t cand;

    uid = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER,
                                        block_name(PORT_MEM_DECODER),
                                        PSP_SMEM_High, (SceSize)bytes, NULL);
    if (uid < 0) return NULL;
    base = sceKernelGetBlockHeadAddr(uid);
    if (!base) {
        sceKernelFreePartitionMemory(uid);
        return NULL;
    }
    if (((uintptr_t)base & (align - 1u)) == 0) {
        *out_uid = uid;
        return base;
    }
    cand = (uintptr_t)base & ~(align - 1u);
    sceKernelFreePartitionMemory(uid);
    if (!cand || cand + bytes < cand) return NULL;

    uid = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER,
                                        block_name(PORT_MEM_DECODER),
                                        PSP_SMEM_Addr, (SceSize)bytes,
                                        (void *)cand);
    if (uid < 0) return NULL;
    p = sceKernelGetBlockHeadAddr(uid);
    if (!p || (uintptr_t)p != cand || ((uintptr_t)p & (align - 1u))) {
        sceKernelFreePartitionMemory(uid);
        return NULL;
    }
    *out_uid = uid;
    return p;
}

static void *decoder_block_alloc(size_t bytes, SceUID *out_uid)
{
    const size_t align = 4u * 1024u * 1024u;
    SceUID uid;
    void *base, *p;

    p = decoder_try(PSP_SMEM_Low, bytes, out_uid);
    if (p) return p;
    p = decoder_high_aligned(bytes, out_uid);
    if (p) return p;

    uid = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER,
                                        block_name(PORT_MEM_DECODER),
                                        PSP_SMEM_Low,
                                        (SceSize)(bytes + align), NULL);
    if (uid < 0) return NULL;
    base = sceKernelGetBlockHeadAddr(uid);
    if (!base) {
        sceKernelFreePartitionMemory(uid);
        return NULL;
    }
    p = (void *)(((uintptr_t)base + align - 1u) & ~(align - 1u));
    if ((uint8_t *)p + bytes > (uint8_t *)base + bytes + align) {
        sceKernelFreePartitionMemory(uid);
        return NULL;
    }
    *out_uid = uid;
    return p;
}

void *psp_mem_alloc_decoder(size_t bytes)
{
    const char *why = "";
    SceUID uid = -1;
    void *p;
    int idx;

    mem_lock();
    idx = slot_reserve(PORT_MEM_DECODER, bytes, &why);
    if (idx < 0) {
        mem_unlock();
        mem_refused(PORT_MEM_DECODER, bytes, why);
        return NULL;
    }
    p = decoder_block_alloc(bytes, &uid);
    if (!p) {
        mem_unlock();
        mem_refused(PORT_MEM_DECODER, bytes, "no aligned block");
        return NULL;
    }
    g_slots[idx].uid = uid;
    g_slots[idx].ptr = p;
    g_slots[idx].bytes = bytes;
    g_slots[idx].kind = PORT_MEM_DECODER;
    mem_unlock();
    return p;
}

void psp_mem_free(void *ptr)
{
    int i;
    if (!ptr) return;
    mem_lock();
    for (i = 0; i < PSP_MEM_SLOTS; i++) {
        if (g_slots[i].ptr != ptr) continue;
        if (g_slots[i].uid >= 0)
            sceKernelFreePartitionMemory(g_slots[i].uid);
        g_slots[i].uid = -1;
        g_slots[i].ptr = NULL;
        g_slots[i].bytes = 0;
        mem_unlock();
        return;
    }
    mem_unlock();
    pf_logf("mem: free ignored unknown block %p", ptr);
}

int port_mem_blocks(PortMemUse *out, int cap)
{
    int i, count = 0;
    mem_lock();
    for (i = 0; i < PSP_MEM_SLOTS; i++) {
        if (!g_slots[i].ptr) continue;
        if (out && count < cap) {
            out[count].kind = g_slots[i].kind;
            out[count].bytes = (uint32_t)g_slots[i].bytes;
        }
        count++;
    }
    mem_unlock();
    return count;
}
