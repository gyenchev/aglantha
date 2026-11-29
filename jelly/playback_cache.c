/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "jelly/playback_cache.h"
#include "port/port.h"

#define PF_PBC_MAGIC 0x43425050u   /* "PPBC" */
#define PF_PBC_VERSION 1u

typedef struct PfPlaybackCacheHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t init_len;
    uint32_t count;
} PfPlaybackCacheHeader;

int pf_cache_open(PfPlaybackCache *c, const char *path, uint32_t cap_bytes,
                  const void *init, size_t init_len)
{
    PfPlaybackCacheHeader h;
    if (!c || !path || !init || init_len == 0) return 0;
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    c->cap_bytes = cap_bytes;
    pf_strlcpy(c->path, path, sizeof(c->path));
    c->fd = port_fs_open(path, PORT_OPEN_READ | PORT_OPEN_WRITE |
                         PORT_OPEN_CREATE | PORT_OPEN_TRUNC, 0777);
    if (c->fd < 0) return 0;
    h.magic = PF_PBC_MAGIC;
    h.version = PF_PBC_VERSION;
    h.init_len = (uint32_t)init_len;
    h.count = 0;
    if (port_fs_write(c->fd, &h, (int)sizeof(h)) != (int)sizeof(h) ||
        port_fs_write(c->fd, init, (int)init_len) != (int)init_len) {
        port_fs_close(c->fd);
        c->fd = -1;
        return 0;
    }
    c->data_off = (uint32_t)(sizeof(h) + init_len);
    return 1;
}

void pf_cache_close(PfPlaybackCache *c, int remove_file)
{
    if (!c) return;
    if (c->fd >= 0) port_fs_close(c->fd);
    c->fd = -1;
    c->count = 0;
    c->bytes = 0;
    if (remove_file && c->path[0]) port_fs_remove(c->path);
    c->path[0] = 0;
}

int pf_cache_add(PfPlaybackCache *c, const void *data, size_t len,
                 uint32_t start_ms, uint32_t dur_ms, int seg_no)
{
    PfPlaybackCacheSegment *s;
    uint32_t off;
    if (!c || c->fd < 0 || !data || len == 0) return 0;
    if (c->count >= PF_PBC_SEGMENTS) return 0;
    if (len > 0x7FFFFFFFu || c->bytes + (uint32_t)len > c->cap_bytes)
        return 0;
    off = c->data_off + c->bytes;
    if (port_fs_seek(c->fd, (int64_t)off, 0) != (int64_t)off) return 0;
    if (port_fs_write(c->fd, data, (int)len) != (int)len) return 0;
    s = &c->seg[c->count];
    s->off = off;
    s->size = (uint32_t)len;
    s->start_ms = start_ms;
    s->dur_ms = dur_ms;
    s->seg_no = seg_no;
    c->bytes += (uint32_t)len;
    c->count++;
    return 1;
}

int pf_cache_read(const PfPlaybackCache *c, int index, void *out, size_t cap,
                  size_t *out_len)
{
    const PfPlaybackCacheSegment *s;
    if (!c || c->fd < 0 || index < 0 || index >= c->count || !out)
        return 0;
    s = &c->seg[index];
    if (s->size > cap) return 0;
    if (port_fs_seek(c->fd, (int64_t)s->off, 0) != (int64_t)s->off)
        return 0;
    if (port_fs_read(c->fd, out, (int)s->size) != (int)s->size) return 0;
    if (out_len) *out_len = s->size;
    return 1;
}

int pf_cache_find(const PfPlaybackCache *c, uint32_t target_ms)
{
    int i, found = -1;
    if (!c) return -1;
    for (i = 0; i < c->count; i++) {
        uint32_t end = c->seg[i].start_ms + c->seg[i].dur_ms;
        if (target_ms >= c->seg[i].start_ms && target_ms < end)
            return i;
        if (target_ms >= end) found = i;
    }
    return found;
}

uint32_t pf_cache_end_ms(const PfPlaybackCache *c)
{
    if (!c || c->count == 0) return 0;
    return c->seg[c->count - 1].start_ms + c->seg[c->count - 1].dur_ms;
}
