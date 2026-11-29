/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Per-playback HLS segment cache.  The worker appends the raw fMP4 segments it
 * already downloaded to the Memory Stick; a seek inside this range can replay
 * them without asking Jellyfin to start another transcode. */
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
    uint32_t cap_bytes;
    uint32_t bytes;
    uint32_t data_off;
    int      count;
    PfPlaybackCacheSegment seg[PF_PBC_SEGMENTS];
} PfPlaybackCache;

/* Creates/truncates path and writes the init segment after the header. */
int  pf_cache_open(PfPlaybackCache *c, const char *path, uint32_t cap_bytes,
                   const void *init, size_t init_len);
void pf_cache_close(PfPlaybackCache *c, int remove_file);
int  pf_cache_add(PfPlaybackCache *c, const void *data, size_t len,
                  uint32_t start_ms, uint32_t dur_ms, int seg_no);
int  pf_cache_read(const PfPlaybackCache *c, int index, void *out, size_t cap,
                   size_t *out_len);
/* Segment containing target_ms, or -1 when outside the cached range. */
int  pf_cache_find(const PfPlaybackCache *c, uint32_t target_ms);
uint32_t pf_cache_end_ms(const PfPlaybackCache *c);

#endif
