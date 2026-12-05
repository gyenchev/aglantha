/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Poster pack cache: one append-only file on the Memory Stick instead of
 * hundreds of tiny files.  Only the network worker touches it. */
#ifndef MODEL_POSTER_CACHE_H
#define MODEL_POSTER_CACHE_H

#include "base/base.h"

#define PF_CACHE_INDEX_MAX 11264   /* a 512 MB pack of 128x192 posters */
#define PF_CACHE_KEY_MAX 72
#define PF_CACHE_RECORD_SIZE 32
#define PF_CACHE_HEADER_SIZE 32
#define PF_CACHE_DATA_START (PF_CACHE_HEADER_SIZE + PF_CACHE_INDEX_MAX * PF_CACHE_RECORD_SIZE)

/* The index stores a hash, not the text key: 11k full keys would not fit the
 * 6 MB heap.  64-bit FNV over "id:tag:kind" makes a collision negligible. */
typedef struct PfCacheEntry {
    uint64_t hash;
    uint32_t off;
    uint32_t size;
    uint32_t crc;
    uint32_t used;
    uint16_t w, h;
} PfCacheEntry;

typedef struct PosterCache {
    int      fd;
    char     path[320];
    uint32_t max_bytes;
    uint32_t write_pos;
    int      count;
    int      dirty;
    int      broken;
    uint32_t hits, misses, puts;
    PfCacheEntry entries[PF_CACHE_INDEX_MAX];
    uint8_t  ibuf[PF_CACHE_HEADER_SIZE + PF_CACHE_INDEX_MAX * PF_CACHE_RECORD_SIZE];
    uint8_t  scratch[32768];
} PosterCache;

PosterCache *poster_cache_open(const char *path, uint32_t max_bytes);
void poster_cache_close(PosterCache *c);
int  poster_cache_get(PosterCache *c, const char *key, void *pixels,
                      int w, int h);
int  poster_cache_put(PosterCache *c, const char *key, const void *pixels,
                      int w, int h);
void poster_cache_flush(PosterCache *c);
void poster_cache_clear(PosterCache *c);
void poster_cache_stats(PosterCache *c, int *entries, uint32_t *bytes,
                        uint32_t *max_bytes, int *hits, int *misses);
void poster_cache_key(char *buf, size_t cap, const char *id, const char *tag, int kind);

#endif
