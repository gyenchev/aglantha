/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Client-side text subtitle cues (SRT / WebVTT, as delivered by Jellyfin). */
#ifndef JELLY_SUBTITLE_H
#define JELLY_SUBTITLE_H

#include "base/base.h"
#include "base/textstyle.h"

#define PF_SUB_MAX_CUES 8192
/* Per-cue vertical alignment from ASS \anN; 0 = the user's setting. */
enum {
    PF_SUB_ALIGN_DEFAULT = 0,
    PF_SUB_ALIGN_BOTTOM,
    PF_SUB_ALIGN_MIDDLE,
    PF_SUB_ALIGN_TOP
};

typedef struct PfSubtitleCue {
    long long start_ms;
    long long end_ms;
    uint32_t  text_off;
    uint32_t  text_len;
    uint8_t   align;
} PfSubtitleCue;

typedef struct PfSubtitle {
    PfSubtitleCue *cues;
    int      count;
    char    *text;
    uint32_t text_len;
    uint32_t text_cap;
    /* Optional per-byte palette index + attribute bits
     * (see base/textstyle.h).  Allocated only when the SRT text carries a
     * colour, bold/italic/underline tag. */
    uint8_t *style;
    uint16_t palette[32];
    int      palette_count;
} PfSubtitle;

void pf_subtitle_init(PfSubtitle *st);
void pf_subtitle_free(PfSubtitle *st);
/* Parses SRT or WebVTT text.  Returns PF_OK and fills `st`, or an error and
 * leaves `st` empty.  Style tags/ASS overrides are stripped. */
PfResult pf_subtitle_parse(PfSubtitle *st, const char *data, size_t len);
/* Text of the cue active at `pos_ms` (after subtracting `delay_ms`), or NULL.
 * The returned string is NUL terminated and may contain '\n' line breaks. */
const char *pf_subtitle_active(const PfSubtitle *st, long long pos_ms,
                               int delay_ms);
/* Vertical alignment requested by the active cue (PF_SUB_ALIGN_*). */
int pf_subtitle_active_align(const PfSubtitle *st, long long pos_ms,
                             int delay_ms);

#endif
