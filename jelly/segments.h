/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Chapters and Jellyfin media segments.
 *
 * Chapters arrive with the item detail (`Fields=Chapters`); media segments
 * (intro / outro / recap / ...) come from `GET /MediaSegments/{itemId}`.
 * Both are plain time ranges, so the lookup helpers here are pure and are
 * shared by the detail page and the player OSD. */
#ifndef JELLY_SEGMENTS_H
#define JELLY_SEGMENTS_H

#include "base/base.h"
#include "base/json.h"

#define PF_CHAPTER_MAX 32
#define PF_SEGMENT_MAX 16

/* Shared with model/item.h so the detail page, the extras job and the OSD
 * all speak one chapter type. */
typedef struct Chapter {
    long long start_ticks;
    char      name[96];
} Chapter;

typedef enum {
    PF_SEG_UNKNOWN = 0,
    PF_SEG_INTRO,
    PF_SEG_OUTRO,
    PF_SEG_RECAP,
    PF_SEG_PREVIEW,
    PF_SEG_COMMERCIAL,
    PF_SEG_TYPE_COUNT
} PfSegmentType;

typedef struct PfSegment {
    long long start_ticks;
    long long end_ticks;
    int       type;         /* PfSegmentType */
} PfSegment;

/* Parses the `Chapters` array of an item response.  Returns the count. */
int jelly_parse_chapters(const PfJson *root, Chapter *out, int cap);
/* Parses a `/MediaSegments/{id}` response: a bare array on older servers,
 * `{ "Items": [...] }` on 10.10+.  Returns the count. */
int jelly_parse_segments(const PfJson *root, PfSegment *out, int cap);

int         pf_segment_type_from_wire(const char *wire);
const char *pf_segment_type_name(int type);

/* Index of the chapter containing `pos_ticks`, or -1 before the first one. */
int pf_chapter_index_at(const Chapter *ch, int count, long long pos_ticks);
/* Start of the next/previous chapter (`dir` 1/-1), skipping anything closer
 * than `min_gap_ticks` to the current position.  Returns 0 and writes the
 * target, or -1 when there is no such chapter. */
int pf_chapter_step(const Chapter *ch, int count, long long pos_ticks,
                    int dir, long long min_gap_ticks, long long *target);
/* Index of the active segment of `type`, or of any type when type == 0. */
int pf_segment_at(const PfSegment *seg, int count, long long pos_ticks,
                  int type);

#endif
