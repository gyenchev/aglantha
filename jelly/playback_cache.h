/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Per-playback HLS segment cache.  The worker appends the raw fMP4 segments it
 * downloads to the Memory Stick; playback is fed from this cache, so the
 * network can keep downloading ahead.  When the file reaches its size limit
 * the oldest segments are dropped, which turns it into a rolling window.
 * Segments already played stay as history until the space is needed. */
#ifndef JELLY_PLAYBACK_CACHE_H
#define JELLY_PLAYBACK_CACHE_H

#include "base/base.h"

#define PF_PBC_SEGMENTS 4096

typedef struct PfPlaybackCacheSegment {
    uint32_t off;
    uint32_t size;
    uint32_t start_ms;
    uint32_t dur_ms;
    int      seg_no;          /* segment number since the stream started */
} PfPlaybackCacheSegment;

typedef struct PfPlaybackCache {
    int      fd;
    char     path[320];
    uint32_t cap_bytes;       /* data area, not counting the header/init */
    uint32_t data_off;
    uint32_t write_pos;       /* next byte in the data area, wraps at cap */
    uint32_t bytes_ahead;     /* sum of the live segments */
    int      start;           /* ring slot of the oldest live segment */
    int      count;           /* live segments */
    PfPlaybackCacheSegment seg[PF_PBC_SEGMENTS];
} PfPlaybackCache;

/* Creates/truncates path and writes the init segment after the header. */
int  pf_cache_open(PfPlaybackCache *c, const char *path, uint32_t cap_bytes,
                   const void *init, size_t init_len);
/* Reopen an existing cache after PSP suspend invalidated its file handle. */
int  pf_cache_reopen(PfPlaybackCache *c);
void pf_cache_close(PfPlaybackCache *c, int remove_file);
/* Appends a segment.  Returns 0 when the file is full; drop older segments
 * with pf_cache_drop() and retry. */
int  pf_cache_add(PfPlaybackCache *c, const void *data, size_t len,
                  uint32_t start_ms, uint32_t dur_ms, int seg_no);
int  pf_cache_read(const PfPlaybackCache *c, int index, void *out, size_t cap,
                   size_t *out_len);
/* Segment containing target_ms, or -1 when outside the cached range. */
int  pf_cache_find(const PfPlaybackCache *c, uint32_t target_ms);
uint32_t pf_cache_start_ms(const PfPlaybackCache *c);
uint32_t pf_cache_end_ms(const PfPlaybackCache *c);
uint32_t pf_cache_room(const PfPlaybackCache *c);
const PfPlaybackCacheSegment *pf_cache_at(const PfPlaybackCache *c, int index);
/* Forgets the oldest n segments, freeing their space for new downloads. */
void pf_cache_drop(PfPlaybackCache *c, int n);

#endif
