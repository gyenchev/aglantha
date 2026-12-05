/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "jelly/playback_cache.h"
#include "base/log.h"
#include "port/port.h"

#define PF_PBC_MAGIC 0x43425050u   /* "PPBC" */
#define PF_PBC_VERSION 1u

/* The file starts with this fixed header, written field by field in little
 * endian order so the layout does not depend on the host ABI or alignment.
 * 0: magic, 4: version, 8: init segment length, 12: segment count (unused;
 * the live segment table is rebuilt in RAM on every playback). */
#define PF_PBC_HEADER_SIZE 16u

/* Forgets every live segment, as if the cache file had just been created. */
static void cache_reset_segments(PfPlaybackCache *c)
{
    c->count = 0;
    c->bytes_ahead = 0;
    c->start = 0;
    c->write_pos = 0;
}

/* A cache file written by an incompatible or interrupted build must not be
 * read at segment offsets it did not produce: treat it as an empty cache. */
static int cache_header_ok(PfPlaybackCache *c)
{
    uint8_t h[PF_PBC_HEADER_SIZE];
    uint32_t init_len;
    if (c->data_off < PF_PBC_HEADER_SIZE) return 0;
    if (port_fs_seek(c->fd, 0, 0) != 0) return 0;
    if (port_fs_read(c->fd, h, (int)sizeof(h)) != (int)sizeof(h)) return 0;
    init_len = c->data_off - PF_PBC_HEADER_SIZE;
    return pf_rd_le32(h) == PF_PBC_MAGIC &&
           pf_rd_le32(h + 4) == PF_PBC_VERSION &&
           pf_rd_le32(h + 8) == init_len;
}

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

/* The Memory Stick FAT driver stalls on large single transfers; the file
 * helpers already cap every call at 256 KB, so the cache does the same. */
#define PF_PBC_IO_CHUNK (256u * 1024u)

static int cache_read_bounded(int fd, uint8_t *dst, uint32_t len)
{
    uint32_t done = 0;
    while (done < len) {
        uint32_t left = len - done;
        int chunk = (int)(left > PF_PBC_IO_CHUNK ? PF_PBC_IO_CHUNK : left);
        int r = port_fs_read(fd, dst + done, chunk);
        if (r <= 0) return 0;
        done += (uint32_t)r;
    }
    return 1;
}

static int cache_write_bounded(int fd, const uint8_t *src, uint32_t len)
{
    uint32_t done = 0;
    while (done < len) {
        uint32_t left = len - done;
        int chunk = (int)(left > PF_PBC_IO_CHUNK ? PF_PBC_IO_CHUNK : left);
        int w = port_fs_write(fd, src + done, chunk);
        if (w <= 0) return 0;
        done += (uint32_t)w;
    }
    return 1;
}

int pf_cache_open(PfPlaybackCache *c, const char *path, uint32_t cap_bytes,
                  const void *init, size_t init_len)
{
    uint8_t h[PF_PBC_HEADER_SIZE];
    if (!c || !path || !init || init_len == 0) return 0;
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    c->cap_bytes = cap_bytes;
    pf_strlcpy(c->path, path, sizeof(c->path));
    c->fd = port_fs_open(path, PORT_OPEN_READ | PORT_OPEN_WRITE |
                         PORT_OPEN_CREATE | PORT_OPEN_TRUNC, 0777);
    if (c->fd < 0) return 0;
    pf_wr_le32(h, PF_PBC_MAGIC);
    pf_wr_le32(h + 4, PF_PBC_VERSION);
    pf_wr_le32(h + 8, (uint32_t)init_len);
    pf_wr_le32(h + 12, 0);
    if (port_fs_write(c->fd, h, (int)sizeof(h)) != (int)sizeof(h) ||
        port_fs_write(c->fd, init, (int)init_len) != (int)init_len) {
        port_fs_close(c->fd);
        c->fd = -1;
        return 0;
    }
    c->data_off = (uint32_t)(PF_PBC_HEADER_SIZE + init_len);
    return cache_close_fd(c) == PF_OK;
}

int pf_cache_reopen(PfPlaybackCache *c)
{
    if (!c || !c->path[0]) return 0;
    cache_close_fd(c);
    if (!cache_open_fd(c)) {
        pf_logf("cache: reopen failed for %s", c->path);
        return 0;
    }
    if (!cache_header_ok(c)) {
        pf_logf("cache: bad header in %s, starting empty", c->path);
        cache_reset_segments(c);
    }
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
                if (!pf_cache_reopen(c) ||
                    port_fs_seek(c->fd, target, 0) != target)
                    goto fail;
            }
        }
        if (first > 0 && !cache_write_bounded(c->fd, src, first))
            goto fail;
        if (first < len) {
            uint32_t rest = (uint32_t)len - first;
            {
                int64_t actual = port_fs_seek(c->fd, (int64_t)c->data_off, 0);
                if (actual != (int64_t)c->data_off) {
                    if (!pf_cache_reopen(c) ||
                        port_fs_seek(c->fd, (int64_t)c->data_off, 0) !=
                            (int64_t)c->data_off)
                        goto fail;
                }
            }
            if (!cache_write_bounded(c->fd, src + first, rest))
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
            if (!pf_cache_reopen(c)) return 0;
            actual = port_fs_seek(c->fd, target, 0);
            if (actual != target) goto fail;
        }
    }
    if (!cache_read_bounded(c->fd, dst, first)) goto fail;
    if (first < s->size) {
        uint32_t rest = s->size - first;
        int64_t actual = port_fs_seek(c->fd, (int64_t)c->data_off, 0);
        if (actual != (int64_t)c->data_off) {
            if (!pf_cache_reopen(c) ||
                port_fs_seek(c->fd, (int64_t)c->data_off, 0) !=
                    (int64_t)c->data_off)
                goto fail;
        }
        if (!cache_read_bounded(c->fd, dst + first, rest)) goto fail;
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
