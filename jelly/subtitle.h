/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Client-side text subtitle cues (SRT / WebVTT, as delivered by Jellyfin). */
#ifndef JELLY_SUBTITLE_H
#define JELLY_SUBTITLE_H

#include "base/base.h"

#define PF_SUB_MAX_CUES 8192

typedef struct PfSubtitleCue {
    long long start_ms;
    long long end_ms;
    uint32_t  text_off;
    uint32_t  text_len;
} PfSubtitleCue;

typedef struct PfSubtitle {
    PfSubtitleCue *cues;
    int      count;
    char    *text;
    uint32_t text_len;
    uint32_t text_cap;
    /* Optional per-byte palette index into `palette` (0 = theme color).
     * Allocated only when the SRT text actually carries a color tag. */
    uint8_t *style;
    uint16_t palette[16];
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

#endif
