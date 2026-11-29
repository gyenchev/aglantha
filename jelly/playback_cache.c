/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "jelly/playback_cache.h"
#include "base/log.h"
#include "port/port.h"

#define PF_PBC_MAGIC 0x43425050u   /* "PPBC" */
#define PF_PBC_VERSION 1u

typedef struct PfPlaybackCacheHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t init_len;
    uint32_t count;
} PfPlaybackCacheHeader;

const PfPlaybackCacheSegment *pf_cache_at(const PfPlaybackCache *c, int index)
{
    int slot;
    if (!c || index < 0 || index >= c->count) return NULL;
    slot = (c->start + index) % PF_PBC_SEGMENTS;
    return &c->seg[slot];
}

static int cache_open_fd(PfPlaybackCache *c)
{
    if (!c || !c->path[0]) return 0;
    if (c->fd >= 0) return 1;
    c->fd = port_fs_open(c->path, PORT_OPEN_READ | PORT_OPEN_WRITE, 0777);
    return c->fd >= 0;
}

static int cache_close_fd(PfPlaybackCache *c)
{
    int ret;
    if (!c || c->fd < 0) return PF_OK;
    ret = port_fs_close(c->fd);
    c->fd = -1;
    return ret;
}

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
    return cache_close_fd(c) == PF_OK;
}

int pf_cache_reopen(PfPlaybackCache *c)
{
    int64_t size;
    if (!c || !c->path[0]) return 0;
    cache_close_fd(c);
    if (!cache_open_fd(c)) {
        pf_logf("cache: reopen failed for %s", c->path);
        return 0;
    }
    size = port_fs_seek(c->fd, 0, 2);
    pf_logf("cache: reopened %s (%d segments, %u bytes; file %lld bytes)",
            c->path, c->count, c->bytes_ahead, (long long)size);
    return 1;
}

void pf_cache_close(PfPlaybackCache *c, int remove_file)
{
    if (!c) return;
    if (c->fd >= 0) port_fs_close(c->fd);
    c->fd = -1;
    c->count = 0;
    c->bytes_ahead = 0;
    c->start = 0;
    c->write_pos = 0;
    if (remove_file && c->path[0]) port_fs_remove(c->path);
    c->path[0] = 0;
}

uint32_t pf_cache_room(const PfPlaybackCache *c)
{
    if (!c || c->bytes_ahead >= c->cap_bytes) return 0;
    return c->cap_bytes - c->bytes_ahead;
}

int pf_cache_add(PfPlaybackCache *c, const void *data, size_t len,
                 uint32_t start_ms, uint32_t dur_ms, int seg_no)
{
    PfPlaybackCacheSegment *s;
    int slot;
    if (!c || !data || len == 0) return 0;
    if (c->count >= PF_PBC_SEGMENTS) return 0;
    if (len > 0x7FFFFFFFu || len > c->cap_bytes) return 0;
    if (len > pf_cache_room(c)) return 0;
    if (!cache_open_fd(c)) return 0;
    {
        /* A segment may straddle the end of the data area: write the tail at
         * the end and the rest at the start, and read it back in two pieces. */
        uint32_t first = c->cap_bytes - c->write_pos;
        const uint8_t *src = (const uint8_t *)data;
        if (first > len) first = (uint32_t)len;
        {
            int64_t target = (int64_t)c->data_off + c->write_pos;
            int64_t actual = port_fs_seek(c->fd, target, 0);
            if (actual != target) {
                pf_logf("cache: write seek failed (%lld), reopening",
                        (long long)actual);
                if (!pf_cache_reopen(c) ||
                    port_fs_seek(c->fd, target, 0) != target)
                    goto fail;
            }
        }
        if (first > 0 &&
            port_fs_write(c->fd, src, (int)first) != (int)first)
            goto fail;
        if (first < len) {
            uint32_t rest = (uint32_t)len - first;
            {
                int64_t actual = port_fs_seek(c->fd, (int64_t)c->data_off, 0);
                if (actual != (int64_t)c->data_off) {
                    pf_logf("cache: wrapped write seek failed (%lld), reopening",
                            (long long)actual);
                    if (!pf_cache_reopen(c) ||
                        port_fs_seek(c->fd, (int64_t)c->data_off, 0) !=
                            (int64_t)c->data_off)
                        goto fail;
                }
            }
            if (port_fs_write(c->fd, src + first, (int)rest) != (int)rest)
                goto fail;
        }
    }
    /* Avoid keeping an ms0 descriptor alive across PSP suspend. */
    if (cache_close_fd(c) != PF_OK) return 0;
    slot = (c->start + c->count) % PF_PBC_SEGMENTS;
    s = &c->seg[slot];
    s->off = c->write_pos;
    s->size = (uint32_t)len;
    s->start_ms = start_ms;
    s->dur_ms = dur_ms;
    s->seg_no = seg_no;
    c->write_pos = (c->write_pos + (uint32_t)len) % c->cap_bytes;
    c->bytes_ahead += (uint32_t)len;
    c->count++;
    return 1;

fail:
    cache_close_fd(c);
    return 0;
}

int pf_cache_read(PfPlaybackCache *c, int index, void *out, size_t cap,
                  size_t *out_len)
{
    const PfPlaybackCacheSegment *s = pf_cache_at(c, index);
    uint8_t *dst = (uint8_t *)out;
    uint32_t first;
    if (!c || !s || !out) return 0;
    if (s->size > cap) return 0;
    if (!cache_open_fd(c)) return 0;
    first = c->cap_bytes - s->off;
    if (first > s->size) first = s->size;
    {
        int64_t target = (int64_t)c->data_off + s->off;
        int64_t actual = port_fs_seek(c->fd, target, 0);
        if (actual != target) {
            pf_logf("cache: read seek failed (%lld), reopening",
                    (long long)actual);
            if (!pf_cache_reopen(c)) return 0;
            actual = port_fs_seek(c->fd, target, 0);
            if (actual != target) {
                pf_logf("cache: read seek after reopen failed (%lld)",
                        (long long)actual);
                goto fail;
            }
        }
    }
    {
        uint32_t done = 0;
        while (done < first) {
            int r = port_fs_read(c->fd, dst + done, (int)(first - done));
            if (r <= 0) {
                int64_t end = port_fs_seek(c->fd, 0, 2);
                pf_logf("cache: read %u at %u returned %d after %u "
                        "(file %lld bytes)", first, s->off, r, done,
                        (long long)end);
                goto fail;
            }
            done += (uint32_t)r;
        }
    }
    if (first < s->size) {
        uint32_t rest = s->size - first;
        uint32_t done = 0;
        int64_t actual = port_fs_seek(c->fd, (int64_t)c->data_off, 0);
        if (actual != (int64_t)c->data_off) {
            pf_logf("cache: wrapped read seek failed (%lld), reopening",
                    (long long)actual);
            if (!pf_cache_reopen(c) ||
                port_fs_seek(c->fd, (int64_t)c->data_off, 0) !=
                    (int64_t)c->data_off)
                goto fail;
        }
        while (done < rest) {
            int r = port_fs_read(c->fd, dst + first + done,
                                 (int)(rest - done));
            if (r <= 0) {
                pf_logf("cache: wrap read %u returned %d after %u",
                        rest, r, done);
                goto fail;
            }
            done += (uint32_t)r;
        }
    }
    if (out_len) *out_len = s->size;
    cache_close_fd(c);
    return 1;

fail:
    cache_close_fd(c);
    return 0;
}

void pf_cache_drop(PfPlaybackCache *c, int n)
{
    if (!c) return;
    while (n-- > 0 && c->count > 0) {
        c->bytes_ahead -= c->seg[c->start].size;
        c->start = (c->start + 1) % PF_PBC_SEGMENTS;
        c->count--;
    }
}

int pf_cache_find(const PfPlaybackCache *c, uint32_t target_ms)
{
    int i, found = -1;
    if (!c) return -1;
    for (i = 0; i < c->count; i++) {
        const PfPlaybackCacheSegment *s = pf_cache_at(c, i);
        uint32_t end;
        if (!s) break;
        end = s->start_ms + s->dur_ms;
        if (target_ms >= s->start_ms && target_ms < end)
            return i;
        if (target_ms >= end) found = i;
    }
    return found;
}

uint32_t pf_cache_start_ms(const PfPlaybackCache *c)
{
    const PfPlaybackCacheSegment *s = pf_cache_at(c, 0);
    return s ? s->start_ms : 0;
}

uint32_t pf_cache_end_ms(const PfPlaybackCache *c)
{
    const PfPlaybackCacheSegment *s;
    if (!c || c->count == 0) return 0;
    s = pf_cache_at(c, c->count - 1);
    return s ? s->start_ms + s->dur_ms : 0;
}
