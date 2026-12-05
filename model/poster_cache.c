/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "model/poster_cache.h"
#include "base/mem.h"
#include "port/port.h"

static const char CACHE_MAGIC[8] = { 'P', 'F', 'P', 'A', 'K', '3', 0, 0 };
static const char CACHE_MAGIC_OLD[8] = { 'P', 'F', 'P', 'A', 'K', '2', 0, 0 };

void poster_cache_key(char *buf, size_t cap, const char *id, const char *tag, int kind)
{
    snprintf(buf, cap, "%s:%s:%c", id ? id : "", tag ? tag : "", kind ? 'b' : 'p');
}

static uint64_t key_hash(const char *key)
{
    uint64_t h = 1469598103934665603ULL;
    while (key && *key) {
        h ^= (unsigned char)*key++;
        h *= 1099511628211ULL;
    }
    return h;
}

static void entry_pack(uint8_t *p, const PfCacheEntry *e)
{
    memset(p, 0, PF_CACHE_RECORD_SIZE);
    pf_wr_le64(p, e->hash);
    pf_wr_le32(p + 8, e->off);
    pf_wr_le32(p + 12, e->size);
    pf_wr_le32(p + 16, e->crc);
    pf_wr_le32(p + 20, e->used);
    pf_wr_le16(p + 24, e->w);
    pf_wr_le16(p + 26, e->h);
}

static void entry_unpack(PfCacheEntry *e, const uint8_t *p)
{
    memset(e, 0, sizeof(*e));
    e->hash = pf_rd_le64(p);
    e->off = pf_rd_le32(p + 8);
    e->size = pf_rd_le32(p + 12);
    e->crc = pf_rd_le32(p + 16);
    e->used = pf_rd_le32(p + 20);
    e->w = pf_rd_le16(p + 24);
    e->h = pf_rd_le16(p + 26);
}

static void write_header(PosterCache *c)
{
    uint8_t *p = c->ibuf;
    memset(p, 0, PF_CACHE_HEADER_SIZE);
    memcpy(p, CACHE_MAGIC, 8);
    pf_put_le32(p + 8, 3);
    pf_put_le32(p + 12, (uint32_t)c->count);
    pf_put_le32(p + 16, PF_CACHE_DATA_START);
    pf_put_le32(p + 20, c->write_pos);
    pf_put_le32(p + 24, c->max_bytes);
    pf_put_le32(p + 28, 0);
}

/* Sibling file next to the pack ("<path>.bak", "<path>.tmp").  .bak/.tmp are
 * suffixes, not path components, so this stays a bounded append and reports
 * truncation instead of handing a cut path to the filesystem. */
static int cache_sibling_path(char *path, size_t cap, const char *base,
                              const char *suffix)
{
    int n = snprintf(path, cap, "%s%s", base, suffix);
    return n >= 0 && (size_t)n < cap;
}

static int cache_backup_path(char *path, size_t cap, const char *cache_path)
{
    return cache_sibling_path(path, cap, cache_path, ".bak");
}

/* A PSP can lose power between moving the old pack aside and installing the
 * compacted one. Restore the old pack on the next start if that happened. */
static int recover_backup(const char *path)
{
    char backup[340];
    uint32_t size;
    int is_dir = 0;
    if (!cache_backup_path(backup, sizeof(backup), path)) return 0;
    if (port_fs_stat(path, NULL, NULL) != PF_E_NOTFOUND) return 1;
    if (port_fs_stat(backup, &size, &is_dir) != PF_OK || is_dir) return 1;
    return port_fs_rename(backup, path) == 0;
}

static int write_all_at(PosterCache *c, uint32_t off, const void *buf, uint32_t len)
{
    if (c->fd < 0) return 0;
    if (port_fs_seek(c->fd, off, 0) != (int64_t)off) return 0;
    return port_fs_write(c->fd, buf, (int)len) == (int)len;
}

void poster_cache_flush(PosterCache *c)
{
    uint32_t n = 0;
    int i;
    if (!c || c->fd < 0 || !c->dirty) return;
    write_header(c);
    n = PF_CACHE_HEADER_SIZE;
    for (i = 0; i < c->count; i++) {
        entry_pack(c->ibuf + n, &c->entries[i]);
        n += PF_CACHE_RECORD_SIZE;
    }
    if (write_all_at(c, 0, c->ibuf, n)) c->dirty = 0;
    else c->broken = 1;
}

static int create_empty(PosterCache *c)
{
    port_fs_remove(c->path);
    c->fd = port_fs_open(c->path, PORT_OPEN_READ | PORT_OPEN_WRITE |
                         PORT_OPEN_CREATE | PORT_OPEN_TRUNC, 0644);
    if (c->fd < 0) return 0;
    memset(c->ibuf, 0, PF_CACHE_DATA_START);
    if (port_fs_write(c->fd, c->ibuf, PF_CACHE_DATA_START) != PF_CACHE_DATA_START)
        return 0;
    c->count = 0;
    c->write_pos = PF_CACHE_DATA_START;
    c->dirty = 1;
    poster_cache_flush(c);
    return 1;
}

static PosterCache *disable_cache(PosterCache *c)
{
    if (c->fd >= 0) port_fs_close(c->fd);
    c->fd = -1;
    c->count = 0;
    c->write_pos = PF_CACHE_DATA_START;
    c->dirty = 0;
    c->broken = 1;
    return c;
}

PosterCache *poster_cache_open(const char *path, uint32_t max_bytes)
{
    PosterCache *c;
    uint8_t hdr[PF_CACHE_HEADER_SIZE];
    uint32_t size = 0;
    int is_dir = 0;
    int stat_result;
    if (!path) return NULL;
    c = (PosterCache *)pf_mem_alloc(sizeof(*c));
    if (!c) return NULL;
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    /* The pack path doubles as the base for its .bak/.tmp siblings, so a cut
     * copy would rename files next to the wrong pack.  Disable instead. */
    if (pf_strlcpy(c->path, path, sizeof(c->path)) >= sizeof(c->path))
        return disable_cache(c);
    if (max_bytes < 2u * 1024u * 1024u) max_bytes = 2u * 1024u * 1024u;
    c->max_bytes = max_bytes;

    if (!recover_backup(path)) return disable_cache(c);
    stat_result = port_fs_stat(path, &size, &is_dir);
    if (stat_result == PF_E_NOTFOUND) {
        if (!create_empty(c)) return disable_cache(c);
        return c;
    }
    if (stat_result != PF_OK || is_dir) return disable_cache(c);
    c->fd = port_fs_open(path, PORT_OPEN_READ | PORT_OPEN_WRITE, 0644);
    if (c->fd < 0) return disable_cache(c);
    if (port_fs_read(c->fd, hdr, sizeof(hdr)) != (int)sizeof(hdr))
        return disable_cache(c);
    if (memcmp(hdr, CACHE_MAGIC, 8) != 0 || pf_get_le32(hdr + 8) != 3 ||
        pf_get_le32(hdr + 16) != PF_CACHE_DATA_START) {
        /* The index layout changed in v3.  An older pack is rebuilt; anything
         * else is preserved for diagnosis until the user clears it. */
        if (memcmp(hdr, CACHE_MAGIC_OLD, 8) == 0 && pf_get_le32(hdr + 8) == 2) {
            port_fs_close(c->fd);
            c->fd = -1;
            if (!create_empty(c)) return disable_cache(c);
            return c;
        }
        return disable_cache(c);
    }
    if (size < PF_CACHE_DATA_START) return disable_cache(c);
    c->count = (int)pf_get_le32(hdr + 12);
    c->write_pos = pf_get_le32(hdr + 20);
    if (c->count < 0 || c->count > PF_CACHE_INDEX_MAX ||
        c->write_pos < PF_CACHE_DATA_START || size < c->write_pos) {
        return disable_cache(c);
    }
    if (c->write_pos > c->max_bytes) c->max_bytes = c->write_pos;
    if (c->count > 0) {
        uint32_t n = (uint32_t)c->count * PF_CACHE_RECORD_SIZE;
        uint32_t done = 0;
        int i;
        while (done < n) {
            uint32_t left = n - done;
            int chunk = (int)(left > 256u * 1024u ? 256u * 1024u : left);
            if (port_fs_read(c->fd, c->ibuf + done, chunk) != chunk)
                return disable_cache(c);
            done += (uint32_t)chunk;
        }
        for (i = 0; i < c->count; i++) {
            entry_unpack(&c->entries[i],
                         c->ibuf + (uint32_t)i * PF_CACHE_RECORD_SIZE);
            if (c->entries[i].off < PF_CACHE_DATA_START ||
                c->entries[i].off > c->write_pos ||
                c->entries[i].size > c->write_pos - c->entries[i].off) {
                return disable_cache(c);
            }
        }
    }
    {
        char backup[340];
        uint32_t backup_size;
        int backup_is_dir = 0;
        if (cache_backup_path(backup, sizeof(backup), path) &&
            port_fs_stat(backup, &backup_size, &backup_is_dir) == PF_OK &&
            !backup_is_dir)
            port_fs_remove(backup);
    }
    return c;
}

void poster_cache_close(PosterCache *c)
{
    if (!c) return;
    poster_cache_flush(c);
    if (c->fd >= 0) port_fs_close(c->fd);
    pf_mem_free(c);
}

static int find_entry(PosterCache *c, uint64_t hash)
{
    int i;
    for (i = 0; i < c->count; i++)
        if (c->entries[i].hash == hash) return i;
    return -1;
}

int poster_cache_get(PosterCache *c, const char *key, void *pixels, int w, int h)
{
    int idx;
    PfCacheEntry *e;
    if (!c || c->fd < 0 || !key || !pixels) return 0;
    idx = find_entry(c, key_hash(key));
    if (idx < 0) { c->misses++; return 0; }
    e = &c->entries[idx];
    if (e->w != w || e->h != h || e->size != (uint32_t)(w * h * 2)) {
        c->misses++;
        return 0;
    }
    if (port_fs_seek(c->fd, e->off, 0) != (int64_t)e->off ||
        port_fs_read(c->fd, pixels, (int)e->size) != (int)e->size ||
        pf_crc32(0, pixels, e->size) != e->crc) {
        c->misses++;
        return 0;
    }
    /* A read only updates the in-memory LRU stamp.  Marking the pack dirty
     * here rewrote the whole index shortly after every cache hit. */
    e->used = port_now_ms();
    c->hits++;
    return 1;
}

/* Reclaims obsolete payloads without dropping any live cache entries. */
static int compact(PosterCache *c)
{
    char tmp[340];
    char backup[340];
    PfCacheEntry *entries;
    uint32_t count = (uint32_t)c->count;
    int i;
    uint32_t used = PF_CACHE_DATA_START;
    int fd;
    uint32_t new_write = PF_CACHE_DATA_START;

    for (i = 0; i < c->count; i++) {
        if (c->entries[i].size > c->max_bytes - used) return 0;
        used += c->entries[i].size;
    }
    entries = (PfCacheEntry *)pf_mem_alloc(sizeof(*entries) * count);
    if (!entries) return 0;

    if (!cache_backup_path(backup, sizeof(backup), c->path) ||
        !cache_sibling_path(tmp, sizeof(tmp), c->path, ".tmp")) {
        pf_mem_free(entries);
        return 0;
    }
    port_fs_remove(tmp);
    fd = port_fs_open(tmp, PORT_OPEN_READ | PORT_OPEN_WRITE | PORT_OPEN_CREATE |
                      PORT_OPEN_TRUNC, 0644);
    if (fd < 0) { pf_mem_free(entries); return 0; }
    memset(c->ibuf, 0, PF_CACHE_DATA_START);
    if (port_fs_write(fd, c->ibuf, PF_CACHE_DATA_START) != PF_CACHE_DATA_START) {
        port_fs_close(fd);
        pf_mem_free(entries);
        return 0;
    }
    /* Copy payloads, updating offsets. */
    for (i = 0; i < c->count; i++) {
        const PfCacheEntry *old = &c->entries[i];
        PfCacheEntry *e = &entries[i];
        uint32_t remaining = old->size;
        uint32_t src = old->off;
        uint32_t dst = new_write;
        *e = *old;
        e->off = new_write;
        while (remaining > 0) {
            uint32_t chunk = PF_MINV(remaining, (uint32_t)sizeof(c->scratch));
            if (port_fs_seek(c->fd, src, 0) != (int64_t)src ||
                port_fs_read(c->fd, c->scratch, (int)chunk) != (int)chunk ||
                port_fs_seek(fd, dst, 0) != (int64_t)dst ||
                port_fs_write(fd, c->scratch, (int)chunk) != (int)chunk) {
                port_fs_close(fd);
                port_fs_remove(tmp);
                pf_mem_free(entries);
                return 0;
            }
            src += chunk; dst += chunk; remaining -= chunk;
        }
        new_write += old->size;
    }
    /* Build a candidate index without changing the live cache. */
    memset(c->ibuf, 0, PF_CACHE_DATA_START);
    memcpy(c->ibuf, CACHE_MAGIC, 8);
    pf_put_le32(c->ibuf + 8, 3);
    pf_put_le32(c->ibuf + 12, count);
    pf_put_le32(c->ibuf + 16, PF_CACHE_DATA_START);
    pf_put_le32(c->ibuf + 20, new_write);
    pf_put_le32(c->ibuf + 24, c->max_bytes);
    {
        uint32_t n = PF_CACHE_HEADER_SIZE;
        for (i = 0; i < c->count; i++) {
            entry_pack(c->ibuf + n, &entries[i]);
            n += PF_CACHE_RECORD_SIZE;
        }
        if (port_fs_seek(fd, 0, 0) != 0 || port_fs_write(fd, c->ibuf, (int)n) != (int)n) {
            port_fs_close(fd);
            port_fs_remove(tmp);
            pf_mem_free(entries);
            return 0;
        }
    }
    port_fs_close(fd);

    /* PSP FAT will not rename over an existing file. Keep a rollback copy
     * until the new pack is installed and open successfully. */
    {
        uint32_t backup_size;
        int backup_is_dir = 0;
        if (port_fs_stat(backup, &backup_size, &backup_is_dir) == PF_OK &&
            (backup_is_dir || port_fs_remove(backup) != 0)) {
            port_fs_remove(tmp);
            pf_mem_free(entries);
            return 0;
        }
    }
    port_fs_close(c->fd);
    c->fd = -1;
    if (port_fs_rename(c->path, backup) != 0) {
        c->fd = port_fs_open(c->path, PORT_OPEN_READ | PORT_OPEN_WRITE, 0644);
        port_fs_remove(tmp);
        pf_mem_free(entries);
        return 0;
    }
    if (port_fs_rename(tmp, c->path) != 0) {
        if (port_fs_rename(backup, c->path) == 0)
            c->fd = port_fs_open(c->path, PORT_OPEN_READ | PORT_OPEN_WRITE, 0644);
        else
            c->broken = 1;
        port_fs_remove(tmp);
        pf_mem_free(entries);
        return 0;
    }
    c->fd = port_fs_open(c->path, PORT_OPEN_READ | PORT_OPEN_WRITE, 0644);
    if (c->fd < 0) {
        c->broken = 1;
        pf_mem_free(entries);
        return 0;
    }
    memcpy(c->entries, entries, sizeof(*entries) * count);
    pf_mem_free(entries);
    c->write_pos = new_write;
    c->dirty = 0;
    port_fs_remove(backup);
    return 1;
}

int poster_cache_put(PosterCache *c, const char *key, const void *pixels, int w, int h)
{
    uint32_t size = (uint32_t)(w * h * 2);
    uint64_t hash;
    uint32_t crc;
    int idx;
    PfCacheEntry e;
    if (!c || c->fd < 0 || !key || !pixels || w <= 0 || h <= 0) return 0;
    if (size > 1024u * 1024u) return 0;
    hash = key_hash(key);
    crc = pf_crc32(0, pixels, size);
    idx = find_entry(c, hash);
    if (idx >= 0 && c->entries[idx].crc == crc && c->entries[idx].size == size) {
        /* Same bytes: refresh the in-memory LRU stamp without a rewrite. */
        c->entries[idx].used = port_now_ms();
        return 1;
    }
    if (size + PF_CACHE_DATA_START > c->max_bytes) return 0;
    if (c->write_pos + size > c->max_bytes ||
        c->count >= PF_CACHE_INDEX_MAX) {
        int have_room = compact(c) &&
                        c->write_pos + size <= c->max_bytes &&
                        c->count < PF_CACHE_INDEX_MAX;
        if (!have_room) return 0;
        idx = find_entry(c, hash);
    }
    if (port_fs_seek(c->fd, c->write_pos, 0) != (int64_t)c->write_pos ||
        port_fs_write(c->fd, pixels, (int)size) != (int)size) {
        c->broken = 1;
        return 0;
    }
    memset(&e, 0, sizeof(e));
    e.hash = hash;
    e.w = (uint16_t)w;
    e.h = (uint16_t)h;
    e.off = c->write_pos;
    e.size = size;
    e.crc = crc;
    e.used = port_now_ms();
    if (idx >= 0) c->entries[idx] = e;
    else c->entries[c->count++] = e;
    c->write_pos += size;
    c->puts++;
    c->dirty = 1;
    return 1;
}

void poster_cache_clear(PosterCache *c)
{
    if (!c) return;
    if (c->fd >= 0) { port_fs_close(c->fd); c->fd = -1; }
    create_empty(c);
}

void poster_cache_stats(PosterCache *c, int *entries, uint32_t *bytes,
                        uint32_t *max_bytes, int *hits, int *misses)
{
    if (!c) return;
    if (entries) *entries = c->count;
    if (bytes) *bytes = c->write_pos - PF_CACHE_DATA_START;
    if (max_bytes) *max_bytes = c->max_bytes;
    if (hits) *hits = (int)c->hits;
    if (misses) *misses = (int)c->misses;
}
