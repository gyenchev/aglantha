/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Fragmented MP4 reader: init segment track config and fragment sample tables.
 * The PSP decoder needs a classic MP4, so these helpers are the input for the
 * remuxer. */
#ifndef JELLY_MP4_H
#define JELLY_MP4_H

#include "base/base.h"

#define PF_MP4_MAX_SPS 64
#define PF_MP4_MAX_PPS 64
#define PF_MP4_MAX_ASC 8
#define PF_MP4_MAX_SAMPLES 512

typedef struct PfMp4Track {
    int  track_id;
    int  timescale;
    int  is_video;              /* 1 video, 0 audio */
    int  width, height;
    int  channels, sample_rate;
    int  nal_len;               /* AVCC length-prefix size (1..4) */
    char codec[12];
    unsigned char sps[PF_MP4_MAX_SPS];
    int  sps_len;
    unsigned char pps[PF_MP4_MAX_PPS];
    int  pps_len;
    unsigned char asc[PF_MP4_MAX_ASC];
    int  asc_len;
} PfMp4Track;

typedef struct PfMp4Sample {
    const unsigned char *data;
    int size;
    int duration;               /* in the track timescale */
    int keyframe;
} PfMp4Sample;

typedef struct PfMp4Fragment {
    int track_id;
    int sample_count;
    PfMp4Sample samples[PF_MP4_MAX_SAMPLES];
} PfMp4Fragment;

/* Reads an ftyp+moov init segment.  Either output may be NULL; returns PF_OK
 * when at least one track was parsed. */
PfResult pf_mp4_parse_init(const unsigned char *buf, size_t len,
                           PfMp4Track *video, PfMp4Track *audio);

/* Reads one moof+mdat pair at the start of buf and points the samples into it.
 * `track_id` selects the traf to read (0 = the first one present), since a
 * movie fragment normally carries video and audio in separate trafs.
 * **advance receives the number of bytes consumed (moof+mdat). */
PfResult pf_mp4_parse_fragment(const unsigned char *buf, size_t len,
                               int track_id, PfMp4Fragment *out,
                               size_t *advance);

/* Classic MP4 writer for a decode window: ftyp+moov+mdat built from the init
 * track config and the samples of one fragment.  Samples must point into
 * stable memory.  Returns the byte count or 0 when the buffer is too small. */
size_t pf_mp4_write_classic(const PfMp4Track *track,
                            const PfMp4Fragment *frag,
                            unsigned char *out, size_t cap);

#endif
